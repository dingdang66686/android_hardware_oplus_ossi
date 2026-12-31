// SPDX-License-Identifier: Apache-2.0
/* PEYM00: the vendor SpeechDriver owns MD1 control and calibration.
 * ALSA only connects PCM2 to the active local transducers. */
#include <dlfcn.h>
#include <math.h>
#include "voice-gains.h"

struct md_speech {
    void *driver;
    bool (*ready)(void *);
    int (*rate)(void *, unsigned short);
    int (*mode)(void *, audio_devices_t, audio_devices_t);
    int (*on)(void *);
    int (*off)(void *);
    int (*dl)(void *, short);
    int (*ul)(void *, short);
    int (*mute_dl)(void *, bool);
    int (*mute_ul)(void *, bool);
};

static struct {
    pthread_mutex_t lock;
    struct md_speech md;
    struct mixer *mixer;
    struct pcm *pcm2, *mic;
    struct stub_stream_out *out;
    struct stub_stream_in *inputs;
    bool in_call, started;
    audio_devices_t route;
    float volume;
} voice = { .lock = PTHREAD_MUTEX_INITIALIZER, .volume = 0.5f };

static bool phone_busy(void)
{
    return __atomic_load_n(&voice.in_call, __ATOMIC_ACQUIRE);
}

static int speech_connect(void)
{
    struct md_speech *md = &voice.md;
    if (!md->driver) {
        /* Keep the library loaded. Its MD message threads live for the
         * lifetime of the vendor audio service. Both SIM slots use MD1. */
        static void *lib;
        if (!lib) lib = dlopen("/vendor/lib/hw/audio.primary.mt6893.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) { ALOGE("ossi-call vendor load: %s", dlerror()); return -ENODEV; }
        void *(*get)(int);
#define SYM(field, suffix) do { \
    field = dlsym(lib, "_ZN7android18SpeechDriverNormal" suffix); \
    if (!field) return -ENOSYS; \
} while (0)
        SYM(get, "11GetInstanceENS_13modem_index_tE");
        SYM(md->ready, "17CheckModemIsReadyEv");
        SYM(md->rate, "24SetModemSideSamplingRateEt");
        SYM(md->mode, "13SetSpeechModeE15audio_devices_tS1_");
        SYM(md->on, "8SpeechOnEv");
        SYM(md->off, "9SpeechOffEv");
        SYM(md->dl, "15SetDownlinkGainEs");
        SYM(md->ul, "13SetUplinkGainEs");
        SYM(md->mute_dl, "15SetDownlinkMuteEb");
        SYM(md->mute_ul, "13SetUplinkMuteEb");
#undef SYM
        md->driver = get(0);
        if (!md->driver) return -ENODEV;
    }
    for (int n=0; n<30; ++n) {
        if (md->ready(md->driver)) return 0;
        usleep(10000);
    }
    return -EAGAIN;
}

static int phone_ctl(const char *name, bool enable)
{
    struct mixer_ctl *ctl = mixer_get_ctl_by_name(voice.mixer, name);
    return ctl && mixer_ctl_set_value(ctl, 0, enable) == 0 ? 0 : -EIO;
}

static int phone_gain(void)
{
    struct md_speech *md = &voice.md;
    int step = (int)(voice.volume * 6.0f + 0.5f);
    int gain = voice_dl[voice.route == AUDIO_DEVICE_OUT_SPEAKER][step];
    /* Hostless bypasses the media limiter. Keep the first build below
     * the highest two factory volume steps, including on speaker. */
    if (gain > -40) gain = -40;
    ALOGI("ossi-call volume step=%d gain=%d", step, gain);
    return md->dl(md->driver, (short)gain);
}

static void phone_stop(void)
{
    struct md_speech *md = &voice.md;
    if (voice.mixer) phone_ctl("Speech Mic Mute", true);
    if (voice.mic) pcm_close(voice.mic);
    if (voice.pcm2) pcm_close(voice.pcm2);
    if (voice.mixer) mixer_close(voice.mixer);
    voice.mic = voice.pcm2 = NULL;
    voice.mixer = NULL;
    if (voice.started) {
        int rc = md->off(md->driver);
        ALOGI("ossi-call SpeechOff rc=%d", rc);
        voice.started = false;
    }
}

static int phone_mute(bool mute)
{
    struct md_speech *md = &voice.md;
    /* Disconnect in hardware first. Never connect an unconfirmed uplink. */
    int rc = phone_ctl("Speech Mic Mute", true);
    if (!rc) rc = md->mute_ul(md->driver, mute);
    if (!rc && !mute) rc = phone_ctl("Speech Mic Mute", false);
    return rc;
}

static int phone_route(struct stub_audio_device *adev, audio_devices_t device)
{
    struct md_speech *md = &voice.md;
    bool speaker = device == AUDIO_DEVICE_OUT_SPEAKER;
    struct pcm_config cfg = { .rate=48000, .channels=2, .format=PCM_FORMAT_S16_LE,
                              .period_size=1024, .period_count=4 };
    int rc = 0;
    if (!phone_busy()) return 0;
    if (!speaker && device != AUDIO_DEVICE_OUT_EARPIECE) {
        phone_stop();
        return device == AUDIO_DEVICE_NONE ? 0 : -ENODEV;
    }
    if (voice.started && voice.route == device) return 0;
    voice.route = device;
#define DO_CALL(x) do { rc = (x); if (rc) { ALOGE("ossi-call %s rc=%d", #x, rc); goto fail; } } while (0)
    DO_CALL(speech_connect());
    if (!voice.started) {
        voice.mixer = mixer_open(0);
        if (!voice.mixer) { rc = -ENODEV; goto fail; }
        DO_CALL(md->rate(md->driver, 48000));
    } else {
        DO_CALL(phone_ctl("Speech Mic Mute", true));
        DO_CALL(md->mute_dl(md->driver, true));
    }
    DO_CALL(md->mode(md->driver, AUDIO_DEVICE_IN_BUILTIN_MIC, device));
    if (!voice.started) {
        DO_CALL(md->on(md->driver));
        voice.started = true;
        DO_CALL(md->mute_dl(md->driver, true));
    }
    DO_CALL(phone_gain());
    DO_CALL(md->ul(md->driver, voice_ul[speaker]));
    DO_CALL(phone_ctl("Speech Handsfree", speaker));
    if (!voice.pcm2) {
        voice.pcm2 = pcm_open(0, 2, PCM_OUT, &cfg);
        if (!voice.pcm2 || !pcm_is_ready(voice.pcm2)) { rc = -ENODEV; goto fail; }
        DO_CALL(pcm_prepare(voice.pcm2));
        cfg.period_size = 480;
        voice.mic = pcm_open(1, 0, PCM_IN, &cfg);
        if (!voice.mic || !pcm_is_ready(voice.mic)) { rc = -ENODEV; goto fail; }
        DO_CALL(ossi_mic_route(false));
        DO_CALL(pcm_start(voice.mic));
    }
    DO_CALL(phone_mute(__atomic_load_n(&adev->mic_mute, __ATOMIC_ACQUIRE)));
    DO_CALL(md->mute_dl(md->driver, voice.volume == 0));
    ALOGI("ossi-call MD1 route=%u ready", device);
    return 0;
fail:
    ALOGE("ossi-call route=%u failed rc=%d", device, rc);
    phone_stop();
    return rc < 0 ? rc : -EIO;
#undef DO_CALL
}
