#!/bin/bash
# Build the board HAL against the same primary, EQ and route sources as A179.
set -euo pipefail
cd "$(dirname "$0")/../../.."
a=$PWD/scripts/ossi-ack/audio
j=$PWD/tmp/ossi-ack/a308
l=$PWD/los/lineage-24
o=$l/out/target/product/ossi
ndk=$PWD/prebuilts_extra/ndk-r26/android-ndk-r26/toolchains/llvm/prebuilt/linux-x86_64/bin
mkdir -p "$j"
cp "$l/hardware/libhardware/modules/audio/audio_hw.c" "$j/audio_hw.c"
for change in primary stock-eq mic camcorder board-routes voice-hal; do
    patch --batch --fuzz=0 "$j/audio_hw.c" < "$a/$change.patch"
done
cp "$a"/{voice-hal.h,mic-route.h} "$j/"
python3 -B "$a/stock-eq.py" "$o/odm/etc/audio/smartpa_param/"tfa98xx_{music,ringtone}.bin >"$j/ossi-eq.h"
python3 -B "$a/voice-gains.py" "$o/odm/etc/audio/audio_param" >"$j/voice-gains.h"
vendor=$o/vendor/lib/hw/audio.primary.mt6893.so
echo "f080b9f3f607590b00aeca4a4a043eba4d594291bde287b20629ef35591db7fa  $vendor"|sha256sum --check
nm -D "$vendor" >"$j/symbols"
while read -r suffix; do grep -Fq "_ZN7android18SpeechDriverNormal$suffix" "$j/symbols"; done < <(sed -n 's/^ *SYM(.*"\(.*\)");/\1/p' "$a/voice-hal.h")
cd "$l"
incs=(hardware/libhardware/include system/core/libcutils/include system/media/{audio,audio_effects,audio_utils}/include system/logging/liblog/include system/core/libsystem/include external/tinyalsa/include system/libsystem/include system/core/libutils/include)
"$ndk/armv7a-linux-androideabi33-clang" -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__ -DANDROID -DNDEBUG -Wall -Werror -O2 -fPIC -shared \
    -Wl,-z,defs,-soname,audio.primary.default.so "${incs[@]/#/-I}" "$j/audio_hw.c" "$o/vendor/lib/libtinyalsa.so" -llog -lm -ldl -o "$j/ossi-audio.so"
cc -O2 -Wall -Werror -Wno-attributes "${incs[@]/#/-isystem}" -I "$j" \
    -include "$a/voice-test-compat.h" -D__ANDROID_API__=33 \
    "$a/test-voice.c" -o "$j/test-voice" -lm -ldl
"$j/test-voice"
