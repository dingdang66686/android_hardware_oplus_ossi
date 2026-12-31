// SPDX-License-Identifier: Apache-2.0
// Extend the shipped thermal 2.0 implementation. Keep its battery policy,
// callback socket and legacy 1.0 API. This service never writes to sysfs.
#define LOG_TAG "ossi-thermal"
#include <android/hardware/thermal/2.0/IThermal.h>
#include <hidl/HidlTransportSupport.h>
#include <log/log.h>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>
#include "ossi-sysfs.h"
#include "ossi-watch.h"

namespace {
using namespace android::hardware::thermal::V2_0;
using android::hardware::thermal::V1_0::ThermalStatus;
using android::hardware::thermal::V1_0::ThermalStatusCode;
using android::hardware::Return;
using android::hardware::Void;
using android::sp;
#include "ossi-zones.h"

constexpr char kRoot[] = "/sys/class/thermal";
using Severity = ThrottlingSeverity;
using Listener = sp<IThermalChangedCallback>;

float degrees(const std::string& file) {
    int milli;
    return ossi::number(file, &milli) ? milli / 1000.f : NAN;
}

// The A88 passive trip is attached to the SoC maximum, not each CPU sensor.
Severity severity(const std::string& zone) {
    for (const auto& [type, path] : ossi::paths(zone, "cdev")) {
        bool cpu = false;
        for (const Cooler& c : kCoolers) {
            if (c.type == CoolingType::CPU && type == c.name) {
                cpu = true;
                break;
            }
        }
        int state;
        if (cpu && ossi::number(path + "/cur_state", &state) && state > 0)
            return Severity::LIGHT;
    }
    return Severity::NONE;
}

class Thermal final : public IThermal {
    const sp<IThermal> vendor;
    // HIDL 2.0 requires stable built-in sensors and thresholds across queries.
    // Cooling devices can register later, after sys.boot_completed.
    const ossi::Paths paths = ossi::paths(kRoot, "thermal_zone");
    const float passive = [this] {
        auto it = paths.find("lvts-max");
        if (it == paths.end() || ossi::text(it->second + "/trip_point_0_type") != "passive")
            return NAN;
        return degrees(it->second + "/trip_point_0_temp");
    }();
    std::mutex lock;
    std::vector<Listener> listeners;
    Severity previous = Severity::NONE;

    void update() {
        auto it = paths.find("lvts-max");
        if (it == paths.end()) return;
        Severity now = severity(it->second);
        std::vector<Listener> targets;
        {
            std::lock_guard guard(lock);
            if (previous == now) return;
            previous = now;
            targets = listeners;
        }
        Temperature t{TemperatureType::UNKNOWN, "lvts-max", degrees(it->second + "/temp"), now};
        for (const auto& cb : targets) {
            if (!cb->notifyThrottling(t).isOk()) {
                std::lock_guard guard(lock);
                std::erase(listeners, cb);
            }
        }
    }

    static int receive(nl_msg* msg, void* context) {
        auto* hdr = nlmsg_hdr(msg);
        if (genlmsg_valid_hdr(hdr, 0) && genlmsg_hdr(hdr)->cmd == THERMAL_GENL_EVENT_CDEV_STATE_UPDATE)
            static_cast<Thermal*>(context)->update();
        return NL_OK;
    }

public:
    explicit Thermal(const sp<IThermal>& base) : vendor(base) {}

    void watch() {
        auto* sk = ossi::watch(receive, this);
        if (!sk) {
            ALOGW("Cooling events unavailable, read-only queries remain active");
            return;
        }
        update();
        ALOGI("Watching thermal cooling events");
        std::thread([sk, owner = sp<Thermal>::fromExisting(this)] {
            for (;;) {
                int ret = nl_recvmsgs_default(sk);
                if (ret < 0 && ret != -NLE_INTR && ret != -NLE_AGAIN) {
                    ALOGE("Thermal event read failed: %d", ret);
                    break;
                }
            }
            nl_socket_free(sk);
        }).detach();
    }

    Return<void> getTemperatures(getTemperatures_cb cb) override {
        return vendor->getTemperatures(cb);
    }
    Return<void> getCpuUsages(getCpuUsages_cb cb) override {
        return vendor->getCpuUsages(cb);
    }
    Return<void> getCoolingDevices(getCoolingDevices_cb cb) override {
        return vendor->getCoolingDevices(cb);
    }

