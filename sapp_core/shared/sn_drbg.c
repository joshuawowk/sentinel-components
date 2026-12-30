/* HMAC_DRBG with SHA-256. See sn_drbg.h. */
#include "sn_drbg.h"
#include <assert.h>
#include <string.h>
#include "sn_webauth.h"

static void step(sn_drbg_t *d, uint8_t n, const void *data, size_t len)
{
    uint8_t m[33 + SN_DRBG_ADD_MAX];
    memcpy(m, d->v, 32);
    m[32] = n;
    if (len) {
        memcpy(m + 33, data, len);
    }
    sn_wa_hmac(d->k, 32, m, 33 + len, d->k);
    sn_wa_hmac(d->k, 32, d->v, 32, d->v);
    sn_wa_wipe(m, sizeof(m));
}

static void update(sn_drbg_t *d, const void *data, size_t len)
{
    assert(len <= SN_DRBG_ADD_MAX);
    step(d, 0, data, len);
    if (len) {
        step(d, 1, data, len);
    }
}

void sn_drbg_init(sn_drbg_t *d, const void *seed, size_t len)
{
    memset(d->k, 0, 32);
    memset(d->v, 1, 32);
    update(d, seed, len);
}

void sn_drbg_fill(sn_drbg_t *d, void *out, size_t len, const void *add, size_t add_len)
{
    uint8_t *o = out;
    if (add_len) {
        update(d, add, add_len);
    }
    while (len) {
        size_t n = len < 32 ? len : 32;
        sn_wa_hmac(d->k, 32, d->v, 32, d->v);
        memcpy(o, d->v, n);
        o += n;
        len -= n;
    }
    update(d, add, add_len);                /* what was given out cannot be worked out from what is kept */
}
