#!/usr/bin/env bash
# Standalone build against the V2 NDK platform library shipped on PEYM00.
set -eo pipefail
cd "$(dirname "$0")/../../../.."
j="${1:-$PWD/tmp/ossi-ack/stock-vib}"
ndk="$PWD/prebuilts_extra/ndk-r26/android-ndk-r26/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android33-clang"
mkdir -p "$j"
cd los/lineage-24
p=prebuilts/clang/host/linux-x86/clang-r596125/bin/clang++
out=out/target/product/ossi
incs=(external/libcxx/include external/libcxxabi/include
      frameworks/native/libs/binder/ndk/include_{cpp,ndk,platform}
      out/soong/.intermediates/hardware/interfaces/vibrator/aidl/android.hardware.vibrator-V2-ndk_platform-source/gen/include
      system/logging/liblog/include
      bionic/libc/include bionic/libc/kernel/uapi/asm-arm64 bionic/libc/kernel/android/uapi bionic/libc/kernel/uapi)
for name in main TfaPlayer Vibrator; do
  "$p" --target=aarch64-linux-android35 -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__ -DANDROID \
    -D_LIBCPP_DISABLE_AVAILABILITY -std=c++20 -fPIE -O2 -fno-exceptions -fno-rtti \
    -nostdinc++ -nostdlibinc "${incs[@]/#/-isystem}" -Wall -Werror -Wno-deprecated-declarations \
    -c device/oplus/ossi/vibrator/"$name.cpp" -o "$j/$name.o"
done
"$ndk" -pie -Wl,-z,defs -o "$j/vibrator" "$j"/{main,TfaPlayer,Vibrator}.o "$out/vendor/lib64/android.hardware.vibrator-V2-ndk_platform.so" \
  "$out"/odm/lib64/libtfavib.so "$out"/vendor/lib64/libc++.so "$out"/system/lib64/libbinder_ndk.so -Wl,--allow-shlib-undefined -llog -lm
readelf -d "$j/vibrator" |grep NEEDED
