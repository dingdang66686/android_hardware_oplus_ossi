// SPDX-License-Identifier: Apache-2.0
// Single built-in display. HWC2On1Adapter handles HIDL. Linear SDR stacks use dual OVL.
#include <hardware/hwcomposer.h>
#include <android/log.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>
#include <linux/dma-buf.h>
#include <sync/sync.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <sys/system_properties.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "OssiHWC", __VA_ARGS__)
#define W 1080
#define H 2400
static const int periods[] = {16666667, 8333333};
static const int colors[] = { HAL_COLOR_MODE_NATIVE, HAL_COLOR_MODE_SRGB, HAL_COLOR_MODE_DISPLAY_P3 };
#define COLORS (sizeof(colors)/sizeof(colors[0]))
typedef hwc_composer_device_1_t Hwc;
static struct screen {
	Hwc hw;
	int fd;
	drmModeModeInfo mode[2];
	atomic_uint rate;
	atomic_bool enhance;
	unsigned rates, config;
	bool doze, active, changing;
	unsigned deferred;
	int panel;
	uint32_t conn, crtc, id, pitch, handle;
	size_t size;
	char *buf;
	_Atomic(const hwc_procs_t *) cb;
	atomic_bool vsync, off, quit;
	pthread_t clock;
} lcd;
#include "hdr/scanout.h"
#include "atomic.h"
#include "prime.h"
#ifdef OSSI_FOD
#include "fod.h"
#endif

static pthread_mutex_t pulse_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pulse_wake = PTHREAD_COND_INITIALIZER;

static void *pulse(void *arg)
{
	int64_t last = 0;
	bool hw = false;

	for (;;) {
		pthread_mutex_lock(&pulse_lock);
		while (!lcd.quit && (!lcd.vsync || lcd.off))
			pthread_cond_wait(&pulse_wake, &pulse_lock);
		pthread_mutex_unlock(&pulse_lock);
		if (lcd.quit)
			break;

		drmVBlank vb = { .request = { .type = DRM_VBLANK_RELATIVE, .sequence = 1 } };
		int64_t stamp;
		if (!drmWaitVBlank(lcd.fd, &vb)) {
			stamp = vb.reply.tval_sec * 1000000000LL + vb.reply.tval_usec * 1000LL;
			if (!hw)
				LOG("VSYNC from DRM sequence %u", vb.reply.sequence);
			hw = true;
		} else {
			/* SurfaceFlinger can request VSYNC before the first modeset. */
			struct timespec t = { .tv_nsec = periods[lcd.rate] };
			if (hw && !lcd.off && errno != EINVAL)
				LOG("VSYNC wait failed %d", errno);
			hw = false;
			while (nanosleep(&t, &t) && errno == EINTR) {}
			clock_gettime(CLOCK_MONOTONIC, &t);
			stamp = t.tv_sec * 1000000000LL + t.tv_nsec;
		}
		const hwc_procs_t *cb = lcd.cb;
		if (cb && !lcd.quit && !lcd.off && lcd.vsync && stamp > last) {
			last = stamp;
			cb->vsync(cb, 0, stamp);
		}
	}
	return NULL;
}

