// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../input/ft3518-event.h"
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <log/log.h>
#include <mutex>
#include <thread>

namespace android::hardware::sensors::V2_0::implementation {
using namespace ::android::hardware::sensors::V1_0;

// SystemUI DozeSensors owns both registrations, including proximity and
// enrollment checks. No duplicate KEY_WAKEUP or direct Goodix injection.
class Gestures {
  public:
    static constexpr int kTap = 32;
    static constexpr int kPress = 33;
    static bool handles(int id) { return id == kTap || id == kPress; }
    static SensorType type(int id) {
        return static_cast<SensorType>(static_cast<int>(SensorType::DEVICE_PRIVATE_BASE) + id);
    }

    void init(const sp<IHalProxyCallback>& callback) {
        std::lock_guard guard(lock);
        cb = callback;
        if (worker.joinable()) {
            arm(0);
            return;
        }
        fd = open("/proc/touchpanel/wake_gesture", O_CLOEXEC | O_RDWR | O_NONBLOCK);
        if (fd < 0 || stop < 0) {
            ALOGE("OSSI FT3518 gesture endpoint unavailable");
            if (fd >= 0) close(fd);
            fd = -1;
            return;
        }
        worker = std::thread(&Gestures::listen, this);
    }

    ~Gestures() {
        if (worker.joinable()) {
            eventfd_write(stop, 1);
            worker.join();
        }
        if (fd >= 0) close(fd);
        if (stop >= 0) close(stop);
    }

    Result activate(int id, bool enabled) {
        std::lock_guard guard(lock);
        const auto bit = id == kTap ? FT3518_DOUBLETAP : FT3518_PRESS;
        return arm(enabled ? mask | bit : mask & ~bit) ? Result::OK : Result::BAD_VALUE;
    }

  private:
    bool arm(uint8_t next) {
        if (next == mask) return true;
        if (fd < 0 || TEMP_FAILURE_RETRY(write(fd, &next, sizeof(next))) != sizeof(next)) {
            ALOGE("OSSI FT3518 gesture arm failed, mask=%u", next);
            return false;
        }
        mask = next;
        return true;
    }

    void listen() {
        pollfd fds[] = {{fd, POLLIN, 0}, {stop, POLLIN, 0}};
        while (TEMP_FAILURE_RETRY(poll(fds, 2, -1)) > 0) {
            if (fds[1].revents || !(fds[0].revents & POLLIN)) return;
            ft3518_event raw{};
            sp<IHalProxyCallback> target;
            {
                std::lock_guard guard(lock);
                if (TEMP_FAILURE_RETRY(read(fd, &raw, sizeof(raw))) != sizeof(raw)) continue;
                if (!(mask & raw.type)) continue;
                // Wake sensors are one-shot. SensorService expects the HAL
                // to disarm before posting the event and re-arms explicitly.
                if (!arm(mask & ~raw.type)) mask &= ~raw.type;
                target = cb;
            }
            Event e{};
            e.timestamp = raw.timestamp_ns;
            e.sensorHandle = raw.type == FT3518_PRESS ? kPress : kTap;
            e.sensorType = type(e.sensorHandle);
            if (raw.type == FT3518_PRESS) {
                // DozeTriggers uses pixels in [0,1] and contact axes in
                // [3,4]. E1 only has coverage, no major/minor measurement.
                e.u.data[0] = raw.x;
                e.u.data[1] = raw.y;
                e.u.data[2] = raw.area;
            } else {
                e.u.data[0] = 1;
            }
            target->postEvents({e}, target->createScopedWakelock(true));
        }
    }

    std::mutex lock;
    int fd = -1;
    int stop = eventfd(0, EFD_CLOEXEC);
    uint8_t mask = 0;
    sp<IHalProxyCallback> cb;
    std::thread worker;
};
}  // namespace android::hardware::sensors::V2_0::implementation
