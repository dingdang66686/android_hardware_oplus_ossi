// SPDX-License-Identifier: Apache-2.0
/* PEYM00. The only extra scanout copy is during optical capture. */
#include <stdio.h>
#include <arm_neon.h>
#include "ossi-dot.h"
_Static_assert(sizeof(ossi_dot) == 190 * 190 * 4, "stock G3S dot size");
#define FOD_FRAME "/sys/kernel/oplus_display/fod_frame"

static uint32_t fod_request(void)
{
	static int fd = -1;
	char buf[24];
	if (fd < 0)
		fd = open(FOD_FRAME, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ssize_t n = pread(fd, buf, sizeof(buf) - 1, 0);
	if (n <= 0) {
		close(fd);
		fd = -1;
		return 0;
	}
	buf[n] = 0;
	return strtoul(buf, NULL, 10);
}

/* Non-BOE brightness_alpha_lut in the 21061 OPlus display driver. */
static unsigned fod_gain(void)
{
	static const unsigned lut[][2] = {
		{0,255},{5,238},{7,237},{10,231},{20,227},{35,220},{60,209},
		{90,206},{150,193},{280,170},{460,149},{650,127},
		{850,121},{1000,110},{1150,98},{1300,82},
		{1500,76},{1700,66},{1900,53},{2047,36},
	};
	char buf[16];
	int fd = open("/sys/class/leds/lcd-backlight/brightness", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 48;
	int n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return 48;
	buf[n] = 0;
	unsigned v = strtoul(buf, NULL, 10);
	for (unsigned i = 1; i < sizeof(lut)/sizeof(lut[0]); i++) {
		if (v > lut[i][0])
			continue;
		const unsigned *a = lut[i-1], *b = lut[i];
		return 255 - a[1] + (v-a[0]) * (a[1]-b[1]) / (b[0]-a[0]);
	}
	return 128;
}

/* The panel's DITHER block cannot recover fractions lost in the XRGB copy.
 * Round the Q8 products on an 8x8 Bayer grid before writing this buffer.
 * Keep RGB thresholds identical and fixed to the physical screen so grey
 * stays neutral, including across frame repeats and both panel halves. */
static void fod_dim_row(uint32_t *restrict dst, const uint32_t *restrict src,
			unsigned y, unsigned gain)
{
	static const uint8_t rank[8][8] = {
		{ 0,32, 8,40, 2,34,10,42}, {48,16,56,24,50,18,58,26},
		{12,44, 4,36,14,46, 6,38}, {60,28,52,20,62,30,54,22},
		{ 3,35,11,43, 1,33, 9,41}, {51,19,59,27,49,17,57,25},
		{15,47, 7,39,13,45, 5,37}, {63,31,55,23,61,29,53,21},
	};
	_Static_assert(W % 8 == 0, "complete Bayer rows");
	uint8x8_t scale = vdup_n_u8(gain);
	uint16x8_t bias = vaddq_u16(vshll_n_u8(vld1_u8(rank[y & 7]), 2), vdupq_n_u16(2));
	for (unsigned x = 0; x < W; x += 8) {
		uint8x8x4_t rgba = vld4_u8((const uint8_t *)(src + x)), bgrx;
		for (unsigned i = 0; i < 3; i++)
			bgrx.val[i] = vshrn_n_u16(vmlal_u8(bias, rgba.val[2-i], scale), 8);
		bgrx.val[3] = vdup_n_u8(255);
		vst4_u8((uint8_t *)(dst + x), bgrx);
	}
}

/* Actual physical coordinates, independent of Android display rotation.
 * Draw only into the composer's private XRGB buffer, never into app buffers. */
static void fod_dot(void)
{
	for (unsigned y = 0; y < 190; y++) {
		uint32_t *dst = (uint32_t *)(lcd.buf + (2176 - 95 + y)*lcd.pitch) + 540 - 95;
		for (unsigned x = 0; x < 190; x++) {
			const unsigned char *p = ossi_dot + (y * 190 + x) * 4;
			unsigned a = p[3], b = 255 - a;
			if (!a)
				continue;
			unsigned out = 0xff000000;
			for (unsigned i = 0; i < 3; i++)
				out |= ((a*p[i] + b*((dst[x] >> (8*i)) & 255))/255) << (8*i);
			dst[x] = out;
		}
	}
}

static int fod_mark(uint32_t serial, uint32_t id)
{
	char buf[32];
	int n = snprintf(buf, sizeof(buf), "%u %u", serial, id);
	int fd = open(FOD_FRAME, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	int ret = write(fd, buf, n) == n ? 0 : -EAGAIN;
	close(fd);
	return ret;
}

#ifdef OSSI_FOD
#include <poll.h>
#include <sys/eventfd.h>

/* Wake SF even when the lock screen is static and VSYNC is disabled.
 * Use a separate sysfs fd so normal frame reads never consume this edge. */
static int fod_stop = -1;
static pthread_t fod_thread;

static void *fod_watch(void *arg)
{
	int fd = open(FOD_FRAME, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	struct pollfd p[] = {{fd, POLLPRI, 0}, {fod_stop, POLLIN, 0}};
	char buf[24];
	while (!lcd.quit && pread(fd, buf, sizeof(buf), 0) > 0) {
		int ret;
		do {
			ret = poll(p, 2, -1);
		} while (ret < 0 && errno == EINTR);
		if (ret <= 0 || p[1].revents || !(p[0].revents & POLLPRI))
			break;
		const hwc_procs_t *cb = lcd.cb;
		if (cb && cb->invalidate && !lcd.quit && !lcd.off)
			cb->invalidate(cb);
	}
	close(fd);
	return NULL;
}
#endif