static int init_scanout(void)
{
	lcd.quit = lcd.vsync = lcd.off = false;
	lcd.cb = NULL;
	lcd.fd = open("/dev/dri/card0", O_RDWR|O_CLOEXEC);
	if (lcd.fd < 0) return -errno;
	drmModeRes *res = drmModeGetResources(lcd.fd);
	if (!res) return -ENODEV;
	int ok = res->count_connectors == 1 && res->count_crtcs == 1;
	if (ok) {
		lcd.conn = res->connectors[0];
		lcd.crtc = res->crtcs[0];
	}
	drmModeFreeResources(res);
	if (!ok) return -ENODEV;
	drmModeConnector *co = drmModeGetConnector(lcd.fd, lcd.conn);
	if (!co) return -ENODEV;
	for (int i=0; i<co->count_modes; i++) {
		drmModeModeInfo *m = &co->modes[i];
		if (m->hdisplay != W || m->vdisplay != H) continue;
		unsigned hz = (m->clock * 1000ULL + m->htotal*m->vtotal/2) / (m->htotal*m->vtotal);
		if (hz == 60 || hz == 120) lcd.mode[hz == 120] = *m;
	}
	lcd.rates = lcd.mode[1].hdisplay ? 2 : 1;
	lcd.rate = lcd.config = 0;
	lcd.doze = lcd.active = false;
	lcd.changing = true;
	lcd.panel = -1;
	drmModeFreeConnector(co);
	if (!lcd.mode[0].hdisplay) return -EINVAL;
	struct drm_mode_create_dumb cr = {.width=W, .height=H, .bpp=32};
	if (drmIoctl(lcd.fd, DRM_IOCTL_MODE_CREATE_DUMB, &cr)) return -errno;
	lcd.pitch = cr.pitch;
	lcd.handle = cr.handle;
	lcd.size = cr.size;
	if (cr.pitch < W*4 || cr.size < H*(size_t)cr.pitch) return -EINVAL;
	struct drm_mode_map_dumb map = {.handle=cr.handle};
	if (drmIoctl(lcd.fd, DRM_IOCTL_MODE_MAP_DUMB, &map)) return -errno;
	lcd.buf = mmap(NULL, cr.size, PROT_READ|PROT_WRITE, MAP_SHARED, lcd.fd, map.offset);
	if (lcd.buf == MAP_FAILED) return -errno;
	uint32_t handles[4]={cr.handle}, strides[4]={cr.pitch}, off[4]={0};
	if (drmModeAddFB2(lcd.fd,W,H,DRM_FORMAT_XRGB8888,handles,strides,off,&lcd.id,0))
		return -errno;
	LOG("KMS %dx%d pitch %u",W,H,cr.pitch);
	return atomic_init_lcd();
}

/* HWC2On1Adapter merges matching HWC1 timings into one configuration per
 * refresh rate. The colour transform selects the factory seed for that rate. */
#define PANEL_STATE "/sys/class/leds/lcd-backlight/panel_state"
static int apply_panel(void)
{
	int state = (colors[lcd.config % COLORS] == HAL_COLOR_MODE_SRGB) | (lcd.doze << 1);
	if (lcd.panel == state) return 0;
	char data[] = { '0' + (state & 1), ' ', '0' + (state >> 1) };
	int fd = open(PANEL_STATE, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -errno;
	ssize_t n = write(fd, data, sizeof(data));
	int ret = n < 0 ? -errno : n == sizeof(data) ? 0 : -EIO;
	close(fd);
	if (!ret) lcd.panel = state;
	LOG("panel srgb=%d doze=%d status=%d", state & 1, state >> 1, ret);
	return ret;
}

static void request_rate(unsigned rate)
{
	if (lcd.rate != rate) {
		lcd.rate = rate;
		lcd.deferred = 0;
		lcd.changing = true;
	}
}

static int submit_frame(uint32_t fb, int acquire, bool async)
{
	int ret = atomic_present(fb, acquire, async && !lcd.changing);
	if (ret) return ret;
	lcd.active = true;
	if (!lcd.changing) return 0;
	char buf[12] = {0};
	int fd = open("/sys/module/mediatek_drm/parameters/cmd_refresh", O_RDONLY|O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, buf, sizeof(buf) - 1) <= 0) buf[0] = 0;
		close(fd);
	}
	int actual = atoi(buf);
	if (lcd.deferred == 0 || actual == (lcd.rate ? 120 : 60))
		LOG("refresh requested=%u actual=%d", lcd.rate ? 120 : 60, actual);
	if (actual == (lcd.rate ? 120 : 60)) lcd.changing = false;
	else if (lcd.rate && ++lcd.deferred > 1
#ifdef OSSI_FOD
	         && !fod_request()
#endif
	) {
		/* Link setup failed. Return to the known mode before another flip. */
		request_rate(0);
		ret = atomic_present(fb, -1, false);
		if (ret) return ret;
	}
	/* Colour changes during exposure are retried on an unmasked frame. */
	ret = apply_panel();
	if (ret) lcd.panel = -1;
	return ret == -EBUSY ? 0 : ret;
}

