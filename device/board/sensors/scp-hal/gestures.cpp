// SPDX-License-Identifier: Apache-2.0
// Keep MTK handling its own channels and the original ODM sub-HAL
// as the only reader of m_virtual_sensor_misc, including its wake locks.
#define LOG_TAG "OssiSCP"
#include <V2_0/SubHal.h>
#include <algorithm>
#include <dlfcn.h>
#include "../ossi-gestures.h"
#include "hf-channels.h"

namespace android::hardware::sensors::V2_0::implementation {
using namespace ::android::hardware::sensors::V1_0;

static ISensorsSubHal* subhal(const char* path, int flags) {
    void* library = dlopen(path, RTLD_LOCAL | RTLD_NOW | flags);
    if (!library) {
        ALOGE("Cannot open %s: %s", path, dlerror());
        return nullptr;
    }
    auto get = reinterpret_cast<decltype(&sensorsHalGetSubHal)>(
            dlsym(library, "sensorsHalGetSubHal"));
    uint32_t version = 0;
    ISensorsSubHal* hal = get ? get(&version) : nullptr;
    return version == SUB_HAL_2_0_VERSION ? hal : nullptr;
}

static constexpr uint32_t triggerFlags =
        uint32_t(SensorFlagBits::ONE_SHOT_MODE) | uint32_t(SensorFlagBits::WAKE_UP);

static SensorInfo trigger(int id, const char* name, SensorType type,
                          const char* str, const char* vendor, float range = 1) {
    SensorInfo info{};
    info.sensorHandle = id;
    info.name = name;
    info.type = type;
    info.typeAsString = str;
    info.vendor = vendor;
    info.version = 1;
    info.maxRange = range;
    info.resolution = 1;
    info.minDelay = -1;
    info.flags = triggerFlags;
    info.requiredPermission = "android.permission.DEVICE_POWER";
    return info;
}

// Only used when the board exposes the private on-change pickup detector
// without the native trigger. Retain its handle and translate it in place.
class Pickup final : public IHalProxyCallback {
    ISensorsSubHal* const odm;
    const int id;
    const sp<IHalProxyCallback> target;
    std::vector<int32_t> wakeIds;
    std::mutex lock;
    bool armed = false;
    int64_t since = 0;

  public:
    Pickup(ISensorsSubHal* hal, int handle, const sp<IHalProxyCallback>& cb,
           const hidl_vec<SensorInfo>& list) : odm(hal), id(handle), target(cb) {
        for (const auto& s : list)
            if (s.flags & SensorFlagBits::WAKE_UP) wakeIds.push_back(s.sensorHandle);
    }

    Result activate(bool enable) {
        std::lock_guard guard(lock);
        if (enable == armed) return Result::OK;
        timespec now{};
        if (enable && clock_gettime(CLOCK_BOOTTIME, &now)) return Result::BAD_VALUE;
        Result result = odm->activate(id, enable);
        if (result == Result::OK) {
            armed = enable;
            since = now.tv_sec * 1000000000LL + now.tv_nsec;
        }
        return result;
    }

    void postEvents(const std::vector<Event>& events, ScopedWakelock wake) override {
        std::vector<Event> out;
        out.reserve(events.size());
        bool needsWake = false;
        for (const Event& e : events) {
            if (e.sensorHandle != id) {
                out.push_back(e);
                needsWake |= std::find(wakeIds.begin(), wakeIds.end(), e.sensorHandle)
                             != wakeIds.end();
                continue;
            }
            // PEYM00 reports an edge with value=0 and an incrementing count.
            // Consume one DATA_ACTION per arm, independent of the optional value.
            if (e.sensorType == SensorType::META_DATA) continue;
            std::lock_guard guard(lock);
            if (!armed || e.timestamp < since) continue;
            // A one-shot HAL must disarm before reporting to SensorService.
            Result result = odm->activate(id, false);
            if (result != Result::OK) ALOGE("Pickup disable failed: %d", int(result));
            armed = false;
            Event event{};
            event.sensorHandle = id;
            event.timestamp = e.timestamp;
            event.sensorType = SensorType::PICK_UP_GESTURE;
            event.u.scalar = 1.0f;
            out.push_back(event);
            needsWake = true;
        }
        if (out.empty()) return;
        // A filtered pickup can leave a batch of only non-wake events.
        if (needsWake != wake.isLocked())
            target->postEvents(out, target->createScopedWakelock(needsWake));
        else
            target->postEvents(out, std::move(wake));
    }
    ScopedWakelock createScopedWakelock(bool locked) override {
        return target->createScopedWakelock(locked);
    }
    Return<void> onDynamicSensorsConnected(const hidl_vec<SensorInfo>& list) override {
        return target->onDynamicSensorsConnected(list);
    }
    Return<void> onDynamicSensorsDisconnected(const hidl_vec<int32_t>& list) override {
        return target->onDynamicSensorsDisconnected(list);
    }
};

class Scp final : public ISensorsSubHal {
    Gestures touch;
    HfChannels hf;
    ISensorsSubHal* const odm = subhal("/odm/lib64/oplus.sensors.ssc.so", 0);
    int pickupId = -1;
    sp<Pickup> pickup;
    hidl_vec<SensorInfo> list;

