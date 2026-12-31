#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Recreate the r49p1 compatibility library from an existing Android build.
set -euo pipefail
if [[ $# != 3 ]]; then
    echo "Usage: $0 /path/to/lineage-24 /path/to/inputs.tsv /new/private/libgpud_shim.so" >&2
    exit 2
fi
src="$(dirname "$0")/agate-shim.c"
los=$1
hash=$(awk -F '\t' '$1 == "device/oplus/ossi/ack/gpu/mali/egl/libgpud_shim.so" {print $4}' "$2")
[[ "$hash" =~ ^[a-f0-9]{64}$ ]] || { echo "Missing unique shim digest" >&2; exit 1; }
clang=$los/prebuilts/clang/host/linux-x86/clang-r596125
bionic=$los/out/soong/.intermediates/bionic
arch=android_arm64_armv8-a
includes=()
for path in bionic/libc/{include,kernel/uapi/asm-arm64,kernel/uapi,kernel/android/uapi,arch-arm64/include} \
    system/logging/liblog/include frameworks/native/libs/{nativebase,nativewindow,arect}/include; do
    includes+=(-isystem "$los/$path")
done
umask 077
tmp=$(mktemp -d)
trap 'rm -f "$tmp/libgpud_shim.so"; rmdir "$tmp"' EXIT
"$clang/bin/clang" --target=aarch64-linux-android35 -fuse-ld=lld -nostdlib -nostdlibinc \
    -fPIC -fno-emulated-tls "${includes[@]}" "$bionic/libc/crtbegin_so/$arch/crtbegin_so.o" \
    -O2 -Wall -Werror -shared -Wl,-soname,libgpud_shim.so "$src" \
    -L"$los/out/target/product/ossi/system/lib64" -llog -lnativewindow \
    "$bionic/libdl/libdl/${arch}_shared/libdl.so" -Wl,--as-needed -lc++ \
    "$bionic/libc/libc/${arch}_shared/libc.so" "$bionic/libm/libm/${arch}_shared/libm.so" \
    "$clang"/lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a \
    "$bionic/libc/crtend_so/$arch/crtend_so.o" -o "$tmp/libgpud_shim.so"
(cd "$tmp" && echo "$hash  libgpud_shim.so" | sha256sum --check --strict)
# Use exclusive creation, including when the destination is a symbolic link.
python3 - "$tmp/libgpud_shim.so" "$3" <<'PY'
import sys
from pathlib import Path
with Path(sys.argv[2]).open("xb") as dst:
    dst.write(Path(sys.argv[1]).read_bytes())
PY
