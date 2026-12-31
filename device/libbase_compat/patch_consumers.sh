#!/usr/bin/env bash
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# A17 changed android::base::Trim()/Basename()/WriteStringToFd() from
# std::string to std::string_view, so the A17 libbase no longer exports the
# pre-A13 (std::string) mangled symbols that a handful of stock ColorOS 13.1
# MTK blobs still reference. Unless something supplies those symbols, the
# affected blobs fail to load (sensors/neuralnetworks HALs, libnvram, libsysenv,
# the OPLUS performance/charger services and the NXP NFC firmware wrapper).
#
# We ship the old symbols in a separate libbase_compat.so (installed by
# k9_a17_compat.mk) and add a DT_NEEDED on it to exactly those blobs, so no
# other process is affected and the AOSP libbase stays untouched. This mirrors
# the wpa_compat/sk_dup_compat mechanism.
#
# Run from anywhere; re-run it after a fresh extract-files.sh (which would
# otherwise restore the vendor blobs to their unpatched state).

set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../../../.." && pwd)"
prop="$repo/vendor/oplus/ossi/proprietary"

if [ ! -d "$prop" ]; then
    echo "error: proprietary tree not found: $prop" >&2
    exit 1
fi

# The three symbols A17 removed (Itanium-mangled, std::string overloads).
symbols=(
    "_ZN7android4base15WriteStringToFdERKNSt3__112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEENS0_11borrowed_fdE"
    "_ZN7android4base4TrimERKNSt3__112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEE"
    "_ZN7android4base8BasenameERKNSt3__112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEE"
)

grep_args=()
for s in "${symbols[@]}"; do
    grep_args+=(-e "$s")
done

patched=0
while IFS= read -r -d '' f; do
    file -b "$f" | grep -q 'ELF' || continue

    # Does this ELF leave any of the removed symbols undefined?
    # (capture first: `grep -q` closing the pipe early would SIGPIPE nm and,
    #  with pipefail, look like a failure)
    undef="$(nm -D -u "$f" 2>/dev/null || true)"
    if ! grep -qF "${grep_args[@]}" <<<"$undef"; then
        continue
    fi

    if readelf -d "$f" 2>/dev/null | grep -q 'Shared library: \[libbase_compat.so\]'; then
        echo "already patched: ${f#"$prop"/}"
        continue
    fi

    # patchelf --add-needed prepends. We want the A17 libbase.so to remain
    # *before* libbase_compat.so in DT_NEEDED so that A17 keeps winning for the
    # symbols both libraries export (matching the on-device behaviour); only the
    # three removed symbols fall through to libbase_compat.so. All known
    # consumers link libbase.so directly, so re-add it in front.
    needs_libbase=0
    if readelf -d "$f" 2>/dev/null | grep -q 'Shared library: \[libbase.so\]'; then
        needs_libbase=1
        patchelf --remove-needed libbase.so "$f"
    fi
    patchelf --add-needed libbase_compat.so "$f"
    if [ "$needs_libbase" = 1 ]; then
        patchelf --add-needed libbase.so "$f"
    fi

    echo "patched:         ${f#"$prop"/}"
    patched=$((patched + 1))
done < <(find "$prop" -type f -print0)

echo "done: $patched file(s) patched"
