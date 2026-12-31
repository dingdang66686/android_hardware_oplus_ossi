// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <atomic>
#include <cstdint>

namespace aidl::android::hardware::vibrator::ossi {

class TfaPlayer {
  public:
    TfaPlayer();
    bool begin();
    void stop() { cancelled = true; }
    void setAmplitude(float gain) { amplitude = gain; }
    bool wait(uint32_t ms);
    bool waveform(uint32_t ms);
    bool play(int table, uint32_t ms, float gain);

  private:
    int level(float gain) const;
    bool drive(int table, uint32_t ms, float gain, bool streaming);
    bool ready = false;
    std::atomic<bool> cancelled{false};
    std::atomic<float> amplitude{0.f};
};

}  // namespace aidl::android::hardware::vibrator::ossi
