/* SPDX-License-Identifier: Apache-2.0 */
/* One fixed display, one serialized HWC present operation at a time. */
struct overlay_plane {
	uint32_t id, fb, crtc, src_x, src_y, src_w, src_h, x, y, w, h, in;
};
struct scan_layer {
	uint32_t fb, y, height;
	int acquire;
};
static struct {
	drmModeAtomicReq *req, *flip;
	int cursor, flip_cursor;
	uint32_t pq, plane, mode[2], mode_prop, fb_prop, in_prop;
	int32_t out;
	int pending;
	bool prime, accepted;
	struct overlay_plane overlay[2];
	struct scan_layer layers[3];
	unsigned count, previous_count;
} kms = { .pending = -1, .previous_count = 3 };

static _Thread_local int last_fence = -1;
static int take_present_fence(void)
{
	int fd = last_fence;
	last_fence = -1;
	return fd;
}

static uint32_t find_property(uint32_t obj, uint32_t type, const char *name)
{
	drmModeObjectProperties *props = drmModeObjectGetProperties(lcd.fd, obj, type);
	uint32_t id = 0;

	if (!props)
		return 0;
	for (unsigned i = 0; i < props->count_props; i++) {
		drmModePropertyRes *p = drmModeGetProperty(lcd.fd, props->props[i]);
		if (!p)
			continue;
		if (!strcmp(p->name, name))
			id = p->prop_id;
		drmModeFreeProperty(p);
		if (id)
			break;
	}
	drmModeFreeObjectProperties(props);
	return id;
}

static int atomic_init_lcd(void)
{
	kms.prime = false;
	if (drmSetClientCap(lcd.fd, DRM_CLIENT_CAP_ATOMIC, 1))
		return -errno;
	drmModePlaneRes *planes = drmModeGetPlaneResources(lcd.fd);
	if (!planes)
		return -ENODEV;
	/* Ossi registers the primary first and immutable L2/L3 in z order. */
	if (planes->count_planes == 1 || planes->count_planes == 3)
		kms.plane = planes->planes[0];
	if (planes->count_planes == 3) {
		for (unsigned i = 0; i < 2; i++) {
			struct overlay_plane *p = &kms.overlay[i];
			p->id = planes->planes[i + 1];
#define PROP(field, name) do { \
	p->field = find_property(p->id, DRM_MODE_OBJECT_PLANE, name); \
	if (!p->field) { drmModeFreePlaneResources(planes); return -ENOENT; } \
} while (0)
			PROP(fb, "FB_ID"); PROP(crtc, "CRTC_ID");
			PROP(src_x, "SRC_X"); PROP(src_y, "SRC_Y");
			PROP(src_w, "SRC_W"); PROP(src_h, "SRC_H");
			PROP(x, "CRTC_X"); PROP(y, "CRTC_Y");
			PROP(w, "CRTC_W"); PROP(h, "CRTC_H");
			PROP(in, "IN_FENCE_FD");
#undef PROP
		}
	}
	LOG("KMS primary=%u overlays=%u,%u", kms.plane, kms.overlay[0].id, kms.overlay[1].id);
	drmModeFreePlaneResources(planes);
	if (!kms.plane)
		return -ENODEV;
	drmModePlane *plane = drmModeGetPlane(lcd.fd, kms.plane);
	if (plane) {
		for (unsigned i = 0; i < plane->count_formats; i++)
			if (plane->formats[i] == DRM_FORMAT_XBGR8888)
				kms.prime = true;
		drmModeFreePlane(plane);
	}
	kms.pq = find_property(lcd.crtc, DRM_MODE_OBJECT_CRTC, "MTK_COLOR_ENHANCE");
	kms.fb_prop = find_property(kms.plane, DRM_MODE_OBJECT_PLANE, "FB_ID");
	kms.in_prop = find_property(kms.plane, DRM_MODE_OBJECT_PLANE, "IN_FENCE_FD");
	if (!kms.fb_prop)
		return -ENOENT;
	kms.mode_prop = find_property(lcd.crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID");
	if (!kms.mode_prop) return -ENOENT;
	for (unsigned i = 0; i < lcd.rates; i++) {
		int rc = drmModeCreatePropertyBlob(lcd.fd, &lcd.mode[i], sizeof(lcd.mode[i]), &kms.mode[i]);
		if (rc) return rc;
	}
	kms.req = drmModeAtomicAlloc();
	if (!kms.req)
		return -ENOMEM;

	/* Fixed geometry and output pointer. libdrm sorts a private copy per commit. */
#define ADD(obj, type, name, value) do { \
	uint32_t id = find_property(obj, DRM_MODE_OBJECT_##type, #name); \
	if (!id) return -ENOENT; \
	int rc = drmModeAtomicAddProperty(kms.req, obj, id, value); \
	if (rc < 0) return rc; \
} while (0)
	ADD(lcd.conn, CONNECTOR, CRTC_ID, lcd.crtc);
	ADD(lcd.crtc, CRTC, ACTIVE, 1);
	ADD(lcd.crtc, CRTC, OUT_FENCE_PTR, (uintptr_t)&kms.out);
	ADD(kms.plane, PLANE, CRTC_ID, lcd.crtc);
	ADD(kms.plane, PLANE, SRC_X, 0);
	ADD(kms.plane, PLANE, SRC_Y, 0);
	ADD(kms.plane, PLANE, SRC_W, W << 16);
	ADD(kms.plane, PLANE, SRC_H, H << 16);
	ADD(kms.plane, PLANE, CRTC_X, 0);
	ADD(kms.plane, PLANE, CRTC_Y, 0);
	ADD(kms.plane, PLANE, CRTC_W, W);
	ADD(kms.plane, PLANE, CRTC_H, H);
#undef ADD
	kms.cursor = drmModeAtomicGetCursor(kms.req);
	/* In steady state only the CRTC out-fence and plane updates are
	 * required. Keep the full request intact for power/mode transitions. */
	kms.flip = drmModeAtomicAlloc();
	if (!kms.flip) return -ENOMEM;
	uint32_t out = find_property(lcd.crtc, DRM_MODE_OBJECT_CRTC, "OUT_FENCE_PTR");
	if (!out || drmModeAtomicAddProperty(kms.flip, lcd.crtc, out, (uintptr_t)&kms.out) < 0)
		return -ENOENT;
	kms.flip_cursor = drmModeAtomicGetCursor(kms.flip);
	LOG("KMS PRIME XBGR=%d explicit acquire=%d", kms.prime, !!kms.in_prop);
	return 0;
}

