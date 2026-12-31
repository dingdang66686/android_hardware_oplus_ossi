// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "vibrator-ossi"
#include "TfaPlayer.h"
#include <android/log.h>
#include <log/log.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

// ODM tfavib_HB 01.05.06. The looper owns PCM, sense data and motor protection.
extern "C" {
int tfavib_looper_init();
extern const unsigned char HB_SetCalibResults_bin_start[];
extern const size_t HB_SetCalibResults_bin_size;
void tfavib_wrp_set_config(void* ctx);
int tfavib_wrp_init(void* ctx);
int tfavib_wrp_send_cmd(int* in, int* out, const unsigned char* data, int size, void* ctx);
int tfavib_wrp_get_calibresults(int* io, void* ctx);
void tfavib_wrp_terminate(void* ctx);
void tfavib_looper_set_gain(int value);
int tfavib_looper_start(int type, int index, int duration, int loop);
int tfavib_looper_stop();
int tfavib_looper_get_status();
}

namespace aidl::android::hardware::vibrator::ossi {
using namespace std::chrono;

namespace {
// The looper owns the library callback. In this build event 8 only logs
// TFAVIB_DAMAGED_LRA and leaves get_status() at 0x10. Observe the existing
// notification without replacing the callback or calling stop on its thread.
// The VI watchdog below is independent of log visibility.
std::atomic<bool> fault{false};
void logTfa(const __android_log_message* msg) {
    if (msg->tag && !strcmp(msg->tag, "tfavib") && msg->message &&
        (strstr(msg->message, "TFAVIB_DAMAGED_LRA") ||
         strstr(msg->message, "TFAVIB_CALIB_DAMAGE") ||
         strstr(msg->message, "LRA damage during normal processing") ||
         strstr(msg->message, "tfavib_process error") ||
         strstr(msg->message, "Unable to read from PCM") ||
         strstr(msg->message, "Unable to write to PCM") ||
         strstr(msg->message, "Unable to open PCM"))) {
        fault = true;
    }
    __android_log_logd_logger(msg);
}

constexpr char kFrames[] = "/sys/module/ossi_afe/parameters/haptic_frames_32";
constexpr char kFeedback[] = "/sys/module/ossi_afe/parameters/vi_live_periods";
// Lowest named gain in the PEYM00 ODM service's preset ladder (0x10c2c).
// This is a board policy, not a TFA fault threshold. Near-silent PCM after
// the DL1 limiter leaves the stock VI estimator with very little signal.
constexpr int kMinWaveformLevel = 56;

// For sustained on() keep the same tone gain as the PEYM00 service.
// At gain 184 the first steady VI window falls to 300..323 counts on
// this board. Keep quiet steps muted, and short pulses amplitude-aware.
constexpr int waveformGain(int level, uint32_t durationMs) {
    return durationMs > 45 ? 255 : level;
}

// tfavib_HB 01.05.06's looper_set_cali_value mistakenly scales the encoded
// F0 again for R0. The wrapper caches the first SetCalibResults command
// process-wide. Prime it before playback using a temporary, PCM-free context.
bool loadCalibration(const int32_t* record) {
    const int64_t values[] = {
        record[1] * 6554LL / 100,  // Re, ODM milliohm conversion
        record[0] * 8192LL / 10,   // F0
        record[2] * 6554LL / 100,  // R0
        record[3] * 131072LL / 10, // Qt
    };
    unsigned char command[15] = {0x00, 0x86, 0x0d};
    if (HB_SetCalibResults_bin_size != sizeof(command) ||
        memcmp(HB_SetCalibResults_bin_start, command, 3) != 0) return false;
    // The DSP accepts signed, big-endian 24-bit words.
    size_t pos = 3;
    for (int64_t v : values) {
        if (v <= 0 || v > 0x7fffff) return false;
        command[pos++] = v >> 16;
        command[pos++] = v >> 8;
        command[pos++] = v;
    }

    alignas(16) unsigned char ctx[128]{};
    int io[5]{};
    tfavib_wrp_set_config(ctx);
    if (tfavib_wrp_init(ctx) != 0) return false;
    const int sent = tfavib_wrp_send_cmd(io, io, command, sizeof(command), ctx);
    memset(io, 0, sizeof(io));
    const bool ok = sent == 0 && tfavib_wrp_get_calibresults(io, ctx) == 0;
    tfavib_wrp_terminate(ctx);
    if (!ok) return false;
    for (size_t i = 0; i < 4; ++i)
        if (io[i + 1] != values[i]) return false;
    return true;
}

bool readCounter(const char* path, unsigned& value) {
    FILE* fp = fopen(path, "re");
    if (!fp) return false;
    const int got = fscanf(fp, "%u", &value);
    fclose(fp);
    return got == 1;
}
}  // namespace

TfaPlayer::TfaPlayer() {
    __android_log_set_logger(logTfa);
    if (tfavib_looper_init() != 0) {
        ALOGE("TFA initialization failed");
        return;
    }
    // The boot helper exports only the board's 20-byte record. The ODM
    // service uses F0 in tenths of Hz, then sends Re, F0, R0, Qt in that order.
    int32_t record[5]{};
    FILE* fp = fopen("/tmp/egl/ossi-vib-calibration", "re");
    const bool valid = fp && fread(record, 1, sizeof(record), fp) == sizeof(record) &&
                       record[0] > 100 && record[0] < 10000;
    if (fp) fclose(fp);
    if (valid) {
        if (!loadCalibration(record)) {
            ALOGE("TFA factory calibration verification failed, inhibiting playback");
            return;
        }
        ALOGI("TFA factory F0=%d dHz, R0=%d mOhm verified", record[0], record[2]);
    } else {
        ALOGW("No valid TFA calibration, retaining ODM library defaults");
    }
    ready = true;
}

bool TfaPlayer::begin() {
    cancelled = false;
    amplitude = 0.f;  // No setAmplitude yet. AIDL only accepts (0, 1].
    return ready && !fault && tfavib_looper_get_status() == 0;
}

bool TfaPlayer::wait(uint32_t ms) {
    const auto until = steady_clock::now() + milliseconds(ms);
    while (!cancelled && !fault && steady_clock::now() < until) std::this_thread::sleep_for(1ms);
    return !cancelled && !fault;
}

int TfaPlayer::level(float gain) const {
    const float a = amplitude.load();
    return int(255.f * gain * (a > 0.f ? a : 1.f) + .5f);
}

bool TfaPlayer::waveform(uint32_t ms) {
    // Android sends on() before the first amplitude. Coalesce the two
    // calls for up to one PCM period, retaining standalone on() support.
    const auto pending = steady_clock::now();
    while (!cancelled && !fault && amplitude == 0.f && steady_clock::now() - pending < 10ms)
        std::this_thread::sleep_for(1ms);

    // Keep quiet steps on the Android timeline without opening PCM or
    // boosting them. Only a later audible step can start a new interval.
    const auto end = steady_clock::now() + milliseconds(ms);
    while (!cancelled && !fault) {
        const auto left = ceil<milliseconds>(end - steady_clock::now()).count();
        if (left <= 0) return true;
        if (level(1.f) < kMinWaveformLevel) {
            std::this_thread::sleep_for(2ms);
            continue;
        }
        if (!drive(-1, left, 1.f, true)) return false;
    }
    return false;
}

bool TfaPlayer::play(int table, uint32_t ms, float gain) {
    return drive(table, ms, gain, false);
}

bool TfaPlayer::drive(int table, uint32_t ms, float gain, bool streaming) {
    if (cancelled || fault) return false;
    if (gain * 255.f < .5f) return wait(ms);
    unsigned frames, live;
    if (!readCounter(kFrames, frames) || !readCounter(kFeedback, live)) {
        ALOGE("Missing AFE feedback monitor, inhibiting TFA playback");
        fault = true;
        return false;
    }
    const unsigned initialLive = live;
    const bool timed = table < 0;
    int applied = -1;
    auto update = [&]() {
        const int requested = level(gain);
        if (streaming && requested < kMinWaveformLevel) return false;
        const int next = streaming ? waveformGain(requested, ms) : requested;
        if (next != applied) tfavib_looper_set_gain(applied = next);
        return true;
    };
    if (!update()) return true;
    if (cancelled || fault) return false;
    const int initialLevel = applied;
    // Type 1 is a timed tone. Type 2 starts one of the ODM short wave tables.
    const auto start = steady_clock::now();
    if (tfavib_looper_start(timed ? 1 : 2, timed ? 0 : table, timed ? ms : -1, 0) != 0) {
        ALOGE("TFA start failed");
        fault = true;
    }

    // State 0x10 means the PCM loop is running, not that the waveform
    // finished. The first write prepares the amplifier before committing
    // samples. Start the effect clock on that commit and explicitly stop it.
    bool started = false;
    auto finish = start;
    auto lastLive = start;
    auto check = start;
    while (!cancelled && !fault) {
        const auto now = steady_clock::now();
        const int state = tfavib_looper_get_status();
        if (state != 5 && state != 0x10) {
            ALOGE("Unexpected TFA status %#x", state);
            fault = true;
            break;
        }
        unsigned value;
        if (!started) {
            if (!readCounter(kFrames, value) || now - start >= 100ms) {
                ALOGE("TFA PCM startup timeout or monitor unavailable");
                fault = true;
                break;
            }
            if (value != frames) {
                started = true;
                finish = now + milliseconds(ms);
                lastLive = now;
                check = now + 15ms;
            }
        }
        if (started && now >= check) {
            if (!readCounter(kFeedback, value) || (value == live && now - lastLive >= 45ms)) {
                ALOGE("TFA VI feedback missing");
                fault = true;
                break;
            }
            if (value != live) lastLive = now;
            live = value;
            check = now + 10ms;
        }
        if (started && now >= finish) break;
        if (!update()) break;
        std::this_thread::sleep_for(2ms);
    }
    tfavib_looper_stop();
    if (tfavib_looper_get_status() != 0) fault = true;
    unsigned finalLive;
    if (!fault && !cancelled && started && ms >= 22 &&
        (!readCounter(kFeedback, finalLive) || finalLive == initialLive)) {
        ALOGE("TFA action ended without VI feedback");
        fault = true;
    }
    if (fault)
        ALOGE("TFA playback inhibited after fault (gain=%d->%d, ms=%u, VI=%u)",
              initialLevel, applied, ms, live - initialLive);
    return !fault && !cancelled && started;
}

}  // namespace aidl::android::hardware::vibrator::ossi
