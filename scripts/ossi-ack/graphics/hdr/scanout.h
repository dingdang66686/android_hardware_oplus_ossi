// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include <stdint.h>
/* AFBC 32x8, split, sparse, YTR, linear headers. */
#define OSSI_AFBC UINT64_C(0x0800000000000072)
#include <stddef.h>
#include <hardware/hwcomposer.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Count includes skipped HWC1 layers but excludes the final framebuffer target. */
bool ossi_layer_sdr(size_t index, size_t count, int color_mode);
/* PEYM00 mapper4 pixel fd = h->data[1]. Output pitch is in bytes. */
bool ossi_buffer_rgb(buffer_handle_t h, unsigned width, unsigned height, unsigned *pitch, bool alpha, uint64_t *layout);
/* Only normal SDR sRGB may opt into the MTK COLOR preset. */
bool ossi_has_pq(void);
void ossi_enhance(bool enabled);

#ifdef __cplusplus
}
#endif