#ifdef OSSI_FOD
static unsigned capture_gain(uint32_t serial)
{
	static uint32_t capture;
	static unsigned held_gain;
	if (capture != serial) {
		held_gain = fod_gain();
		capture = serial;
	}
	return held_gain;
}

/* The client target remains compressed. Blend the optical mask on L2,
 * using a second FB view of the existing private dumb buffer. */
static int masked_present(uint32_t id, int acquire, uint32_t serial)
{
	static uint32_t mask;
	if (!kms.overlay[0].id)
		return -ENODEV;
	if (!mask) {
		uint32_t handles[4] = { lcd.handle }, strides[4] = { lcd.pitch }, off[4] = {0};
		int ret = drmModeAddFB2(lcd.fd, W, H, DRM_FORMAT_ABGR8888,
					handles, strides, off, &mask, 0);
		if (ret) return ret;
	}
	unsigned dim = 255 - capture_gain(serial);
	for (int y = 0; y < H; y++) {
		uint32_t *row = (uint32_t *)(lcd.buf + y * lcd.pitch);
		for (int x = 0; x < W; x++)
			row[x] = dim << 24;
	}
	for (unsigned y = 0; y < 190; y++) {
		uint32_t *row = (uint32_t *)(lcd.buf + (2176 - 95 + y) * lcd.pitch) + 540 - 95;
		for (unsigned x = 0; x < 190; x++) {
			const unsigned char *p = ossi_dot + (y * 190 + x) * 4;
			unsigned a = p[3], opacity = a + (255 - a) * dim / 255;
			row[x] = (opacity << 24) | (p[0] * a / 255 << 16) |
				 (p[1] * a / 255 << 8) | (p[2] * a / 255);
		}
	}
	if (fod_mark(serial, mask)) return -EAGAIN;
	kms.layers[1] = (struct scan_layer){ .fb = mask, .height = H, .acquire = -1 };
	kms.count = 2;
	int ret = submit_frame(id, acquire, false);
	kms.count = 0;
	return ret;
}
#endif

static int copy_frame(int fd, off_t size, int stride, int acquire, uint32_t serial)
{
	if (acquire >= 0 && sync_wait(acquire, 1000) < 0)
		return -errno;
	char *addr = mmap(NULL,size,PROT_READ,MAP_SHARED,fd,0);
	if (addr == MAP_FAILED) return -errno;
	struct dma_buf_sync sync = { .flags=DMA_BUF_SYNC_START|DMA_BUF_SYNC_READ };
	if (ioctl(fd,DMA_BUF_IOCTL_SYNC,&sync)) {
		int err = errno;
		munmap(addr,size);
		return -err;
	}
#ifdef OSSI_FOD
	unsigned gain = serial ? capture_gain(serial) : 256;
#endif
	for (int y=0; y<H; y++) {
		uint32_t *src = (uint32_t *)(addr + y*stride*4);
		uint32_t *dst = (uint32_t *)(lcd.buf + y*lcd.pitch);
#ifdef OSSI_FOD
		if (serial) {
			fod_dim_row(dst, src, y, gain);
			continue;
		}
#endif
		for (int x=0; x<W; x++) {
			uint32_t v = src[x];
			dst[x] = 0xff000000 | ((v & 255) << 16) | (v & 0xff00) | ((v >> 16) & 255);
		}
	}
	sync.flags=DMA_BUF_SYNC_END|DMA_BUF_SYNC_READ;
	ioctl(fd,DMA_BUF_IOCTL_SYNC,&sync);
	munmap(addr,size);
#ifdef OSSI_FOD
	if (serial) {
		fod_dot();
		if (fod_mark(serial, lcd.id))
			return -EAGAIN;
	}
#endif
	return submit_frame(lcd.id, -1, false);
}