/* OUT_FENCE marks RDMA start. swap_state waits for the preceding hw_done
 * (DSI EOF) on the next commit. The reusable copy buffer stays blocking. */
static int finish_previous(void)
{
	if (kms.pending < 0)
		return 0;
	if (sync_wait(kms.pending, 1000) < 0)
		return -errno;
	close(kms.pending);
	kms.pending = -1;
	return 0;
}

static int atomic_crtc(uint32_t prop, uint32_t value)
{
	if (!prop) return -ENOENT;
	drmModeAtomicReq *req = drmModeAtomicAlloc();
	if (!req) return -ENOMEM;
	int ret = drmModeAtomicAddProperty(req, lcd.crtc, prop, value);
	if (ret >= 0)
		ret = drmModeAtomicCommit(lcd.fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
	drmModeAtomicFree(req);
	return ret;
}

static int commit_planes(uint32_t fb, int acquire, bool async, bool flip)
{
	kms.accepted = false;
	drmModeAtomicReq *req = flip ? kms.flip : kms.req;
	drmModeAtomicSetCursor(req, flip ? kms.flip_cursor : kms.cursor);
	int ret;
	if (!flip) {
		ret = drmModeAtomicAddProperty(req, lcd.crtc, kms.mode_prop, kms.mode[lcd.rate]);
		if (ret < 0) return ret;
	}
	if (kms.pq) {
		bool enhance = lcd.enhance && !lcd.doze && colors[lcd.config % COLORS] == HAL_COLOR_MODE_SRGB;
		ret = drmModeAtomicAddProperty(req, lcd.crtc, kms.pq, enhance);
		if (ret < 0) return ret;
	}
	ret = drmModeAtomicAddProperty(req, kms.plane, kms.fb_prop, fb);
	if (ret < 0)
		return ret;
	if (acquire >= 0) {
		if (kms.in_prop) {
			ret = drmModeAtomicAddProperty(req, kms.plane, kms.in_prop, acquire);
			if (ret < 0)
				return ret;
		} else if (sync_wait(acquire, 1000) < 0) {
			return -errno;
		}
	}
	/* Detach unused planes in the very same commit, including FOD. */
	for (unsigned i = 0; i < 2 && kms.overlay[i].id; i++) {
		const struct overlay_plane *p = &kms.overlay[i];
		const struct scan_layer *l = &kms.layers[i + 1];
		bool on = kms.count > i + 1;
		/* A plane detached on both sides gets a fake commit that can
		 * hold off the next nonblocking flip until cleanup. */
		if (!on && kms.previous_count <= i + 1)
			continue;
#define SET(field, value) do { \
	ret = drmModeAtomicAddProperty(req, p->id, p->field, value); \
	if (ret < 0) return ret; \
} while (0)
		SET(fb, on ? l->fb : 0);
		SET(crtc, on ? lcd.crtc : 0);
		if (on) {
			SET(src_x, 0); SET(src_y, 0);
			SET(src_w, W << 16); SET(src_h, l->height << 16);
			SET(x, 0); SET(y, l->y); SET(w, W); SET(h, l->height);
			if (l->acquire >= 0) SET(in, l->acquire);
		}
#undef SET
	}
	uint32_t flags = flip ? 0 : DRM_MODE_ATOMIC_ALLOW_MODESET;
	if (async)
		flags |= DRM_MODE_ATOMIC_NONBLOCK;
	kms.out = -1;
	ret = drmModeAtomicCommit(lcd.fd, req, flags, NULL);
	if (ret == -EBUSY && async) {
		/* flip_done can trail out-fence notification by a few instructions. */
		ret = drmModeAtomicCommit(lcd.fd, req, flags & ~DRM_MODE_ATOMIC_NONBLOCK, NULL);
		async = false;
	}
	if (ret)
		return ret;
	kms.accepted = true;
	kms.previous_count = kms.count;
	if (kms.out < 0)
		return -EIO;

	if (last_fence >= 0)
		close(last_fence);
	last_fence = kms.out;
	if (async) {
		kms.pending = fcntl(kms.out, F_DUPFD_CLOEXEC, 0);
		if (kms.pending < 0 && sync_wait(kms.out, 1000) < 0) {
			/* The transfer was accepted. Keep its fence for finish_previous(). */
			kms.pending = take_present_fence();
			return -errno;
		}
	}
	return 0;
}

static int atomic_present(uint32_t fb, int acquire, bool async)
{
	bool flip = kms.flip && lcd.active && !lcd.changing && async;
	int ret = commit_planes(fb, acquire, async, flip);
	if (flip && !kms.accepted && ret == -EINVAL) {
		LOG("Plane-only flip rejected, retrying full state");
		ret = commit_planes(fb, acquire, async, false);
	}
	return ret;
}
