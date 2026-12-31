#!/usr/bin/env bash
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# A17 libprocessgroup stopped exporting the plain-C symbol `SetTaskProfiles`
# (only the C++ span / initializer_list overloads remain). The stock ColorOS
# 13.1 MTK hwcomposer.mt6893 blob still references the removed plain-C symbol,
# so dlopen() of the blob fails and the composer service cannot bring the
# display up:
#
#     dlopen failed: cannot locate symbol "SetTaskProfiles" referenced by
#         hwcomposer.mt6893.so
#
# We ship a plain-C `SetTaskProfiles` in libprocessgroup_compat.so (built from
# processgroup_compat/SetTaskProfiles_compat.c) and add a DT_NEEDED on it to
# exactly the blobs that reference the missing symbol, so the AOSP
# libprocessgroup stays untouched and no other process is affected. This
# mirrors the libbase_compat / wpa_compat mechanisms.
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

lib="libprocessgroup_compat.so"
patched=0

# libprocessgroup_compat.so is installed on /vendor only, so only blobs that
# resolve against the vendor (or odm, which also searches /vendor) namespace can
# use it. Patching a /system blob here would add an unresolvable DT_NEEDED and
# break that blob; skip them.
scan_roots=("$prop/vendor" "$prop/odm")

while IFS= read -r -d '' f; do
    file -b "$f" | grep -q 'ELF' || continue

    # Only the plain-C symbol (no `_Z` Itanium prefix) is missing in A17.
    # Capture first: `grep -q` closing the pipe early would SIGPIPE nm and,
    # with pipefail, look like a failure.
    undef="$(nm -D -u "$f" 2>/dev/null || true)"
    if ! grep -qE '^[[:space:]]+U[[:space:]]+SetTaskProfiles$' <<<"$undef"; then
        continue
    fi

    if readelf -d "$f" 2>/dev/null | grep -q "Shared library: \[$lib\]"; then
        echo "already patched: ${f#"$prop"/}"
        continue
    fi

    # patchelf --add-needed prepends, so libprocessgroup_compat comes before
    # libprocessgroup.so and wins for the one symbol it supplies.
    patchelf --add-needed "$lib" "$f"
    echo "patched:         ${f#"$prop"/}"
    patched=$((patched + 1))
done < <(find "${scan_roots[@]}" -type f -print0)

echo "done: $patched file(s) patched"