static int commit(buffer_handle_t h, int acquire, const char **path)
{
	if (!h || h->numFds < 1 || h->numInts < 0)
		return -EINVAL;
	bool mtk = h->numFds == 3 && h->numInts == 76;
	int fd = h->data[mtk ? 1 : 0];
	off_t size = lseek(fd, 0, SEEK_END);
	if (size < W * H * 4 || size > 1152 * H * 4)
		return -ERANGE;
	uint64_t modifier = 0;
	unsigned pitch = size >= 1088 * H * 4 ? 1088 * 4 : W * 4;
	if (mtk && !ossi_buffer_rgb(h, W, H, &pitch, false, &modifier))
		return -EINVAL;
	if (!modifier && !known_linear_size(size))
		return -EINVAL;
	int stride = pitch / 4;
	static off_t last_size;
	if (last_size != size) {
		LOG("target bytes=%lld pitch=%d mapper4=%d", (long long)size, 4 * stride, mtk);
		last_size = size;
	}
	int ret = finish_previous();
	if (ret)
		return ret;

#ifdef OSSI_FOD
	if (lcd.active && lcd.panel < 0) apply_panel();
	uint32_t serial = lcd.doze ? 0 : fod_request();
#endif
	if (modifier == OSSI_AFBC) {
		uint32_t id;
		*path = "afbc";
		ret = import_layer(fd, pitch, H, DRM_FORMAT_XBGR8888, modifier, &id);
		if (ret) return ret;
#ifdef OSSI_FOD
		if (serial) {
			*path = "afbc-mask";
			ret = masked_present(id, acquire, serial);
			if (ret != -EAGAIN) return ret;
		}
#endif
		return submit_frame(id, acquire, true);
	}
#ifdef OSSI_FOD
	if (serial) {
		kms.accepted = false;
		*path = "fod";
		ret = copy_frame(fd, size, stride, acquire, serial);
		if (ret != -EAGAIN || kms.accepted)
			return ret;
	}
#endif
	char mode[PROP_VALUE_MAX] = {0};
	__system_property_get("debug.ossi.hwc", mode);
	if (kms.prime && mtk && known_linear_size(size) && strcmp(mode, "copy")) {
		uint32_t id;
		bool async = strcmp(mode, "sync") != 0;
#ifdef OSSI_HWC_SYNC_DEFAULT
		async = !strcmp(mode, "prime");
#endif
		ret = import_frame(fd, stride * 4, &id);
		if (!ret) {
			*path = async ? "prime" : "sync";
			ret = submit_frame(id, acquire, async);
			/* Never submit a fallback for an accepted transfer. */
			if (!ret || kms.accepted)
				return ret;
		}
		LOG("PRIME unavailable %d, reverting to dumb buffer", ret);
		kms.prime = false;
	}
	*path = "copy";
	return copy_frame(fd, size, stride, acquire, 0);
}

static int64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

bool ossi_has_pq(void) { return kms.pq != 0; }
void ossi_enhance(bool enabled)
{
	if (atomic_exchange(&lcd.enhance, enabled) != enabled)
		LOG("COLOR enhance=%d", enabled);
}
#include "layers.h"
static int prepare(Hwc *dev,size_t n,hwc_display_contents_1_t **d)
{
	if (n && d[0]) {
		bool direct = prepare_stack(d[0]);
		for (size_t i = 0; i < d[0]->numHwLayers; i++)
			if (d[0]->hwLayers[i].compositionType != HWC_FRAMEBUFFER_TARGET)
				d[0]->hwLayers[i].compositionType = direct ? HWC_OVERLAY : HWC_FRAMEBUFFER;
	}
	return 0;
}
/* HWC2On1Adapter runs set() inline but discards its return value. Consume
 * both fields once so a cached present without set() sees success and -1. */
