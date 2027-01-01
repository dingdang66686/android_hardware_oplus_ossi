// SPDX-License-Identifier: Apache-2.0
/* /odm/etc/audio/audio_device/audio_device.xml: SingleMic and DualMic. */
static int ossi_mic_route(int stereo)
{
    const struct { const char *name, *path; } route[] = {
        { "AIF Out Mux", "Normal Path" }, { "UL_SRC_MUX", "AMIC" },
        { "MISO0_MUX", stereo ? "UL1_CH2" : "UL1_CH1" }, { "MISO1_MUX", "UL1_CH1" },
        { "ADC_L_Mux", "Left Preamplifier" }, { "PGA_L_Mux", "AIN0" },
        { "ADC_R_Mux", stereo ? "Right Preamplifier" : "Idle" },
        { "PGA_R_Mux", stereo ? "AIN2" : "None" },
    };
    struct mixer *m = mixer_open(1);
    if (!m) return -ENODEV;
    int ret = -EIO;
    for (unsigned i = 0; i < sizeof(route)/sizeof(route[0]); i++) {
        struct mixer_ctl *ctl = mixer_get_ctl_by_name(m, route[i].name);
        if (!ctl || mixer_ctl_set_enum_by_string(ctl, route[i].path)) goto out;
    }
    for (int i = 0; i <= stereo; i++) {
        struct mixer_ctl *gain = mixer_get_ctl_by_name(m, i ? "PGA2 Volume" : "PGA1 Volume");
        if (!gain || mixer_ctl_set_value(gain, 0, 2)) goto out; /* 12 dB */
    }
    ret = 0;
out:
    mixer_close(m);
    return ret;
}
