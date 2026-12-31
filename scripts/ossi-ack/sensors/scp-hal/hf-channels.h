// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <V2_0/SubHal.h>
#include <algorithm>
#include <fcntl.h>
#include <log/log.h>
#include <mutex>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
#ifndef __aligned
#define __aligned(n) __attribute__((aligned(n)))
#endif
#include "../../../../kernel_ossi_mainline/ossi-7.3/modules/hub/core/hf_sensor_io.h"

namespace android::hardware::sensors::V2_0::implementation {
using namespace ::android::hardware::sensors::V1_0;

// SensorListV1 in PEYM00's sensors.mt6893.so omits these Android types.
// Only expose channels with real samples on this firmware (A297 hf.txt).
// In particular the registered IDs 3, 5, 11 and 20 produce no data.
class HfChannels {
    struct Channel {
        SensorType type;
        uint8_t source;
        const char* name;
        const char* str;
        unsigned gain;
        int minUs;
        float range;
        bool present = false, active = false;
        hf_manager_batch batch{50000000, 0};
        int64_t since = 0, last = 0;
        int lux = -1;
        int handle() const { return static_cast<int>(type); }
    };
    Channel channels[4] = {
        {SensorType::GRAVITY, 9, "Gravity", "android.sensor.gravity", 1000, 20000, 39.2266f},
        {SensorType::LINEAR_ACCELERATION, 10, "Linear acceleration",
            "android.sensor.linear_acceleration", 1000, 20000, 39.2266f},
        {SensorType::GAME_ROTATION_VECTOR, 15, "Game rotation vector",
            "android.sensor.game_rotation_vector", 1000000, 40000, 1},
        // RGBW word 0 is front lux, the same source used by wise_light.
        {SensorType::LIGHT, 70, "STK32600 light", "android.sensor.light", 1, 0, 65535},
    };
    // Per-open subscriptions. hf_manager_find_best_param merges the rates
    // and latency of independent clients, including the original wise_light.
    int fd = open("/dev/hf_manager", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    int stop = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    std::mutex lock;
    std::thread worker;
    sp<IHalProxyCallback> cb;

    static int64_t now() {
        timespec ts{};
        clock_gettime(CLOCK_BOOTTIME, &ts);
        return ts.tv_sec * 1000000000LL + ts.tv_nsec;
    }

    bool send(const Channel& c, int action) {
        hf_manager_cmd cmd{};
        cmd.sensor_type = c.source;
        cmd.action = action;
        if (action == HF_MANAGER_SENSOR_ENABLE) {
            cmd.down_sample = 1;
            cmd.length = sizeof(c.batch);
            memcpy(cmd.data, &c.batch, sizeof(c.batch));
        }
        // The original driver returns the command status, zero on success.
        if (TEMP_FAILURE_RETRY(write(fd, &cmd, sizeof(cmd))) >= 0) return true;
        ALOGE("HF command %d on %d: %s", action, c.source, strerror(errno));
        return false;
    }

    static bool convert(Channel& c, const hf_manager_event& raw, Event& e) {
        e.sensorHandle = c.handle();
        if (raw.action == FLUSH_ACTION) {
            e.sensorType = SensorType::META_DATA;
            e.u.meta.what = MetaDataEventType::META_DATA_FLUSH_COMPLETE;
            e.timestamp = now();
            return true;
        }
        if (raw.action != DATA_ACTION || raw.timestamp <= c.last || raw.timestamp < c.since)
            return false;
        e.sensorType = c.type;
        e.timestamp = raw.timestamp;
        const auto& v = raw.word;
        if (c.type == SensorType::LIGHT) {
            if (v[0] < 0 || v[0] == c.lux) return false;
            e.u.scalar = c.lux = v[0];
        } else {
            const float unit = 1.0f / c.gain;
            if (c.type == SensorType::GAME_ROTATION_VECTOR)
                e.u.vec4 = {v[0]*unit, v[1]*unit, v[2]*unit, v[3]*unit};
            else
                e.u.vec3 = {v[0]*unit, v[1]*unit, v[2]*unit, SensorStatus(raw.accurancy)};
        }
        c.last = raw.timestamp;
        return true;
    }

    void listen() {
        pollfd fds[] = {{fd, POLLIN, 0}, {stop, POLLIN, 0}};
        while (TEMP_FAILURE_RETRY(poll(fds, 2, -1)) > 0) {
            if (fds[1].revents || !(fds[0].revents & POLLIN)) return;
            std::vector<Event> events;
            sp<IHalProxyCallback> target;
            {
                std::lock_guard guard(lock);
                hf_manager_event raw[32];
                ssize_t size = TEMP_FAILURE_RETRY(read(fd, raw, sizeof(raw)));
                if (size < 0 && errno == EAGAIN) continue;
                if (size < 0 || size % sizeof(*raw)) {
                    ALOGE("HF read failed: %zd", size);
                    return;
                }
                for (size_t i = 0; i < size_t(size) / sizeof(*raw); i++) {
                    for (auto& c : channels) {
                        if (!c.active || c.source != raw[i].sensor_type) continue;
                        Event e{};
                        if (convert(c, raw[i], e)) events.push_back(e);
                    }
                }
                target = cb;
            }
            if (!events.empty())
                target->postEvents(events, target->createScopedWakelock(false));
        }
    }

  public:
    ~HfChannels() {
        if (worker.joinable()) {
            eventfd_write(stop, 1);
            worker.join();
        }
        if (fd >= 0) close(fd);
        if (stop >= 0) close(stop);
    }

    void append(hidl_vec<SensorInfo>& list, const hidl_vec<SensorInfo>& mtk) {
        if (fd < 0 || stop < 0) {
            ALOGE("No HF channel for SCP sensors");
            return;
        }
        for (auto& c : channels) {
            auto duplicate = [&](const SensorInfo& s) { return s.type == c.type; };
            if (std::any_of(mtk.begin(), mtk.end(), duplicate) ||
                std::any_of(list.begin(), list.end(), [&](const auto& s) {
                    return duplicate(s) || s.sensorHandle == c.handle();
                })) continue;
            ioctl_packet packet{};
            packet.sensor_type = c.source;
            if (ioctl(fd, HF_MANAGER_REQUEST_SENSOR_INFO, &packet) < 0) continue;
            sensor_info info{};
            memcpy(&info, packet.byte, sizeof(info));
            if (info.sensor_type != c.source || info.gain != c.gain) continue;
            c.present = true;
            const size_t index = list.size();
            list.resize(index + 1);
            auto& s = list[index];
            s.name = c.name;
            s.vendor = "MediaTek";
            s.version = 1;
            s.sensorHandle = c.handle();
            s.type = c.type;
            s.typeAsString = c.str;
            s.maxRange = c.range;
            s.resolution = 1.0f / c.gain;
            s.minDelay = c.minUs;
            s.maxDelay = 1000000;
            if (c.type == SensorType::LIGHT) {
                s.flags = uint32_t(SensorFlagBits::ON_CHANGE_MODE);
                c.batch.delay = 200000000;
            }
        }
    }

    void init(const sp<IHalProxyCallback>& target) {
        std::lock_guard guard(lock);
        cb = target;
        bool present = false;
        for (auto& c : channels) {
            if (c.active) send(c, HF_MANAGER_SENSOR_DISABLE);
            c.active = false;
            present |= c.present;
        }
        if (present && !worker.joinable()) worker = std::thread(&HfChannels::listen, this);
    }

    Channel* find(int id) {
        for (auto& c : channels) if (c.present && c.handle() == id) return &c;
        return nullptr;
    }

    Result activate(Channel& c, bool enable) {
        std::lock_guard guard(lock);
        if (enable == c.active) return Result::OK;
        int64_t start = now();
        if (!send(c, enable ? HF_MANAGER_SENSOR_ENABLE : HF_MANAGER_SENSOR_DISABLE))
            return Result::BAD_VALUE;
        c.active = enable;
        c.since = start;
        c.lux = -1;
        return Result::OK;
    }

    Result batch(Channel& c, int64_t ns, int64_t latency) {
        std::lock_guard guard(lock);
        if (ns < 0 || latency < 0) return Result::BAD_VALUE;
        auto old = c.batch;
        int64_t minNs = c.minUs ? c.minUs * 1000LL : 200000000LL;
        c.batch = {std::clamp<int64_t>(ns, minNs, 1000000000LL), latency};
        if (c.active && !send(c, HF_MANAGER_SENSOR_ENABLE)) {
            c.batch = old;
            return Result::BAD_VALUE;
        }
        return Result::OK;
    }

    Result flush(Channel& c) {
        std::lock_guard guard(lock);
        if (!c.active || !send(c, HF_MANAGER_SENSOR_FLUSH)) return Result::BAD_VALUE;
        return Result::OK;
    }
};
}  // namespace android::hardware::sensors::V2_0::implementation
