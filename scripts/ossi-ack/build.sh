#!/bin/bash
# Offline Kbuild only. No boot packaging or device access.
set -euo pipefail
cd "$(dirname "$0")/../.."
root=$PWD
t=$root/kernel_ossi_mainline
src=${OSSI_ACK_SOURCE:-$t/common}
p=$root/los/lineage-24/prebuilts
s=$root/scripts/ossi-ack
sysroot=$p/build-tools/sysroots/x86_64-unknown-linux-musl
export ARCH=arm64 LLVM=1
out=${OSSI_ACK_OBJECTS:-$t/out/ossi}
c=$t/prebuilts/clang/host/linux-x86/clang-r614150
r=$t/prebuilts/rust-toolchain/linux-musl-x86/1.98.1.p1
if [[ ${PILOT:-0} == 1 ]]; then
    out=$t/out/pilot
    c=$p/clang/host/linux-x86/clang-r596125
    r=$p/rust-toolchain/linux-musl-x86/1.93.1
fi
export PATH=$c/bin:$r/bin:$t/prebuilts/clang-tools/linux-x86/bin:$t/host/usr/bin:$PATH
export LD_LIBRARY_PATH=$t/host/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export LIBCLANG_PATH=$c/lib
export KCFLAGS=-D__ANDROID_COMMON_KERNEL__
export PROCMACROLDFLAGS="--target=x86_64-unknown-linux-musl --sysroot=$sysroot -fuse-ld=lld -Wl,-rpath,$r/lib64"
export KBUILD_BUILD_USER=ossi KBUILD_BUILD_HOST=mainline
test -x "$c/bin/clang" && test -x "$r/bin/rustc" && test -d "$sysroot" || exit 2
clang --version | head -1
rustc --version
pahole --version
mkdir -p "$out"
kbuild=(make -C "$src" O="$out" -j"${JOBS:-14}")
if (( $# )); then
    "${kbuild[@]}" "$@"
fi
