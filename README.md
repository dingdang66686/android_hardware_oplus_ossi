# OPPO K9 Pro · PEYM00 board support

Start with the [LineageOS 24.0 workspace manifest](https://github.com/dingdang66686/android_manifest_ossi).
Its installer puts `device/` under `los/lineage-24/device/oplus/ossi` and
`scripts/ossi-ack/` under the workspace root. The five HALs and Mali shim use the Android build graph.
Prepare local configuration before starting Soong.

## Contents

| Component | Source and purpose |
| --- | --- |
| Graphics | [MT6893 hardware composer](device/board/graphics) for AFBC, overlay planes, HDR metadata and fingerprint masking |
| Audio | [Primary and call audio](scripts/ossi-ack/audio) built from the Android stub, board patches and extracted tuning parameters |
| Sensors | [SCP sub-HAL](device/board/sensors) for gesture delivery and missing HF channels |
| Thermal | [Temperature and throttling reporting](device/board/thermal) |
| Haptics | [Vibrator bridge](device/vibrator) and [TFA route generator](scripts/ossi-ack/prepare-board.py) |
| Kernel tools | [ACK toolchain manifest](scripts/ossi-ack/manifest_17288742.xml), source retrieval, Kbuild wrapper and kernel recompression |
| Compatibility | [Userspace helpers](device), including [RIL symbol handling](device/rild_compat/README.md) |

## Board source preparation

Follow the [workspace guide](https://github.com/dingdang66686/android_manifest_ossi/blob/lineage-24.0/BUILD.md).
The device installer calls [prepare-board.py](scripts/ossi-ack/prepare-board.py)
before lunch. It patches the pinned platform audio stub, prepares EQ and
voice gains, checks the speech ABI, extracts the fingerprint icon, imports
the kernel sensor interface header and prepares the TFA route. It checks the
six results before installing any file into `device/oplus/ossi/board/derived/`.
Keep this private directory outside the published repositories.

For a separate check in an assembled workspace, use the same extracted
ColorOS partitions and tool versions as the device installer.

```bash
LOS="$WORK/los/lineage-24"
python3 "$WORK/scripts/ossi-ack/prepare-board.py" "$LOS" --stock "$STOCK" --dry-run
# After installation
python3 "$WORK/scripts/ossi-ack/prepare-board.py" "$LOS" --verify
```

[Board modules](device/board/Android.bp) and the [vibrator service](device/vibrator/Android.bp)
declare their own header, library, bitness and installation dependencies.
Soong generates the Binder and HIDL headers during the normal build.
Audio is 32-bit to match the stock speech library. The other services
and libraries are 64-bit. Only Mali selects `libgpud_shim`.
The vendor tree supplies the original `libtfavib` and waveforms.

The [radio symbol tool](device/rild_compat) also runs during input recovery.
It operates on a private copy of a matching ColorOS library.

## Source and licensing notes

Retain the copyright notices and SPDX identifiers associated with each
source. See [Apache 2.0](LICENSE), [GPLv2](LICENSES/GPL-2.0-only.txt) and
the [Linux syscall exception](LICENSES/Linux-syscall-note.txt).
The exception applies to the marked FT3518 interface header. The SCP
channel implementation in [hf-channels.h](device/board/sensors/scp-hal/hf-channels.h)
has its own GPL-2.0-only header. The audio patches apply to the matching
Android `hardware/libhardware/modules/audio/audio_hw.c` during source preparation.

Keep board binaries, firmware, waveforms, calibration, generated routes,
icons, signing material and local captures outside this repository. The
vendor files required at runtime remain separate from the source tree.
