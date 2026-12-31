/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */
#define LOG_TAG "vibrator-ossi"

#include "Vibrator.h"

#include <utility>

namespace aidl::android::hardware::vibrator::ossi {

constexpr uint32_t kDoubleGapMs = 60;

float Vibrator::gainForStrength(EffectStrength strength) {
    switch (strength) {
        case EffectStrength::LIGHT:
            return 0.4f;
        case EffectStrength::MEDIUM:
            return 0.7f;
        case EffectStrength::STRONG:
        default:
            return 1.0f;
    }
}

const Vibrator::Clip* Vibrator::clipForEffect(Effect effect) {
    // On PEYM00, tables 0 and 1 decay after 13 ms. Let the factory
    // engine drive the calibrated resonance for the Android gesture pulses.
    static constexpr Clip kTick{-1, 35};
    static constexpr Clip kClick{-1, 45};
    static constexpr Clip kDouble{-1, 45, true};
    static constexpr Clip kTexture{0, 35};
    static constexpr Clip kThud{3, 45};
    static constexpr Clip kPop{2, 30};
    static constexpr Clip kHeavyClick{-1, 80};
    switch (effect) {
        case Effect::CLICK:
            return &kClick;
        case Effect::DOUBLE_CLICK:
            return &kDouble;
        case Effect::TICK:
            return &kTick;
        case Effect::TEXTURE_TICK:
            return &kTexture;
        case Effect::THUD:
            return &kThud;
        case Effect::POP:
            return &kPop;
        case Effect::HEAVY_CLICK:
            return &kHeavyClick;
        default:
            return nullptr;
    }
}

const Vibrator::Clip* Vibrator::clipForPrimitive(CompositePrimitive primitive) {
    switch (primitive) {
        case CompositePrimitive::CLICK: return clipForEffect(Effect::CLICK);
        case CompositePrimitive::THUD: return clipForEffect(Effect::THUD);
        case CompositePrimitive::LIGHT_TICK: return clipForEffect(Effect::TICK);
        default: return nullptr;
    }
}

Vibrator::Vibrator() : worker(&Vibrator::run, this) {}

Vibrator::~Vibrator() {
    off();
    {
        std::lock_guard guard(lock);
        quitting = true;
    }
    changed.notify_all();
    worker.join();
}

void Vibrator::run() {
    std::unique_lock guard(lock);
    for (;;) {
        changed.wait(guard, [this] { return quitting || pending; });
        if (quitting) return;
        Job job = std::exchange(pending, {});
        guard.unlock();
        bool ok = job(player);
        guard.lock();
        auto cb = std::move(completion);
        busy = false;
        changed.notify_all();
        guard.unlock();
        if (ok && cb) cb->onComplete();
        guard.lock();
    }
}

ndk::ScopedAStatus Vibrator::post(Job job, std::shared_ptr<IVibratorCallback> cb) {
    std::unique_lock guard(lock);
    if (busy) {
        completion.reset();
        player.stop();
        changed.wait(guard, [this] { return !busy; });
    }
    if (!player.begin()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    busy = true;
    pending = std::move(job);
    completion = std::move(cb);
    changed.notify_all();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    *_aidl_return = int32_t(IVibrator::CAP_ON_CALLBACK) | IVibrator::CAP_PERFORM_CALLBACK |
                    IVibrator::CAP_AMPLITUDE_CONTROL | IVibrator::CAP_COMPOSE_EFFECTS;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    std::unique_lock guard(lock);
    completion.reset();
    player.stop();
    changed.wait(guard, [this] { return !busy; });
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    if (timeoutMs <= 0) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    return post([timeoutMs](TfaPlayer& p) { return p.waveform(timeoutMs); }, callback);
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    const Clip* clip = clipForEffect(effect);
    if (!clip) return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    if (strength < EffectStrength::LIGHT || strength > EffectStrength::STRONG)
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    *_aidl_return = clip->doublePulse ? 2 * clip->ms + kDoubleGapMs : clip->ms;
    // Preserve the strong/light endpoints and the caller's composition scales.
    const bool gesture = effect == Effect::TICK || effect == Effect::CLICK ||
                         effect == Effect::DOUBLE_CLICK;
    const float gain = gesture && strength == EffectStrength::MEDIUM
            ? 0.93f : gainForStrength(strength);
    return post([clip, gain](TfaPlayer& p) {
        if (!p.play(clip->table, clip->ms, gain)) return false;
        return !clip->doublePulse || (p.wait(kDoubleGapMs) && p.play(clip->table, clip->ms, gain));
    }, callback);
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {Effect::CLICK,   Effect::DOUBLE_CLICK, Effect::TICK,
                     Effect::THUD,    Effect::POP,          Effect::HEAVY_CLICK,
                     Effect::TEXTURE_TICK};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (!(amplitude > 0 && amplitude <= 1))
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    player.setAmplitude(amplitude);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool /*enabled*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t* _aidl_return) {
    *_aidl_return = 1000;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t* _aidl_return) {
    *_aidl_return = 10;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(
        std::vector<CompositePrimitive>* _aidl_return) {
    *_aidl_return = {CompositePrimitive::NOOP, CompositePrimitive::CLICK,
                     CompositePrimitive::THUD, CompositePrimitive::LIGHT_TICK};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive primitive,
                                                  int32_t* _aidl_return) {
    if (primitive == CompositePrimitive::NOOP) {
        *_aidl_return = 0;
        return ndk::ScopedAStatus::ok();
    }
    const Clip* clip = clipForPrimitive(primitive);
    if (clip == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    *_aidl_return = clip->ms;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>& composite,
                                     const std::shared_ptr<IVibratorCallback>& callback) {
    if (composite.empty() || composite.size() > 10)
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    for (const auto& e : composite) {
        if (e.delayMs < 0 || e.delayMs > 1000 || !(e.scale >= 0 && e.scale <= 1))
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        if (!clipForPrimitive(e.primitive) && e.primitive != CompositePrimitive::NOOP)
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    return post([composite](TfaPlayer& p) {
        for (const auto& e : composite) {
            if (e.delayMs && !p.wait(e.delayMs)) return false;
            const Clip* clip = clipForPrimitive(e.primitive);
            if (clip && !p.play(clip->table, clip->ms, e.scale)) return false;
        }
        return true;
    }, callback);
}

ndk::ScopedAStatus Vibrator::getSupportedAlwaysOnEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::alwaysOnEnable(int32_t /*id*/, Effect /*effect*/,
                                            EffectStrength /*strength*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::alwaysOnDisable(int32_t /*id*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getResonantFrequency(float* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getQFactor(float* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getFrequencyResolution(float* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getFrequencyMinimum(float* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getBandwidthAmplitudeMap(std::vector<float>* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPwlePrimitiveDurationMax(int32_t* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPwleCompositionSizeMax(int32_t* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getSupportedBraking(std::vector<Braking>* /*out*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::composePwle(const std::vector<PrimitivePwle>& /*composite*/,
                                         const std::shared_ptr<IVibratorCallback>& /*callback*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace aidl::android::hardware::vibrator::ossi
