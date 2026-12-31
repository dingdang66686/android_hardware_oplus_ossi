/* SPDX-License-Identifier: Apache-2.0 */
/* Keep a small set of GEM handles alive. PRIME returns the same handle for
 * the same dma-buf on a DRM file, even when binder changes the fd number. */
struct imported_frame {
	uint32_t handle, pitch, id, height, format;
	uint64_t modifier;
};
static struct imported_frame imports[12];

static void close_frame(struct imported_frame *entry)
{
	if (!entry->handle)
		return;
	/* CLOSEFB drops our reference without disabling a still-visible plane. */
	drmModeCloseFB(lcd.fd, entry->id);
	drmCloseBufferHandle(lcd.fd, entry->handle);
	*entry = (struct imported_frame){0};
}

static int import_layer(int fd, uint32_t pitch, uint32_t height, uint32_t format, uint64_t modifier, uint32_t *id)
{
	uint32_t handles[4] = {0}, strides[4] = {pitch}, off[4] = {0};
	if (drmPrimeFDToHandle(lcd.fd, fd, handles))
		return -errno;
	for (unsigned i = 0; i < sizeof(imports) / sizeof(imports[0]); i++) {
		if (imports[i].handle != handles[0])
			continue;
		if (imports[i].pitch != pitch || imports[i].height != height || imports[i].format != format ||
		    imports[i].modifier != modifier)
			return -EINVAL;
		/* Keep the current stack at the front until commit. */
		struct imported_frame hit = imports[i];
		memmove(imports + 1, imports, i * sizeof(hit));
		imports[0] = hit;
		*id = hit.id;
		return 0;
	}
	uint64_t mods[4] = { modifier };
	int ret = modifier ?
		drmModeAddFB2WithModifiers(lcd.fd, W, height, format, handles, strides, off,
					   mods, id, DRM_MODE_FB_MODIFIERS) :
		drmModeAddFB2(lcd.fd, W, height, format,
				handles, strides, off, id, 0);
	if (ret) {
		drmCloseBufferHandle(lcd.fd, handles[0]);
		return ret;
	}
	size_t last = sizeof(imports) / sizeof(imports[0]) - 1;
	close_frame(&imports[last]);
	memmove(imports + 1, imports, last * sizeof(imports[0]));
	imports[0] = (struct imported_frame){ handles[0], pitch, *id, height, format, modifier };
	return 0;
}

static int import_frame(int fd, uint32_t pitch, uint32_t *id)
{
	return import_layer(fd, pitch, H, DRM_FORMAT_XBGR8888, 0, id);
}

static bool known_linear_size(off_t size)
{
	/* PEYM00 mapper4 RGBX is normally 1088 pixels, offset zero. Never infer
	 * a direct-import layout from the size of a larger tiled allocation. */
	return size == 1088 * H * 4 || size == W * H * 4 ||
	       size == ((W * H * 4 + 4095) & ~4095);
}