    Return<void> getCurrentTemperatures(bool filter, TemperatureType type,
                                        getCurrentTemperatures_cb cb) override {
        std::vector<Temperature> out;
        auto append = [&] {
            for (const Zone& z : kZones) {
                if (filter && z.type != type) continue;
                auto it = paths.find(z.name);
                if (it == paths.end()) continue;
                auto& path = it->second;
                auto level = it->first == "lvts-max" ? severity(path) : Severity::NONE;
                out.push_back({z.type, z.name, degrees(path + "/temp"), level});
            }
            cb({}, out);
        };
        if (filter && type != TemperatureType::BATTERY) {
            append();
            return Void();
        }
        return vendor->getCurrentTemperatures(true, TemperatureType::BATTERY,
            [&](const ThermalStatus& status, const auto& data) {
                if (status.code != ThermalStatusCode::SUCCESS) return cb(status, {});
                out.assign(data.begin(), data.end());
                append();
            });
    }

    Return<void> getTemperatureThresholds(bool filter, TemperatureType type,
                                          getTemperatureThresholds_cb cb) override {
        std::vector<TemperatureThreshold> out;
        auto append = [&] {
            for (const Zone& z : kZones) {
                if (filter && z.type != type) continue;
                auto it = paths.find(z.name);
                if (it == paths.end()) continue;
                TemperatureThreshold t{};
                t.type = z.type;
                t.name = z.name;
                t.vrThrottlingThreshold = NAN;
                for (int i = 0; i <= int(Severity::SHUTDOWN); ++i)
                    t.hotThrottlingThresholds[i] = t.coldThrottlingThresholds[i] = NAN;
                if (it->first == "lvts-max")
                    t.hotThrottlingThresholds[int(Severity::LIGHT)] = passive;
                out.push_back(t);
            }
            cb({}, out);
        };
        if (filter && type != TemperatureType::BATTERY) {
            append();
            return Void();
        }
        return vendor->getTemperatureThresholds(true, TemperatureType::BATTERY,
            [&](const ThermalStatus& status, const auto& data) {
                if (status.code != ThermalStatusCode::SUCCESS) return cb(status, {});
                out.assign(data.begin(), data.end());
                append();
            });
    }

    Return<void> getCurrentCoolingDevices(bool filter, CoolingType type,
                                           getCurrentCoolingDevices_cb cb) override {
        std::vector<CoolingDevice> out;
        auto paths = ossi::paths(kRoot, "cooling_device");
        for (const Cooler& c : kCoolers) {
            if (filter && c.type != type) continue;
            auto it = paths.find(c.name);
            if (it == paths.end()) continue;
            int state, maximum;
            if (!ossi::number(it->second + "/cur_state", &state) ||
                !ossi::number(it->second + "/max_state", &maximum) ||
                state < 0 || state > maximum) {
                cb({ThermalStatusCode::FAILURE, "Invalid cooling state"}, {});
                return Void();
            }
            out.push_back({c.type, c.name, uint64_t(state)});
        }
        cb({}, out);
        return Void();
    }

    Return<void> registerThermalChangedCallback(const Listener& listener, bool filter,
            TemperatureType type, registerThermalChangedCallback_cb cb) override {
        return vendor->registerThermalChangedCallback(listener, filter, type,
            [&](const ThermalStatus& status) {
                if (status.code == ThermalStatusCode::SUCCESS &&
                    (!filter || type == TemperatureType::UNKNOWN)) {
                    std::lock_guard guard(lock);
                    listeners.push_back(listener);
                }
                cb(status);
            });
    }
    Return<void> unregisterThermalChangedCallback(const Listener& listener,
            unregisterThermalChangedCallback_cb cb) override {
        return vendor->unregisterThermalChangedCallback(listener, [&](const ThermalStatus& status) {
            if (status.code == ThermalStatusCode::SUCCESS) {
                std::lock_guard guard(lock);
                std::erase_if(listeners, [&](const auto& l) {
                    return android::hardware::interfacesEqual(l, listener);
                });
            }
            cb(status);
        });
    }
};
} // namespace

int main() {
    android::hardware::configureRpcThreadpool(1, true);
    auto vendor = IThermal::tryGetService("default", true);
    if (!vendor || vendor->isRemote()) {
        ALOGE("Local MTK thermal implementation missing");
        return 1;
    }
    auto service = sp<Thermal>::make(vendor);
    service->watch();
    if (service->registerAsService() != android::OK) return 1;
    ALOGI("MTK thermal 2.0 with OSSI zones ready");
    android::hardware::joinRpcThreadpool();
    return 1;
}
