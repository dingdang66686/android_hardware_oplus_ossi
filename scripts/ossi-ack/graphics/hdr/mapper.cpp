// SPDX-License-Identifier: Apache-2.0
#include "scanout.h"
#include <ui/GraphicBufferMapper.h>
#include <drm_fourcc.h>
#include <sys/stat.h>
#include <android/log.h>
#include <atomic>

// Each failed check is logged at most once, even if a layer stays visible.
#define REQUIRE(field, condition) do { \
    if (!(condition)) { \
        static std::atomic_flag logged; \
        if (!logged.test_and_set()) \
            __android_log_print(ANDROID_LOG_INFO, "OssiHWC", "mapper4 CLIENT: " field); \
        return false; \
    } \
} while (0)

// Composer HAL has already imported this handle in the same process.
// A size/stride guess could accept AFBC, protected or offset allocations.
bool ossi_buffer_rgb(buffer_handle_t h, unsigned width, unsigned height, unsigned *pitch, bool alpha, uint64_t *layout)
{
    REQUIRE("handle", h && h->numFds == 3 && h->numInts == 76 && width && height && pitch && layout);

    auto &m = android::GraphicBufferMapper::get();
    uint64_t w, ht, layers, usage, secure, modifier;
    uint32_t fourcc;
    android::ui::PixelFormat format;
    android::ui::Compression compression;
    std::vector<android::ui::PlaneLayout> planes;
    REQUIRE("usage", !m.getUsage(h, &usage) && !(usage & GRALLOC_USAGE_PROTECTED));
    REQUIRE("protection", !m.getProtectedContent(h, &secure) && !secure);
    REQUIRE("width", !m.getWidth(h, &w) && w == width);
    REQUIRE("height", !m.getHeight(h, &ht) && ht == height);
    REQUIRE("layers", !m.getLayerCount(h, &layers) && layers == 1);
    REQUIRE("requested format", !m.getPixelFormatRequested(h, &format));
    REQUIRE("fourcc", !m.getPixelFormatFourCC(h, &fourcc));
    REQUIRE("channel order",
            (format == android::ui::PixelFormat::RGBA_8888 && fourcc == DRM_FORMAT_ABGR8888) ||
            (!alpha && format == android::ui::PixelFormat::RGBX_8888 &&
             (fourcc == DRM_FORMAT_XBGR8888 || fourcc == DRM_FORMAT_ABGR8888)));
    REQUIRE("modifier", !m.getPixelFormatModifier(h, &modifier) &&
            (modifier == DRM_FORMAT_MOD_LINEAR || modifier == OSSI_AFBC));
    if (!modifier)
        REQUIRE("compression", !m.getCompression(h, &compression) &&
                compression == android::ui::Compression::NONE);
    REQUIRE("planes", !m.getPlaneLayouts(h, &planes) && planes.size() == 1);

    const auto &p = planes[0];
    struct stat st = {};
    if (modifier == OSSI_AFBC) {
        REQUIRE("wide block", width == 1080 && height <= 2400 && p.offsetInBytes == 0 &&
                p.strideInBytes == 4352);
        const int64_t rows = (height + 7) / 8;
        const int64_t bytes = ((544 * rows + 1023) & ~1023LL) + 4352 * 8 * rows;
        REQUIRE("AFBC bytes", !fstat(h->data[1], &st) && st.st_size >= bytes &&
                st.st_size <= ((bytes + 4095) & ~4095LL));
        *pitch = p.strideInBytes;
        *layout = modifier;
        return true;
    }
    *layout = DRM_FORMAT_MOD_LINEAR;
    REQUIRE("layout", p.offsetInBytes == 0 && p.sampleIncrementInBits == 32 &&
            p.widthInSamples >= width && p.heightInSamples >= height);
    REQUIRE("pitch", p.strideInBytes >= 4LL * width && p.strideInBytes <= UINT32_MAX &&
            !(p.strideInBytes & 3) && p.widthInSamples <= p.strideInBytes / 4);
    REQUIRE("allocation", !fstat(h->data[1], &st) && st.st_size / p.strideInBytes >= height &&
            p.totalSizeInBytes / p.strideInBytes >= height);
    *pitch = p.strideInBytes;
    return true;
}
