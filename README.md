# OPPO K9 Pro · PEYM00 board support

Start with the [LineageOS 24.0 workspace manifest](https://github.com/dingdang66686/android_manifest_ossi).
Its installer puts `device/` under `los/lineage-24/device/oplus/ossi` and
`scripts/ossi-ack/` under the workspace root. Run the commands below in the
assembled workspace. They depend on other repositories and on Android build
outputs.

## Contents

| Component | Source and purpose |
| --- | --- |
| Graphics | [MT6893 hardware composer](scripts/ossi-ack/graphics) for AFBC, overlay planes, HDR metadata and fingerprint masking |
| Audio | [Primary and call audio](scripts/ossi-ack/audio) built from the Android stub, board patches and extracted tuning parameters |
| Sensors | [SCP sub-HAL](scripts/ossi-ack/sensors) for gesture delivery and missing HF channels |
| Thermal | [Temperature and throttling reporting](scripts/ossi-ack/thermal) |
| Haptics | [Vibrator bridge](device/vibrator) and [TFA route generator](scripts/ossi-ack/audio/stock-vib) |
| Kernel tools | [ACK toolchain manifest](scripts/ossi-ack/manifest_17288742.xml), source retrieval, Kbuild wrapper and kernel recompression |
| Compatibility | [Userspace helpers](device), including [RIL symbol handling](device/rild_compat/README.md) |

## Rebuild and compare the board HALs

The Android package uses hash-pinned inputs. Rebuilding the board HALs
requires generated Binder headers and shared libraries from the Android build.
First follow the manifest instructions to restore the 4.19-derived sensor
headers and private inputs, including the [device input list](https://github.com/dingdang66686/android_device_oplus_ossi/blob/lineage-24.0/docs/inputs.md).
The Android product output must be at `los/lineage-24/out/target/product/ossi`.

Use NDK r26 (26.0.10792818) at
`prebuilts_extra/ndk-r26/android-ndk-r26`, Android Clang r596125, a host C
compiler, binutils, patch, ImageMagick with convert, xxd, unzip and Python 3.11+.
Set `OSSI_STOCK` to the absolute path of an unpacked PEYM00 ColorOS image.
The HWC needs `system_ext/priv-app/SystemUI/SystemUI.apk` to extract the
pressed fingerprint icon. Its hash is checked before compilation.

```bash
cd "$WORK"
export OSSI_STOCK="$STOCK"
bash scripts/ossi-ack/rebuild-hals.sh --check
bash scripts/ossi-ack/rebuild-hals.sh
```

The first command checks the tool paths, generated directories and six
reference hashes in the installed device tree. The second rebuilds and
compares the outputs byte-for-byte in `tmp/ossi-ack`. It also runs the
memory-only speaker, microphone and telephony route tests. A mismatch stops
the comparison. Review the source, input and toolchain revisions together
before updating any pin. The script leaves the private vendor checkout alone.

The A317r4 source check reproduced five HAL binaries and the derived TFA
routing configuration using the existing Android intermediates. The test
device installed the signed OTA with Lineage Recovery and retained user
data. CPU scaling was active on all three clusters after installation and
again after a normal reboot. TWRP was installed separately.
These checks do not cover fresh builds without previous Android
outputs.

## Recover inputs for the default Mali graphics profile

With the matching Android intermediates available, the following command can
rebuild all six files before installing their reference copies. Each rebuild
must match the hash recorded in the device tree. It uses the same board
sources and prerequisites as the comparison above.

```bash
cd "$WORK"
export OSSI_STOCK="$STOCK"
bash scripts/ossi-ack/rebuild-hals.sh --from-source
```

The optional [GPU shim](scripts/ossi-ack/graphics/agate-shim.c) matches
[the agate source at 94278c41](https://github.com/exerprjkt/android_device_xiaomi_agate/blob/94278c413520be33c777d3174b56258c6b36d5a5/shims/gpud_shim.c).
The source credits The LineageOS Project and declares Apache-2.0. The shim
adapts the r49p1 graphics library to the available MediaTek buffer API.
It does not include the GPU driver. To check the standalone build, choose
a new path outside these repositories.

```bash
LOS="$WORK/los/lineage-24"
bash scripts/ossi-ack/graphics/build-gpud-shim.sh "$LOS" \
    "$LOS/device/oplus/ossi/inputs.tsv" "$WORK/libgpud_shim.so"
```

The [device input recovery helper](https://github.com/dingdang66686/android_device_oplus_ossi/blob/lineage-24.0/docs/recovery.md)
can invoke this shim build directly and collect the six HAL outputs.
It also uses [the radio symbol list and script](device/rild_compat) to
regenerate a matching ODM library from an authorized ColorOS dump.
These tools work offline. They do not modify any Android build rules.

## Source and licensing notes

Retain the copyright notices and SPDX identifiers associated with each
source. See [Apache 2.0](LICENSE), [GPLv2](LICENSES/GPL-2.0-only.txt) and
the [Linux syscall exception](LICENSES/Linux-syscall-note.txt).
The exception applies to the marked FT3518 interface header. The SCP
channel implementation in [hf-channels.h](scripts/ossi-ack/sensors/scp-hal/hf-channels.h)
has its own GPL-2.0-only header. The audio patches apply to the matching
Android `hardware/libhardware/modules/audio/audio_hw.c` at build time.

Keep board binaries, firmware, waveforms, calibration, generated routes,
icons, signing material and local captures outside this repository. The
vendor files required at runtime remain separate from the source tree.