  public:
    Scp() {
        // The MTK factory returns the same singleton. Query only the copy
        // already loaded by MultiHAL. Do not initialize a second poller.
        auto* mtk = subhal("/vendor/lib64/hw/android.hardware.sensors@2.X-subhal-mediatek.so",
                           RTLD_NOLOAD);
        bool native = false;
        hidl_vec<SensorInfo> mtkList;
        if (mtk) mtk->getSensorsList([&](const auto& sensors) {
            mtkList = sensors;
            for (const auto& s : sensors) native |= s.type == SensorType::PICK_UP_GESTURE;
        });
        if (odm) odm->getSensorsList([&](const auto& sensors) { list = sensors; });
        for (const auto& s : list) native |= s.type == SensorType::PICK_UP_GESTURE;
        if (!native) for (auto& s : list) {
            if (s.typeAsString != "android.sensor.pickup_detect") continue;
            pickupId = s.sensorHandle;
            s = trigger(pickupId, "OPLUS Pickup", SensorType::PICK_UP_GESTURE,
                        "android.sensor.pick_up_gesture", "OPLUS");
            break;
        }
        size_t n = list.size();
        list.resize(n + 2);
        list[n] = trigger(Gestures::kTap, "OSSI FT3518 Double Tap",
                Gestures::type(Gestures::kTap), "oplus.sensor.double_tap", "FocalTech");
        list[n + 1] = trigger(Gestures::kPress, "OSSI FT3518 UDFPS Press",
                Gestures::type(Gestures::kPress), "oplus.sensor.udfps_long_press", "FocalTech", 2400);
        hf.append(list, mtkList);
        ALOGI("MTK=%d ODM=%zu native pickup=%d adapted handle=%d", !!mtk, n, native, pickupId);
    }
    const std::string getName() override { return "OPLUS+FT3518+SCP"; }
    Return<void> getSensorsList(getSensorsList_cb cb) override {
        cb(list);
        return Void();
    }
    Return<Result> initialize(const sp<IHalProxyCallback>& cb) override {
        touch.init(cb);
        hf.init(cb);
        if (!odm) return Result::OK;
        if (pickupId < 0) return odm->initialize(cb);
        if (pickup) pickup->activate(false);
        pickup = new Pickup(odm, pickupId, cb, list);
        return odm->initialize(pickup);
    }
    Return<Result> activate(int32_t id, bool enable) override {
        if (auto* ch = hf.find(id)) return hf.activate(*ch, enable);
        if (Gestures::handles(id)) return touch.activate(id, enable);
        if (id == pickupId && pickup) return pickup->activate(enable);
        if (!odm) return Result::BAD_VALUE;
        return odm->activate(id, enable);
    }
    Return<Result> batch(int32_t id, int64_t ns, int64_t latency) override {
        if (auto* ch = hf.find(id)) return hf.batch(*ch, ns, latency);
        if (Gestures::handles(id)) return Result::OK;
        if (!odm) return Result::BAD_VALUE;
        if (id == pickupId) return odm->batch(id, 200000000, 0);
        return odm->batch(id, ns, latency);
    }
    Return<Result> flush(int32_t id) override {
        if (auto* ch = hf.find(id)) return hf.flush(*ch);
        if (!odm || Gestures::handles(id) || id == pickupId) return Result::BAD_VALUE;
        return odm->flush(id);
    }
    Return<void> debug(const hidl_handle& fd, const hidl_vec<hidl_string>& args) override {
        if (!odm) return Void();
        return odm->debug(fd, args);
    }
    Return<Result> setOperationMode(OperationMode mode) override {
        if (!odm) return mode == OperationMode::NORMAL ? Result::OK : Result::INVALID_OPERATION;
        return odm->setOperationMode(mode);
    }
    Return<Result> injectSensorData(const Event& e) override {
        if (!odm || hf.find(e.sensorHandle) || Gestures::handles(e.sensorHandle) || e.sensorHandle == pickupId)
            return Result::INVALID_OPERATION;
        return odm->injectSensorData(e);
    }
    Return<void> registerDirectChannel(const SharedMemInfo& info, registerDirectChannel_cb cb) override {
        if (odm) return odm->registerDirectChannel(info, cb);
        cb(Result::INVALID_OPERATION, 0);
        return Void();
    }
    Return<Result> unregisterDirectChannel(int32_t id) override {
        if (!odm) return Result::INVALID_OPERATION;
        return odm->unregisterDirectChannel(id);
    }
    Return<void> configDirectReport(int32_t id, int32_t channel, RateLevel rate,
                                    configDirectReport_cb cb) override {
        if (odm && !hf.find(id) && !Gestures::handles(id) && id != pickupId)
            return odm->configDirectReport(id, channel, rate, cb);
        cb(Result::INVALID_OPERATION, 0);
        return Void();
    }
};
}  // namespace android::hardware::sensors::V2_0::implementation

extern "C" ISensorsSubHal* sensorsHalGetSubHal(uint32_t* version) {
    if (version) *version = SUB_HAL_2_0_VERSION;
    static android::sp<android::hardware::sensors::V2_0::implementation::Scp> hal =
            new android::hardware::sensors::V2_0::implementation::Scp();
    return hal.get();
}
