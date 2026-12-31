// SPDX-License-Identifier: Apache-2.0
/* The MT6893 port exposes L1 (opaque) and L2/L3 (premultiplied) on
 * both halves. Validate the entire stack before offering DEVICE to SF. */
static unsigned stack_count, afbc_layers;
static bool stack_failed;

static bool prepare_stack(hwc_display_contents_1_t *d)
{
	if (!kms.overlay[1].id || !kms.prime || lcd.doze || lcd.off ||
	    d->numHwLayers < 2 || d->numHwLayers > 4 ||
	    d->hwLayers[d->numHwLayers - 1].compositionType != HWC_FRAMEBUFFER_TARGET)
		return false;
#ifdef OSSI_FOD
	if (fod_request())
		return false;
#endif
	char mode[PROP_VALUE_MAX] = {0};
	__system_property_get("debug.ossi.planes", mode);
	if (stack_failed || !strcmp(mode, "0"))
		return false;
	unsigned n = d->numHwLayers - 1;
	afbc_layers = 0;
	for (unsigned i = 0; i < n; i++) {
		hwc_layer_1_t *l = &d->hwLayers[i];
		hwc_rect_t r = l->displayFrame;
		hwc_frect_t s = l->sourceCropf;
		unsigned pitch;
		uint64_t modifier;
		bool sdr = ossi_layer_sdr(i, n, colors[lcd.config % COLORS]);
		if (l->flags & HWC_SKIP_LAYER || !l->handle || l->transform ||
		    l->planeAlpha != 255 || l->compositionType != HWC_FRAMEBUFFER ||
		    l->blending != (i ? HWC_BLENDING_PREMULT : HWC_BLENDING_NONE) ||
		    r.left || r.right != W || r.top < 0 || r.bottom > H || r.bottom <= r.top ||
		    (!i && (r.top || r.bottom != H)) || r.bottom - r.top < 64 ||
		    s.left != 0 || s.top != 0 || s.right != W || s.bottom != r.bottom - r.top ||
		    !sdr) {
			static unsigned reported;
			unsigned bit = 1u << (i * 8 + 4 * !!(l->flags & HWC_SKIP_LAYER)
					      + 2 * !sdr + !!l->transform);
			if (n == 3 && !(reported & bit)) {
				reported |= bit;
				LOG("CLIENT layer=%u flags=%x type=%d blend=%x alpha=%u tr=%d sdr=%d wh=%dx%d crop=%gx%g",
				    i, l->flags, l->compositionType, l->blending, l->planeAlpha, l->transform,
				    sdr, r.right-r.left, r.bottom-r.top, s.right-s.left, s.bottom-s.top);
			}
			return false;
		}
		unsigned height = r.bottom - r.top;
		if (!ossi_buffer_rgb(l->handle, W, height, &pitch, i != 0, &modifier) ||
		    (pitch != W * 4 && pitch != 1088 * 4))
			return false;
		struct scan_layer *out = &kms.layers[i];
		out->height = height;
		if (modifier) afbc_layers |= 1u << i;
		out->y = r.top;
		if (import_layer(l->handle->data[1], pitch, height,
				 i ? DRM_FORMAT_ABGR8888 : DRM_FORMAT_XBGR8888, modifier, &out->fb))
			return false;
	}
	return true;
}

static int present_stack(hwc_display_contents_1_t *d)
{
	int ret = finish_previous();
	if (ret) return ret;
	kms.count = d->numHwLayers - 1;
	for (unsigned i = 0; i < kms.count; i++)
		kms.layers[i].acquire = d->hwLayers[i].acquireFenceFd;
	/* HWC2 releases the previous frame. Even NONBLOCK swaps wait for
	 * its hw_done, sent after GCE EOF in mtk_cmd_commit_tail. The
	 * current frame stays owned by SF until the following present.
	 * Never pass its RDMA-start fence as a HWC1 release fence. */
	char mode[PROP_VALUE_MAX] = {0};
	__system_property_get("debug.ossi.planes", mode);
	ret = submit_frame(kms.layers[0].fb, kms.layers[0].acquire, strcmp(mode, "sync") != 0);
	if (ret) stack_failed = true;
	if (ret || ++stack_count <= 4 || !(stack_count % 120))
		LOG("OVL stack=%u layers=%u ret=%d afbc=%x", stack_count, kms.count, ret, afbc_layers);
	kms.count = 0;
	return ret;
}
