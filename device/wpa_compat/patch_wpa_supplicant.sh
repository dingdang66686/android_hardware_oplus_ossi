#!/usr/bin/env bash
#
# Patch the stock MTK wpa_supplicant blob so that the dynamic linker also loads
# `libwpa_sk_dup_compat.so` (built from wpa_compat/sk_dup_compat.c).
#
# The stock ColorOS wpa_supplicant was built against an older BoringSSL that
# exported the literal symbol `sk_dup`; AOSP Android 14 BoringSSL renamed it to
# `OPENSSL_sk_dup`, so the vendor binary otherwise aborts with:
#
#     CANNOT LINK EXECUTABLE "/vendor/bin/hw/wpa_supplicant":
#         cannot locate symbol "sk_dup" referenced by ".../wpa_supplicant"...
#
# This script adds a DT_NEEDED entry to the blob. It is idempotent: re-running
# it on an already patched binary is a no-op. Run it after (re)extracting the
# stock blobs and before building the ROM.
#
# Usage:  ./patch_wpa_supplicant.sh [path-to-blob]
#
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BLOB="${1:-$HERE/../../../../vendor/oplus/ossi/proprietary/vendor/bin/hw/wpa_supplicant}"
LIB="libwpa_sk_dup_compat.so"

if [ ! -f "$BLOB" ]; then
    echo "error: blob not found: $BLOB" >&2
    exit 1
fi

if ! command -v patchelf >/dev/null 2>&1; then
    echo "error: patchelf not found in PATH" >&2
    exit 1
fi

if readelf -d "$BLOB" | grep -q "$LIB"; then
    echo "already patched: $BLOB"
    exit 0
fi

patchelf --add-needed "$LIB" "$BLOB"
echo "patched: $BLOB (added DT_NEEDED $LIB)"