static _Thread_local int set_status;
int take_present_result(int *fd)
{
	int status = set_status;
	set_status = 0;
	*fd = take_present_fence();
	return status;
}
static int present(Hwc *dev,size_t n,hwc_display_contents_1_t **d)
{
	static unsigned count;
	static const char *last_path;
	int ret = 0;
	for (size_t j=0; j<n; j++) {
		if (!d[j]) continue;
		d[j]->retireFenceFd=-1;
		bool direct = !j && d[j]->numHwLayers > 1 &&
			      d[j]->hwLayers[0].compositionType == HWC_OVERLAY;
		/* Do not report a successful no-op and release the prior
		 * DEVICE buffers while scanout is still active. */
		if (!j && !lcd.off && !direct && kms.previous_count > 1 &&
		    (!d[j]->numHwLayers ||
		     d[j]->hwLayers[d[j]->numHwLayers - 1].compositionType != HWC_FRAMEBUFFER_TARGET ||
		     !d[j]->hwLayers[d[j]->numHwLayers - 1].handle))
			ret = -EINVAL;
		if (direct && !lcd.off)
			ret = present_stack(d[j]);
		for (size_t i=0; i<d[j]->numHwLayers; i++) {
			hwc_layer_1_t *l=&d[j]->hwLayers[i];
			l->releaseFenceFd=-1;
			int target = !j && !direct && l->compositionType == HWC_FRAMEBUFFER_TARGET;
			if (target && l->handle && !ret && !lcd.off) {
				const char *path = "none";
				int64_t start = now_us();
				ret = commit(l->handle, l->acquireFenceFd, &path);
				if (++count < 5 || !(count % 120) || path != last_path ||
				    (ret && !(count % 10)))
					LOG("present %u status %d path=%s submit_us=%lld",
					    count, ret, path, (long long)(now_us() - start));
				last_path = path;
			}
			if (l->acquireFenceFd >= 0) {
				close(l->acquireFenceFd);
				l->acquireFenceFd = -1;
			}
		}
	}
	set_status = ret;
	return ret;
}
static void update_clock(atomic_bool *flag, bool value)
{
	pthread_mutex_lock(&pulse_lock);
	*flag = value;
	pthread_cond_signal(&pulse_wake);
	pthread_mutex_unlock(&pulse_lock);
}

static int event(Hwc *d, int index, int what, int enabled)
{
	if (index || what != HWC_EVENT_VSYNC) return -EINVAL;
	update_clock(&lcd.vsync, enabled);
	return 0;
}

