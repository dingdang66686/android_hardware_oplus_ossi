// SPDX-License-Identifier: Apache-2.0
/* Run the compiled-in board HAL against memory-only PCM and mixer stubs. */
#include <assert.h>
#include "audio_hw.c"

static int opened[2], fail_open, fail_write, fail_read;
static int16_t seen[1024];
struct pcm { unsigned card; };
static struct pcm cards[2] = {{0}, {1}};

int __android_log_print(int p, const char *tag, const char *fmt, ...) { return 0; }
struct mixer *mixer_open(unsigned card) { assert(card == 1 || (card == 0 && opened[0] == 0)); return (void *)&cards[card]; }
void mixer_close(struct mixer *m) {}
struct mixer_ctl *mixer_get_ctl_by_name(struct mixer *m, const char *name) { return (void *)m; }
int mixer_ctl_set_enum_by_string(struct mixer_ctl *c, const char *s) { return 0; }
int mixer_ctl_set_value(struct mixer_ctl *c, unsigned id, int value) { return 0; }

struct pcm *pcm_open(unsigned card, unsigned device, unsigned flags, struct pcm_config *cfg)
{
    assert(card < 2 && (device == 0 || (card == 0 && device == 2)) && flags == (card ? PCM_IN : PCM_OUT));
    assert(cfg->rate == 48000 && cfg->channels == 2 && cfg->format == PCM_FORMAT_S16_LE);
    if (fail_open) return NULL;
    assert(!opened[card]++);
    return &cards[card];
}
int pcm_is_ready(struct pcm *p) { return opened[p->card]; }
int pcm_close(struct pcm *p) { assert(opened[p->card]-- == 1); return 0; }
const char *pcm_get_error(struct pcm *p) { return "injected"; }
int pcm_write(struct pcm *p, const void *buf, unsigned size)
{
    assert(p == cards && opened[0] && size <= sizeof(seen));
    if (fail_write && !--fail_write) return -EIO;
    memcpy(seen, buf, size);
    return 0;
}
int pcm_read(struct pcm *p, void *buf, unsigned size)
{
    assert(p == cards+1 && opened[1]);
    if (fail_read) return -EIO;
    memset(buf, 1, size);
    return 0;
}

static void test_output(struct audio_hw_device *d, audio_format_t format)
{
    struct audio_stream_out *s;
    struct audio_config cfg = { .format = format };
    const unsigned width = format == AUDIO_FORMAT_PCM_32_BIT ? 4 : 2;
    const unsigned bytes = 1024 * width;
    assert(d->open_output_stream(d, 0, AUDIO_DEVICE_OUT_BLUETOOTH_A2DP, AUDIO_OUTPUT_FLAG_PRIMARY, &cfg, &s,
                                 "") == -ENODEV);
    assert(!d->open_output_stream(d, 0, AUDIO_DEVICE_OUT_SPEAKER, AUDIO_OUTPUT_FLAG_PRIMARY,
                                  &cfg, &s, ""));
    struct audio_stream *a = &s->common;
    union { int16_t s16[2048]; int32_t s32[2048]; } pulse = {0};
    assert(s->write(s, &pulse, bytes-1) == -EINVAL);
    for (int ch = 0; ch < 2; ++ch) {
        memset(&pulse, 0, sizeof(pulse));
        if (width == 2) pulse.s16[ch] = INT16_MAX;
        else pulse.s32[ch] = INT32_MAX;
        assert(s->write(s, &pulse, bytes) == bytes);
        int peak = 0;
        for (int i = 0; i < 1024; i += 2) {
            int v = abs(seen[i+ch]);
            if (v > peak) peak = v;
            assert(!seen[i+1-ch]);
        }
        assert(peak && peak <= 6144);
        printf("PCM%u channel %d pulse peak %d\n", 8*width, ch, peak);
        assert(a->set_parameters(a, "x=1;routing=128;z=2") == -ENODEV && !opened[0]);
        assert(s->write(s, &pulse, bytes) == -ENODEV && !opened[0]);
        assert(a->set_parameters(a, "routing=2junk") == -EINVAL);
        assert(!a->set_parameters(a, "routing=2"));
    }
    fail_write = 2;
    assert(s->write(s, &pulse, bytes*2) == bytes && !opened[0]);
    assert(s->write(s, &pulse, bytes) == -EIO && !opened[0]);
    ((struct stub_stream_out *)s)->retry_after_ms = 0;
    assert(s->write(s, &pulse, bytes) == bytes && opened[0]);
    assert(!a->set_parameters(a, "routing=0") && !opened[0]);
    assert(!a->set_parameters(a, "routing=2"));
    fail_open = 1;
    assert(s->write(s, &pulse, bytes) == -EIO && !opened[0]);
    fail_open = 0;
    ((struct stub_stream_out *)s)->retry_after_ms = 0;
    assert(s->write(s, &pulse, bytes) == bytes && opened[0]);
    d->close_output_stream(d, s);
    assert(!opened[0]);
}

static void test_input(struct audio_hw_device *d, bool stereo)
{
    struct audio_config cfg = { .channel_mask = stereo ? AUDIO_CHANNEL_IN_STEREO : AUDIO_CHANNEL_IN_MONO };
    struct audio_stream_in *s;
    assert(!d->open_input_stream(d, 0, stereo ? AUDIO_DEVICE_IN_BACK_MIC : AUDIO_DEVICE_IN_BUILTIN_MIC,
                    &cfg, &s, AUDIO_INPUT_FLAG_NONE, "", stereo ? AUDIO_SOURCE_CAMCORDER : AUDIO_SOURCE_MIC));
    struct audio_stream *a = &s->common;
    int16_t data[960];
    const unsigned bytes = stereo ? sizeof(data) : sizeof(data)/2;
    for (int i=0; i<16; i++) {
        assert(s->read(s,data,bytes) == bytes);
        assert(data[0] == (i < 15 ? 0 : 257));
    }
    assert(!d->set_mic_mute(d, true));
    assert(s->read(s,data,bytes) == bytes && !data[0]);
    assert(!d->set_mic_mute(d, false));
    assert(a->set_parameters(a,"routing=-2147483640") == -ENODEV && !opened[1]);
    memset(data,1,bytes);
    assert(s->read(s,data,bytes) == -ENODEV && !data[0] && !opened[1]);
    assert(!a->set_parameters(a, "routing=2147483776"));
    char *v = a->get_parameters(a, "routing");
    assert(!strcmp(v, "routing=-2147483520"));
    free(v);
    fail_read = 1;
    assert(s->read(s,data,bytes) == -EIO && !opened[1]);
    fail_read = 0;
    assert(!a->set_parameters(a, "routing=-2147483644"));
    assert(s->read(s,data,bytes) == bytes && opened[1] && !data[0]);
    d->close_input_stream(d,s);
    assert(!opened[1]);
}

int main(void)
{
    struct audio_hw_device *dev;
    assert(!audio_hw_device_open(&HAL_MODULE_INFO_SYM.common, &dev));
    test_output(dev,AUDIO_FORMAT_PCM_16_BIT);
    test_output(dev,AUDIO_FORMAT_PCM_32_BIT);
    test_input(dev,false);
    test_input(dev,true);
    audio_hw_device_close(dev);
    puts("PASS speaker routing, EQ isolation, PCM failure/reopen, microphone privacy and recovery");
    return 0;
}
