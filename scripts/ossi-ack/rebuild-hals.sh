#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Uses generated headers and link libraries from the assembled Android out/.
set -euo pipefail
cd "$(dirname "$0")/../.."
src=scripts/ossi-ack
los=los/lineage-24
board=$los/device/oplus/ossi
ref=$board/ack/ramdisk
out=tmp/ossi-ack
declare -A artifacts=(
    [hwcomposer.mt6893.so]=composer/hwcomposer.mt6893.so
    [ossi-audio.so]=a308/ossi-audio.so
    [ossi-sensors.so]=a296-hal/ossi-scp.so
    [ossi-thermal]=board140/ossi-thermal
    [ossi-vibrator]=stock-vib/vibrator
    [tfavib_platform.config]=stock-vib/tfavib_platform.config
)
mode=${1:-}
if [[ $# -gt 1 || -n $mode && $mode != --check && $mode != --from-source ]]; then
    echo "Usage: $0 [--check|--from-source]" >&2
    exit 2
fi
for tool in awk cc cmp convert nm patch python3 readelf sha256sum unzip xxd; do
    command -v "$tool" >/dev/null || { echo "Missing host tool: $tool" >&2; exit 1; }
done
ndk=prebuilts_extra/ndk-r26/android-ndk-r26/toolchains/llvm/prebuilt/linux-x86_64/bin
for path in "$board/inputs.tsv" "$board/ack/hal.conf" "$los/out/soong/.intermediates" \
            kernel_ossi_mainline/ossi-7.3/modules/hub/core/hf_sensor_io.h \
            "$los/out/target/product/ossi/vendor/lib/hw/audio.primary.mt6893.so" \
            "$los/prebuilts/clang/host/linux-x86/clang-r596125/bin/clang++" \
            "$ndk"/{aarch64-linux-android33,armv7a-linux-androideabi33}-clang \
            "${OSSI_STOCK:-stock_fs}/system_ext/priv-app/SystemUI/SystemUI.apk"; do
    [[ -r "$path" ]] || { echo "Missing assembled workspace input: $path" >&2; exit 1; }
done
declare -A hashes
for name in "${!artifacts[@]}"; do
    key=device/oplus/ossi/ack/ramdisk/$name
    hash=$(awk -F '\t' -v key="$key" '$1 == key {print $4}' "$board/inputs.tsv")
    [[ "$hash" =~ ^[a-f0-9]{64}$ ]] || { echo "Missing unique digest for $key" >&2; exit 1; }
    hashes[$name]=$hash
    if [[ $mode != --from-source ]]; then
        echo "$hash  $ref/$name" | sha256sum --check --strict
    fi
done
if [[ $mode == --check ]]; then
    exit 0
fi
bash "$src/graphics/build-composer.sh"
bash "$src/audio/voice-hal.sh"
bash "$src/sensors/scp-hal/build.sh"
OSSI_BOARD_THERMAL=board140 bash "$src/thermal/build-hal.sh"
OSSI_VIB_OUT="$out/stock-vib" python3 -B "$src/audio/stock-vib/build.py"
for name in "${!artifacts[@]}"; do
    file="$out/${artifacts[$name]}"
    echo "${hashes[$name]}  $file" | sha256sum --check --strict
    if [[ $mode != --from-source ]]; then
        cmp "$file" "$ref/$name"
    fi
    sha256sum "$file"
done
