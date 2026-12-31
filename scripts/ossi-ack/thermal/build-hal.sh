#!/usr/bin/env bash
# Build against the HIDL transport already on the device.
set -euo pipefail
cd "$(dirname "$0")/../../.."
src=$PWD/scripts/ossi-ack/thermal
j=$PWD/tmp/ossi-ack/${OSSI_BOARD_THERMAL:-board96}
mkdir -p "$j"
ndk=$PWD/prebuilts_extra/ndk-r26/android-ndk-r26/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android33-clang
cd los/lineage-24
cc=prebuilts/clang/host/linux-x86/clang-r596125/bin/clang++
gen=out/soong/.intermediates
libs=out/target/product/ossi/vendor/lib64
inc=(external/libcxx/include external/libcxxabi/include external/libnl/include
     system/libhidl/{base,transport}/include system/core/libutils/{include,binder/include}
     system/core/libcutils/include system/libbase/include system/logging/liblog/include
     system/libfmq/{include,base} system/libhwbinder/include frameworks/native/libs/binder/include
     system/libprocinfo/include hardware/libhardware/include system/hardware/interfaces
     external/fmtlib/include system/libsystem/include
     bionic/libc/include bionic/libc/kernel/uapi/asm-arm64 bionic/libc/kernel/android/uapi
     bionic/libc/kernel/android/scsi bionic/libc/kernel/uapi
     "$gen"/hardware/interfaces/thermal/{1.0,2.0}/*_headers/gen
     "$gen"/system/libhidl/transport/{base,manager}/*/*_headers/gen)
name=${1:-ossi-thermal}
"$cc" --target=aarch64-linux-android35 -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__ -DANDROID \
     -D_LIBCPP_DISABLE_AVAILABILITY -std=c++20 -fPIE -O2 -fno-exceptions -fno-rtti \
     -nostdinc++ -nostdlibinc "${inc[@]/#/-isystem}" -Wall -Werror -Wno-deprecated-declarations \
     -c "$src/$name.cpp" -o "$j/$name.o"
"$ndk" -pie -Wl,--as-needed,-z,defs -o "$j/$name" "$j/$name.o" \
    "$libs"/{android.hardware.thermal@2.0,android.hardware.thermal@1.0,libhidlbase,libutils,libc++,libnl}.so -llog -lm
readelf -d "$j/$name" |grep NEEDED