static int power(Hwc *d, int index, int mode)
{
	if (index) return -EINVAL;
	bool off = mode == HWC_POWER_MODE_OFF;
	bool doze = mode == HWC_POWER_MODE_DOZE || mode == HWC_POWER_MODE_DOZE_SUSPEND;
	int ret = finish_previous();
	if (ret) return ret;
	LOG("power %d doze=%d active=%d", mode, doze, lcd.active);
	if (off) {
		update_clock(&lcd.off, true);
		ret = atomic_crtc(find_property(lcd.crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE"), 0);
		if (ret) {
			update_clock(&lcd.off, false);
			return ret;
		}
		lcd.active = lcd.doze = false;
		lcd.changing = true;
		lcd.panel = -1;
		return 0;
	}
	if (doze != lcd.doze) {
		/* SystemUI draws the clock BEFORE DOZE_SUSPEND. Preserve the
		 * panel RAM on a live transition. Only cold start needs a blank. */
		if (doze && lcd.active && (lcd.rate || lcd.changing)) {
			ret = atomic_crtc(kms.mode_prop, kms.mode[0]);
			if (ret) goto fail;
			request_rate(0);
		} else if (doze && !lcd.active) {
			request_rate(0);
			memset(lcd.buf, 0, lcd.size);
			ret = submit_frame(lcd.id, -1, false);
			int fd = take_present_fence();
			if (fd >= 0) close(fd);
			if (ret) goto fail;
		}
		lcd.doze = doze;
		if (lcd.active && (ret = apply_panel())) goto fail;
	}
	request_rate(doze ? 0 : lcd.config / COLORS);
	update_clock(&lcd.off, false);
	return 0;
fail:
	LOG("ambient transition failed %d, blanking", ret);
	update_clock(&lcd.off, true);
	atomic_crtc(find_property(lcd.crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE"), 0);
	lcd.active = lcd.doze = false;
	lcd.changing = true;
	lcd.panel = -1;
	return ret;
}
static int query(Hwc *d,int what,int *v)
{
	if(what==HWC_BACKGROUND_LAYER_SUPPORTED) *v=0;
	else if(what==HWC_VSYNC_PERIOD) *v=periods[lcd.rate];
	else return -EINVAL;
	return 0;
}
static void reg(Hwc *d,const hwc_procs_t *cb) {lcd.cb=cb;}
static int configs(Hwc *d,int index,uint32_t *cfg,size_t *n)
{
	if (index) return -EINVAL;
	size_t count = lcd.rates * COLORS;
	if (cfg && count > *n) count = *n;
	if (cfg) for (size_t i=0; i<count; ++i) cfg[i]=i;
	*n=count;
	return 0;
}
static int attrs(Hwc *d,int index,uint32_t cfg,const uint32_t *a,int32_t *v)
{
	if (index || cfg >= lcd.rates * COLORS) return -EINVAL;
	for (;*a;a++,v++) switch (*a) {
	case HWC_DISPLAY_WIDTH: *v=W;break;
	case HWC_DISPLAY_HEIGHT: *v=H;break;
	case HWC_DISPLAY_VSYNC_PERIOD: *v=periods[cfg / COLORS];break;
	case HWC_DISPLAY_COLOR_TRANSFORM: *v=colors[cfg % COLORS];break;
	case HWC_DISPLAY_DPI_X: case HWC_DISPLAY_DPI_Y: *v=409000;break;
	default: return -EINVAL;
	}
	return 0;
}
static int active(Hwc *d,int index) {return index ? -EINVAL : (int)lcd.config;}
static int select_mode(Hwc *d,int index,int mode)
{
	if (index || mode < 0 || (unsigned)mode >= lcd.rates * COLORS) return -EINVAL;
	int ret = finish_previous();
	if (ret) return ret;
	lcd.config = mode;
	if (!lcd.doze) {
		request_rate(lcd.config / COLORS);
		if (lcd.active && apply_panel()) lcd.panel = -1;
	}
	LOG("config=%d hz=%d color=%d", mode, mode / COLORS ? 120 : 60, colors[mode % COLORS]);
	return 0;
}
static int shutdown_hw(hw_device_t *d)
{
	update_clock(&lcd.quit, true);
	pthread_join(lcd.clock,NULL);
#ifdef OSSI_FOD
	if (fod_stop >= 0) {
		while (eventfd_write(fod_stop, 1) && errno == EINTR) {}
		pthread_join(fod_thread, NULL);
		close(fod_stop);
		fod_stop = -1;
	}
#endif
	if (kms.pending >= 0) {
		close(kms.pending);
		kms.pending = -1;
	}
	for (unsigned i = 0; i < sizeof(imports) / sizeof(imports[0]); i++)
		close_frame(&imports[i]);
	drmModeAtomicFree(kms.req);
	drmModeAtomicFree(kms.flip);
	munmap(lcd.buf,lcd.size);
	close(lcd.fd);
	return 0;
}
extern hw_device_t *adapt(Hwc *);
static int start(const hw_module_t *m,const char *name,hw_device_t **dev)
{
	if (strcmp(name,HWC_HARDWARE_COMPOSER)) return -EINVAL;
	int err = init_scanout();
	if (err) {LOG("KMS failed %d",err);return err;}
	lcd.hw=(Hwc){
		.common={.tag=HARDWARE_DEVICE_TAG,.version=HWC_DEVICE_API_VERSION_1_4,
			.module=(hw_module_t *)m,.close=shutdown_hw},
		.prepare=prepare,.set=present,.eventControl=event,.setPowerMode=power,.query=query,
		.registerProcs=reg,.getDisplayConfigs=configs,.getDisplayAttributes=attrs,
		.getActiveConfig=active,.setActiveConfig=select_mode,
	};
	err=pthread_create(&lcd.clock,NULL,pulse,NULL);
	if (err) return -err;
	*dev=adapt(&lcd.hw);
#ifdef OSSI_FOD
	fod_stop = eventfd(0, EFD_CLOEXEC);
	if (fod_stop >= 0 && pthread_create(&fod_thread, NULL, fod_watch, NULL)) {
		close(fod_stop);
		fod_stop = -1;
	}
#endif
	return 0;
}
static hw_module_methods_t methods={.open=start};
hwc_module_t HAL_MODULE_INFO_SYM={.common={
	.tag=HARDWARE_MODULE_TAG,.module_api_version=HWC_MODULE_API_VERSION_0_1,
	.hal_api_version=HARDWARE_HAL_API_VERSION,.id=HWC_HARDWARE_MODULE_ID,
	.name="PEYM00 KMS",.author="OSSI",.methods=&methods,
}};
