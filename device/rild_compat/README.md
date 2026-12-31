# RIL compatibility: localizing `libmtkutils`' exported AOSP symbols

## Symptom

On the A17 (LineageOS 24) base with the stock ColorOS 13.1 (A13) MTK vendor
blobs, the MTK RIL daemon died on startup:

```
init.svc.vendor.ril-daemon-mtk = stopped
com.android.phone ANR loop, telephony service missing
```

Tombstone:

```
#00  pc ...  /vendor/lib64/libmtkutils.so
             android::SharedBuffer::acquire() const          (writes a read-only page)
#01  pc ...  /vendor/lib64/libbinder.so
             _GLOBAL__sub_I_IClientCallback.cpp
```

## Root cause

`libmtkutils.so` is an MTK utility library that statically linked the A13
`libutils` / `libbinder` / `libbase` and, as a side effect, **re-exports** 500+
of their `android::*` symbols. The A13 and A17 layouts of several of those
classes (`SharedBuffer`, `String16`, ...) are not ABI compatible.

`libmtkutils` is pulled into the `mtkfusionrild` process by `librilfusion` and
`libmtkrilutils` (both are `DT_NEEDED`). Once present, the dynamic linker
resolves *other* libraries' undefined `android::*` references to the first
definition in the global search group — the A13 `libmtkutils` copy — including
references from the A17 `libbinder`, whose static initializers run first. The
A17 libbinder then drives the A13 `SharedBuffer` layout, the page protection
mismatches, and it crashes with `SEGV_ACCERR`.

## Fix

Rewrite the `.dynsym` binding of the colliding symbols in `libmtkutils.so` from
`STB_GLOBAL` (`STV_PROTECTED`) to `STB_LOCAL` / `STV_HIDDEN`. bionic's symbol
lookup skips `STB_LOCAL` entries, so the A17 `libbinder`/`libutils` become the
sole providers of those symbols, while `libmtkutils` keeps using its own copies
internally (it has no dynamic relocations against them — the calls are direct).
MTK's own `*_mm` symbol variants are left intact.

Installed to `/odm/lib64/libmtkutils.so` (`libmtkutils_stock` prebuilt, see the
parent `Android.bp`). The `[vendor]` linker section searches `/odm/${LIB}`
*before* `/vendor/${LIB}`, so only the patched library is loaded; the
auto-generated `/vendor` module is left untouched.

## Result (verified on device)

* `mtkfusionrild` starts and stays up (no SIGSEGV).
* `android.hardware.radio@{1.0,1.1,1.6}::IRadio/*` are all registered by it.
* `phone`, `telephony.registry`, `isub`, `isms`, `iphonesubinfo`,
  `carrier_config`, `telephony_ims` services are up.

(The stock MTK `com.mediatek.ims` app still fails with a framework-side
`NoClassDefFoundError: com.android.internal.telephony.metrics.TelephonyMetrics`;
that is an APK-vs-A17-framework Java API mismatch, unrelated to the native RIL.)

## Regenerating the patched blob

The conflict set is the intersection of the `android::*` symbols exported by
`libmtkutils.so` and by the A17 `libbinder` (vendor) + `libutils`:

```sh
O=out/target/product/ossi
nm -D --defined-only <libmtkutils.so> | awk '{print $3}' \
  | grep -E '_ZN7android|_ZNK7android|_ZTVN7android|_ZTTN7android' | sort -u > mtk.txt
{ nm -D --defined-only $O/vendor/lib64/libbinder.so
  nm -D --defined-only $O/system/lib64/libutils.so
  nm -D --defined-only $O/vendor/lib64/libutils.so ; } \
  | awk '{print $3}' | grep -E '_ZN7android|_ZNK7android|_ZTVN7android' | sort -u > a17.txt
LC_ALL=C comm -12 mtk.txt a17.txt > conflict_syms.txt   # → committed here

python3 patch_libmtkutils.py <stock-libmtkutils.so> conflict_syms.txt \
    ../../compat_libs/vendor/lib64/libmtkutils.so
```

`patch_libmtkutils.py` is a self-contained ELF64 patcher that operates directly
on the `.dynsym` section (the `llvm-objcopy` symbol options only touch
`.symtab`, and skip `STV_PROTECTED` symbols, so they cannot be used here).
