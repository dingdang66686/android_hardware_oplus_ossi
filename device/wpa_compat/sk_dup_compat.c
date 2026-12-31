/*
 * Legacy BoringSSL/OpenSSL 1.0 compatibility shim for the stock MTK
 * wpa_supplicant blob.
 *
 * The stock ColorOS `wpa_supplicant` was built against an older BoringSSL and
 * references two symbols that AOSP Android 14's BoringSSL (libcrypto) no longer
 * exports:
 *
 *   1. `sk_dup`   -- renamed to `OPENSSL_sk_dup` by newer BoringSSL.
 *   2. `CBS_init` -- became an inline helper in the new header, so no external
 *                    symbol is emitted any more.
 *
 * Both are re-exported here (thin forwarder for `sk_dup`, trivial field store
 * for `CBS_init`). The library is added to the wpa_supplicant binary's
 * DT_NEEDED list with patchelf, so only that single stock daemon loads it and
 * the rest of the platform is untouched. `libcrypto` is pulled in transitively
 * for `OPENSSL_sk_dup`; see compat_libs.mk and STATE.md.
 */

typedef struct stack_st OPENSSL_STACK;

extern OPENSSL_STACK *OPENSSL_sk_dup(const OPENSSL_STACK *sk);

OPENSSL_STACK *sk_dup(const OPENSSL_STACK *sk) {
    return OPENSSL_sk_dup(sk);
}

/*
 * Old BoringSSL exported CBS_init() as a real function:
 *
 *     typedef struct cbs_st { const uint8_t *data; size_t len; } CBS;
 *     void CBS_init(CBS *cbs, const uint8_t *data, size_t len) {
 *         cbs->data = data;
 *         cbs->len = len;
 *     }
 *
 * The struct layout is unchanged in current BoringSSL; only the symbol moved
 * into the header. We redefine the same trivial store here (verified against
 * the stock A13 libcrypto.so, where CBS_init is `stp x1, x2, [x0]; ret`).
 */
typedef struct cbs_st {
    const unsigned char *data;
    unsigned long len;
} CBS;

void CBS_init(CBS *cbs, const unsigned char *data, unsigned long len) {
    cbs->data = data;
    cbs->len = len;
}
