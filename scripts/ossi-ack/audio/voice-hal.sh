#!/bin/bash
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
# Optional host-only route tests after board input preparation.
set -euo pipefail
cd "$(dirname "$0")/../../.."
a=$PWD/scripts/ossi-ack/audio
cd los/lineage-24
board=device/oplus/ossi/board
incs=(hardware/libhardware/include system/core/libcutils/include system/media/{audio,audio_effects,audio_utils}/include system/logging/liblog/include system/core/libsystem/include external/tinyalsa/include system/libsystem/include system/core/libutils/include)
temp=$(mktemp -d)
trap 'rm -f "$temp/test-voice"; rmdir "$temp"' EXIT
cc -O2 -Wall -Werror -Wno-attributes "${incs[@]/#/-isystem}" -I "$board" -I "$board/derived" \
    -include "$a/voice-test-compat.h" -D__ANDROID_API__=33 "$a/test-voice.c" -o "$temp/test-voice" -lm -ldl
"$temp/test-voice"
