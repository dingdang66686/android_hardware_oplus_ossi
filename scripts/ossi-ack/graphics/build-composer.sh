#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Build the PEYM00 HWC after Android has generated its binder headers and libraries.
set -euo pipefail
cd "$(dirname "$0")/../../.."
g=scripts/ossi-ack/graphics
o=tmp/ossi-ack/composer
mkdir -p "$o"
l=$PWD/los/lineage-24
gen=$l/out/soong/.intermediates
vendor=$l/out/target/product/ossi/vendor/lib64
system=$l/out/target/product/ossi/system/lib64
tool=$l/prebuilts/clang/host/linux-x86/clang-r596125
unzip -p "${OSSI_STOCK:-stock_fs}/system_ext/priv-app/SystemUI/SystemUI.apk" \
    res/drawable-nodpi-v4/kgd_onscreen_fingerprint_icon_pressed_linear_white.png > "$o/stock-dot.png"
echo "b9e5fb958c2153808d5bbd2a89ac352be800df463c24e44571e292d95f073fb2  $o/stock-dot.png" | sha256sum -c -
convert "$o/stock-dot.png" -depth 8 BGRA:- | xxd -i -n ossi_dot |
    sed 's/^unsigned/static const unsigned/; /ossi_dot_len/d' > "$o/ossi-dot.h"
flags=(--target=aarch64-linux-android35 -nostdlib -nostdlibinc -fPIC -fno-emulated-tls -O2 -Wall -Werror)
cxx=(-std=c++20 -nostdinc++ -isystem "$tool/android_libc++/platform/aarch64/include/c++/v1" -isystem "$tool/include/c++/v1")
for p in "$l"/bionic/libc/{include,kernel/uapi/asm-arm64,kernel/uapi,kernel/android/uapi,arch-arm64/include} \
         "$l"/{external/libdrm,external/libdrm/include/drm,external/zlib,system/core/libcutils/include,system/core/libutils/include,system/logging/liblog/include,system/core/libsync/include,hardware/libhardware/include,system/core/libsystem/include,frameworks/native/libs/nativebase/include,frameworks/native/libs/nativewindow/include,frameworks/native/libs/nativewindow/include-private,frameworks/native/libs/arect/include,frameworks/native/libs/nativewindow/include/vndk,frameworks/native/libs/binder/ndk/include_ndk,system/libbase/include}; do
    flags+=(-isystem "$p")
done
gfx=$gen/hardware/interfaces/graphics/common
inc=()
for dir in "$l"/frameworks/native/libs/{ui,math}/include \
           "$l"/frameworks/native/libs/binder/ndk/include_{cpp,platform} \
           "$l"/system/core/libutils/binder/include \
           "$l"/system/libfmq/base \
           "$l"/system/libhidl/{base,transport}/include \
           "$gen"/system/libhidl/transport/base/1.0/android.hidl.base@1.0_genc++_headers/gen \
           "$gfx"/aidl/android.hardware.graphics.common-V7-ndk-source/gen/include \
           "$gfx"/1.?/android.hardware.graphics.common@1.?_genc++_headers/gen; do
    inc+=(-isystem "$dir")
done
"$tool/bin/clang++" "${cxx[@]}" "${flags[@]}" "${inc[@]}" -c "$g/hdr/mapper.cpp" -o "$o/mapper.o"
"$tool/bin/clang" "${flags[@]}" -DOSSI_FOD -I"$o" -c "$g/composer.c" -o "$o/composer.o"
"$tool/bin/clang++" "${cxx[@]}" "${flags[@]}" -shared -fuse-ld=lld -Wl,-z,defs,-soname,hwcomposer.mt6893.so \
    -I"$l/hardware/interfaces/graphics/composer/2.1/utils/hwc2on1adapter/include" \
    -I"$l/system/core/libutils/binder/include" -I"$l/system/core/libcutils/include" \
    "$gen/bionic/libc/crtbegin_so/android_arm64_armv8-a/crtbegin_so.o" \
    "$g/adapter.cpp" "$o/composer.o" "$o/mapper.o" -L"$system" -lui -L"$vendor" \
    -lhwc2on1adapter -ldrm -llog -lsync -Wl,--as-needed -lc++ "$gen"/bionic/{libc/libc/android_arm64_armv8-a_shared/libc,libm/libm/android_arm64_armv8-a_shared/libm,libdl/libdl/android_arm64_armv8-a_shared/libdl}.so \
    "$tool"/lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a \
    "$gen/bionic/libc/crtend_so/android_arm64_armv8-a/crtend_so.o" -o "$o/hwcomposer.mt6893.so"
