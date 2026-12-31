// SPDX-License-Identifier: Apache-2.0
// Composer 2.3 requires both methods even for a fixed-brightness handoff.
#include <hwc2on1adapter/HWC2On1Adapter.h>
#include <hardware/hwcomposer.h>
#include <android/log.h>
#include <sched.h>
#include <sys/system_properties.h>
#include <algorithm>
#include <mutex>
#include <vector>
#include "hdr/scanout.h"
static decltype(hwc2_device_t::getFunction) legacy;

// HWC2On1Adapter::Layer::setDataspace drops its argument. Keep that value
// alongside each HWC2 id and mirror assignHwc1LayerIds()'s increasing z order.
// Only this built-in display exists. Never guess across ambiguous z or count.
namespace {
struct Entry {
    hwc2_layer_t id;
    uint32_t z = 0;
    int32_t space = HAL_DATASPACE_UNKNOWN;
};
std::vector<Entry> layers;
std::mutex layer_lock;
bool dirty;
HWC2_PFN_CREATE_LAYER create_legacy;
HWC2_PFN_DESTROY_LAYER destroy_legacy;
HWC2_PFN_SET_LAYER_Z_ORDER z_legacy;
HWC2_PFN_SET_LAYER_DATASPACE space_legacy;
HWC2_PFN_GET_CLIENT_TARGET_SUPPORT target_legacy;
HWC2_PFN_GET_COLOR_MODES modes_legacy;
HWC2_PFN_SET_COLOR_MODE color_legacy;

int32_t create_layer(hwc2_device_t *d, hwc2_display_t display, hwc2_layer_t *id)
{
    int32_t rc = create_legacy(d, display, id);
    if (rc == HWC2_ERROR_NONE) {
        std::lock_guard guard(layer_lock);
        layers.push_back({*id});
        dirty = true;
    }
    return rc;
}
int32_t destroy_layer(hwc2_device_t *d, hwc2_display_t display, hwc2_layer_t id)
{
    int32_t rc = destroy_legacy(d, display, id);
    if (rc == HWC2_ERROR_NONE) {
        std::lock_guard guard(layer_lock);
        std::erase_if(layers, [id](auto &e) { return e.id == id; });
    }
    return rc;
}
int32_t set_z(hwc2_device_t *d, hwc2_display_t display, hwc2_layer_t id, uint32_t z)
{
    int32_t rc = z_legacy(d, display, id, z);
    if (rc == HWC2_ERROR_NONE) {
        std::lock_guard guard(layer_lock);
        for (auto &e : layers) if (e.id == id && e.z != z) {
            e.z = z;
            dirty = true;
        }
    }
    return rc;
}
int32_t set_space(hwc2_device_t *d, hwc2_display_t display, hwc2_layer_t id, int32_t space)
{
    int32_t rc = space_legacy(d, display, id, space);
    if (rc == HWC2_ERROR_NONE) {
        std::lock_guard guard(layer_lock);
        for (auto &e : layers) if (e.id == id) e.space = space;
    }
    return rc;
}
bool srgb(int32_t space)
{
    return space == HAL_DATASPACE_V0_SRGB || space == HAL_DATASPACE_SRGB;
}
// HWC1 only probes RGBA8888/UNKNOWN. The same scanout supports both opaque
// client target formats and both calibrated SDR modes at each refresh rate.
int32_t target_support(hwc2_device_t *d, hwc2_display_t display, uint32_t w,
                       uint32_t h, int32_t format, int32_t space)
{
    if ((format == HAL_PIXEL_FORMAT_RGBX_8888 || format == HAL_PIXEL_FORMAT_RGBA_8888) &&
        (space == HAL_DATASPACE_UNKNOWN || srgb(space) || space == HAL_DATASPACE_DISPLAY_P3))
        return target_legacy(d, display, w, h, HAL_PIXEL_FORMAT_RGBA_8888, HAL_DATASPACE_UNKNOWN);
    return target_legacy(d, display, w, h, format, space);
}
bool enhance_supported(int32_t mode)
{
    return mode == HAL_COLOR_MODE_SRGB && ossi_has_pq();
}
int32_t render_intents(hwc2_device_t *d, hwc2_display_t display, int32_t mode,
                       uint32_t *count, int32_t *out)
{
    if (!count) return HWC2_ERROR_BAD_PARAMETER;
    int32_t modes[3];
    uint32_t n = std::size(modes);
    int32_t rc = modes_legacy(d, display, &n, modes);
    if (rc != HWC2_ERROR_NONE) return rc;
    if (std::find(modes, modes + n, mode) == modes + n) return HWC2_ERROR_BAD_PARAMETER;
    const int32_t intents[] = {HAL_RENDER_INTENT_COLORIMETRIC, HAL_RENDER_INTENT_ENHANCE};
    uint32_t supported = enhance_supported(mode) ? 2 : 1;
    if (out) {
        supported = std::min(*count, supported);
        std::copy_n(intents, supported, out);
    }
    *count = supported;
    return HWC2_ERROR_NONE;
}
int32_t set_intent(hwc2_device_t *d, hwc2_display_t display, int32_t mode, int32_t intent)
{
    if (intent < HAL_RENDER_INTENT_COLORIMETRIC || intent > HAL_RENDER_INTENT_TONE_MAP_ENHANCE)
        return HWC2_ERROR_BAD_PARAMETER;
    if (intent != HAL_RENDER_INTENT_COLORIMETRIC &&
        !(intent == HAL_RENDER_INTENT_ENHANCE && enhance_supported(mode)))
        return HWC2_ERROR_UNSUPPORTED;
    int32_t rc = color_legacy(d, display, mode);
    // Even a same-mode request can switch between COLORIMETRIC and ENHANCE.
    if (rc == HWC2_ERROR_NONE) ossi_enhance(intent == HAL_RENDER_INTENT_ENHANCE);
    return rc;
}
int32_t set_mode(hwc2_device_t *d, hwc2_display_t display, int32_t mode)
{
    return set_intent(d, display, mode, HAL_RENDER_INTENT_COLORIMETRIC);
}
}
bool ossi_layer_sdr(size_t i, size_t count, int mode)
{
    std::lock_guard guard(layer_lock);
    if (i >= count || layers.size() != count) return false;
    if (dirty) {
        std::sort(layers.begin(), layers.end(), [](auto &a, auto &b) { return a.z < b.z; });
        dirty = false;
    }
    const auto &e = layers[i];
    if ((i && layers[i - 1].z == e.z) || (i + 1 < count && layers[i + 1].z == e.z))
        return false;
    // PQ/HLG, extended range, untagged and gamut conversions stay in
    // RenderEngine. Neither the OVL plane nor the panel consumes PQ directly.
    return (mode == HAL_COLOR_MODE_SRGB && srgb(e.space)) ||
           (mode == HAL_COLOR_MODE_DISPLAY_P3 && e.space == HAL_DATASPACE_DISPLAY_P3);
}
static int32_t capabilities(hwc2_device_t *, hwc2_display_t, uint32_t *count, uint32_t *out)
{
    if (!out || *count) {
        if (out) out[0] = HWC2_DISPLAY_CAPABILITY_DOZE;
        *count = 1;
    }
    return HWC2_ERROR_NONE;
}
static int32_t brightness(hwc2_device_t *, hwc2_display_t, float)
{
    return HWC2_ERROR_UNSUPPORTED;
}
static int32_t has_brightness(hwc2_device_t *, hwc2_display_t, bool *supported)
{
    *supported = false;
    return HWC2_ERROR_NONE;
}
// HWC1's retire fence refers to another frame. Use the current KMS
// commit's OUT_FENCE_PTR for this single physical display instead.
#include <unistd.h>
extern "C" int take_present_result(int *fd);
static HWC2_PFN_PRESENT_DISPLAY present_legacy;
static int32_t present(hwc2_device_t *d, hwc2_display_t display, int32_t *out)
{
    // The LOS 2.3 service runs its main thread at FIFO 2. A HIDL pool
    // thread can take over this call with SCHED_OTHER. Match the main
    // thread only for present, leaving the rest of the pool untouched.
    int policy = sched_getscheduler(0);
    bool restore = false;
    if ((policy & ~SCHED_RESET_ON_FORK) == SCHED_OTHER) {
        char value[PROP_VALUE_MAX] = {};
        __system_property_get("debug.ossi.present_fifo", value);
        sched_param priority = { .sched_priority = 2 };
        if (value[0] != '0')
            restore = sched_setscheduler(0, SCHED_FIFO | SCHED_RESET_ON_FORK, &priority) == 0;
    }
    int32_t retire = -1;
    int32_t status = present_legacy(d, display, &retire);
    if (restore) {
        sched_param normal = {};
        if (sched_setscheduler(0, policy, &normal))
            __android_log_print(ANDROID_LOG_ERROR, "OssiHWC",
                                "Failed to restore HWC scheduler policy %d", policy);
    }
    if (retire >= 0) close(retire);
    int fd;
    if (take_present_result(&fd) && status == HWC2_ERROR_NONE)
        status = HWC2_ERROR_NO_RESOURCES;
    if (status != HWC2_ERROR_NONE) {
        if (fd >= 0) close(fd);
        *out = -1;
        return status;
    }
    *out = fd;
    return HWC2_ERROR_NONE;
}
static void kms_caps(hwc2_device_t *, uint32_t *count, int32_t *)
{
    *count = 0;
}
static hwc2_function_pointer_t lookup(hwc2_device_t *d, int32_t desc)
{
    switch (desc) {
    case HWC2_FUNCTION_CREATE_LAYER:
        return reinterpret_cast<hwc2_function_pointer_t>(create_layer);
    case HWC2_FUNCTION_DESTROY_LAYER:
        return reinterpret_cast<hwc2_function_pointer_t>(destroy_layer);
    case HWC2_FUNCTION_SET_LAYER_Z_ORDER:
        return reinterpret_cast<hwc2_function_pointer_t>(set_z);
    case HWC2_FUNCTION_SET_LAYER_DATASPACE:
        return reinterpret_cast<hwc2_function_pointer_t>(set_space);
    case HWC2_FUNCTION_GET_CLIENT_TARGET_SUPPORT:
        return reinterpret_cast<hwc2_function_pointer_t>(target_support);
    case HWC2_FUNCTION_GET_RENDER_INTENTS:
        return reinterpret_cast<hwc2_function_pointer_t>(render_intents);
    case HWC2_FUNCTION_SET_COLOR_MODE_WITH_RENDER_INTENT:
        return reinterpret_cast<hwc2_function_pointer_t>(set_intent);
    case HWC2_FUNCTION_SET_COLOR_MODE:
        return reinterpret_cast<hwc2_function_pointer_t>(set_mode);
    case HWC2_FUNCTION_PRESENT_DISPLAY:
        return reinterpret_cast<hwc2_function_pointer_t>(present);
    case HWC2_FUNCTION_GET_DISPLAY_CAPABILITIES:
        return reinterpret_cast<hwc2_function_pointer_t>(capabilities);
    case HWC2_FUNCTION_SET_DISPLAY_BRIGHTNESS:
        return reinterpret_cast<hwc2_function_pointer_t>(brightness);
    case HWC2_FUNCTION_GET_DISPLAY_BRIGHTNESS_SUPPORT:
        return reinterpret_cast<hwc2_function_pointer_t>(has_brightness);
    default:
        return legacy(d, desc);
    }
}
extern "C" hw_device_t *adapt(hwc_composer_device_1_t *hw)
{
    auto *dev = new android::HWC2On1Adapter(hw);
    dev->common.tag = HARDWARE_DEVICE_TAG;
    dev->common.version = HWC_DEVICE_API_VERSION_2_0;
    dev->common.module = hw->common.module;
    legacy = dev->getFunction;
    {
        std::lock_guard guard(layer_lock);
        layers.clear();
    }
    create_legacy = reinterpret_cast<HWC2_PFN_CREATE_LAYER>(legacy(dev, HWC2_FUNCTION_CREATE_LAYER));
    destroy_legacy = reinterpret_cast<HWC2_PFN_DESTROY_LAYER>(legacy(dev, HWC2_FUNCTION_DESTROY_LAYER));
    z_legacy = reinterpret_cast<HWC2_PFN_SET_LAYER_Z_ORDER>(legacy(dev, HWC2_FUNCTION_SET_LAYER_Z_ORDER));
    space_legacy = reinterpret_cast<HWC2_PFN_SET_LAYER_DATASPACE>(legacy(dev, HWC2_FUNCTION_SET_LAYER_DATASPACE));
    target_legacy = reinterpret_cast<HWC2_PFN_GET_CLIENT_TARGET_SUPPORT>(
            legacy(dev, HWC2_FUNCTION_GET_CLIENT_TARGET_SUPPORT));
    modes_legacy = reinterpret_cast<HWC2_PFN_GET_COLOR_MODES>(legacy(dev, HWC2_FUNCTION_GET_COLOR_MODES));
    color_legacy = reinterpret_cast<HWC2_PFN_SET_COLOR_MODE>(legacy(dev, HWC2_FUNCTION_SET_COLOR_MODE));
    present_legacy = reinterpret_cast<HWC2_PFN_PRESENT_DISPLAY>(
            legacy(dev, HWC2_FUNCTION_PRESENT_DISPLAY));
    dev->getCapabilities = kms_caps;
    dev->getFunction = lookup;
    return &dev->common;
}
