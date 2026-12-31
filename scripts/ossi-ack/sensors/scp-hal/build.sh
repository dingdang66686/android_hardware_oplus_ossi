#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
N="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$N/../../../.." && pwd)"
J="$root/tmp/ossi-ack/a296-hal"
mkdir -p "$J"
export TMPDIR="$J"
LOS="$root/los/lineage-24"
OUT="$LOS/out/target/product/ossi"
MH="$LOS/hardware/interfaces/sensors/common/default/2.X/multihal"
ndk="$root/prebuilts_extra/ndk-r26/android-ndk-r26/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android33-clang"
HD="$LOS/out/soong/.intermediates/hardware/interfaces/sensors"
cd "$LOS"
p=prebuilts/clang/host/linux-x86/clang-r596125/bin/clang++
incs=(device/google/contexthub/util/common frameworks/av/media/{module/foundation,libstagefright}/include "$MH/include" system/libhidl/{base,transport}/include system/core/libutils/{include,binder/include} system/core/libcutils/include system/libbase/include system/logging/liblog/include system/libfmq/include system/libfmq/base system/libhwbinder/include system/libhidl/libhidlmemory/include system/libhidl/transport/token/1.0/utils/include frameworks/native/libs/binder/include system/libprocinfo/include hardware/libhardware/include system/hardware/interfaces {external/fmtlib,system/libsystem}/include bionic/libc/include bionic/libc/kernel/uapi/{asm-arm64,} bionic/libc/kernel/android/uapi bionic/libc/kernel/android/scsi bionic/libc/kernel/uapi "$HD"/{1.0,2.0}/*_headers/gen out/soong/.intermediates/system/libhidl/transport/{base,manager}/*/*_headers/gen)
cxx=("$p" --target=aarch64-linux-android35 -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__ -DANDROID -D_LIBCPP_DISABLE_AVAILABILITY -std=c++20 -fPIC -O2 -fno-exceptions -fno-rtti -nostdinc++ -nostdlibinc -isystem external/libcxx/include -isystem external/libcxxabi/include "${incs[@]/#/-isystem}" -Wno-deprecated-declarations -ferror-limit=4)
for file in "$OUT"/vendor/lib64/hw/{android.hardware.sensors@2.X-subhal-mediatek,sensors.mt6893}.so "$OUT"/odm/lib64/oplus.sensors.ssc.so; do
    test -f "$file"
done
cmp "$N/hals.conf" "$LOS/device/oplus/ossi/ack/hal.conf"
"${cxx[@]}" -Wall -Wextra -Werror -fvisibility=hidden -c "$N/gestures.cpp" -o "$J/gestures.o"
libs=("$OUT"/vendor/lib64/{android.hardware.sensors@1.0,android.hardware.sensors@2.0,android.hardware.sensors@2.0-ScopedWakelock,libhidlbase,libutils,libc++}.so)
"$ndk" -shared -Wl,-z,defs,-soname,ossi-scp.so -o "$J/ossi-scp.so" "$J/gestures.o" "${libs[@]}" -llog -ldl
install -m 0644 "$N/hals.conf" "$J/hals.conf"
readelf -W --dyn-syms "$J/ossi-scp.so" | grep -E 'GLOBAL +DEFAULT +[0-9]+ sensorsHalGetSubHal$'
