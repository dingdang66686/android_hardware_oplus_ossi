// SPDX-License-Identifier: Apache-2.0
#define main media_tests
#include "test-routes.c"
#undef main

static int md_live, muted, fail_start, fail_gain, last_gain;
static bool ready(void *p) { return true; }
static int rate(void *p, unsigned short hz) { assert(hz==48000); return 0; }
static int mode(void *p, audio_devices_t in, audio_devices_t out) {
    assert(in==AUDIO_DEVICE_IN_BUILTIN_MIC && (out==AUDIO_DEVICE_OUT_SPEAKER || out==AUDIO_DEVICE_OUT_EARPIECE));
    return 0;
}
static int on(void *p) {assert(!md_live); md_live=1; return 0;}
static int off(void *p) {assert(md_live && !opened[0] && !opened[1]); md_live=0; return 0;}
static int down(void *p, short gain) {assert(md_live && gain<=-40); last_gain=gain; return fail_gain?-EIO:0;}
static int up(void *p, short gain) {assert(md_live); return 0;}
static int mute_dl(void *p, bool b) {assert(md_live); return 0;}
static int mute_ul(void *p, bool b) {assert(md_live); muted=b; return 0;}
int pcm_prepare(struct pcm *p) { assert(p==cards && md_live && last_gain); return 0; }
int pcm_start(struct pcm *p) {assert(p==cards+1 && md_live && opened[0]);return fail_start?-EIO:0;}
int main(void)
{
    media_tests();
    struct audio_hw_device *d;
    assert(!audio_hw_device_open(&HAL_MODULE_INFO_SYM.common,&d));
    voice.md=(struct md_speech){d,ready,rate,mode,on,off,down,up,mute_dl,mute_ul};
    struct audio_stream_out *out;
    struct audio_config cfg={0};
    assert(!d->open_output_stream(d,0,AUDIO_DEVICE_OUT_SPEAKER,AUDIO_OUTPUT_FLAG_PRIMARY,&cfg,&out,""));
    int16_t data[1024]={0};
    assert(out->write(out,data,sizeof(data))==sizeof(data));
    assert(!d->set_mode(d,AUDIO_MODE_IN_CALL));
    assert(md_live && opened[0] && opened[1] && !muted && voice.route==AUDIO_DEVICE_OUT_EARPIECE);
    assert(out->write(out,data,sizeof(data))==-ENODEV);
    assert(!d->set_mic_mute(d,true) && muted);
    assert(!out->common.set_parameters(&out->common,"routing=2"));
    assert(voice.route==AUDIO_DEVICE_OUT_SPEAKER && muted);
    assert(!out->common.set_parameters(&out->common,"routing=1"));
    assert(!d->set_voice_volume(d,0.25f));
    int low=last_gain;
    assert(!d->set_voice_volume(d,1.f) && last_gain>low);
    assert(!d->set_mode(d,AUDIO_MODE_NORMAL) && !md_live && !phone_busy());
    for (int i=0;i<3;i++) {
        fail_start=i==0; fail_gain=i==1; fail_open=i==2;
        assert(d->set_mode(d,AUDIO_MODE_IN_CALL)<0);
        assert(!opened[0] && !opened[1] && !md_live);
        assert(!d->set_mode(d,AUDIO_MODE_NORMAL));
    }
    fail_open=0;
    assert(!out->common.set_parameters(&out->common,"routing=2"));
    assert(out->write(out,data,sizeof(data))==sizeof(data));
    d->close_output_stream(d,out);
    audio_hw_device_close(d);
    puts("PASS PCM2 lifecycle, route, mute, gain, MD/PCM failure cleanup and media restore");
}
