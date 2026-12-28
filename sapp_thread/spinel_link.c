/* HDLC-lite, the Spinel messages sapp_thread sends itself, and the start check (see spinel_link.h). */
#include "spinel_link.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

uint16_t stl_fcs(uint16_t fcs, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        fcs ^= p[i];
        for (int b = 0; b < 8; b++) {
            fcs = (fcs & 1) ? (uint16_t)((fcs >> 1) ^ 0x8408u) : (uint16_t)(fcs >> 1);
        }
    }
    return fcs;
}

/* The bytes OpenThread's encoder escapes: the flag, the escape, XON, XOFF and 0xF8. */
static bool hdlc_special(uint8_t b)
{
    return b == STL_HDLC_FLAG || b == STL_HDLC_ESC || b == 0x11 || b == 0x13 || b == 0xF8;
}

static bool put(uint8_t *out, size_t cap, size_t *n, uint8_t b)
{
    if (hdlc_special(b)) {
        if (*n + 2 > cap) {
            return false;
        }
        out[(*n)++] = STL_HDLC_ESC;
        out[(*n)++] = b ^ 0x20;
    } else {
        if (*n + 1 > cap) {
            return false;
        }
        out[(*n)++] = b;
    }
    return true;
}

size_t stl_hdlc_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    if (!out || (n && !in) || cap < 4) {
        return 0;
    }
    size_t o = 0;
    out[o++] = STL_HDLC_FLAG;
    uint16_t fcs = (uint16_t)(stl_fcs(STL_FCS_INIT, in, n) ^ 0xFFFFu);
    for (size_t i = 0; i < n; i++) {
        if (!put(out, cap, &o, in[i])) {
            return 0;
        }
    }
    if (!put(out, cap, &o, (uint8_t)(fcs & 0xFF)) || !put(out, cap, &o, (uint8_t)(fcs >> 8)) || o + 1 > cap) {
        return 0;
    }
    out[o++] = STL_HDLC_FLAG;
    return o;
}

void stl_hdlc_dec_init(stl_hdlc_dec_t *d, uint8_t *buf, size_t cap)
{
    memset(d, 0, sizeof(*d));
    d->buf = buf;
    d->cap = cap;
    d->fcs = STL_FCS_INIT;
}

int stl_hdlc_dec_feed(stl_hdlc_dec_t *d, const uint8_t *in, size_t n, stl_frame_fn fn, void *arg)
{
    int got = 0;
    for (size_t i = 0; in && i < n; i++) {
        uint8_t b = in[i];
        if (b == STL_HDLC_FLAG) {
            /* A flag ends a frame and starts the next; two in a row are an empty frame, not an error. */
            if (d->inside && (d->len || d->esc || d->over)) {
                if (d->over) {
                    d->too_long++;
                } else if (d->esc || d->len < 3 || d->fcs != STL_FCS_GOOD) {
                    d->bad++;
                } else {
                    d->frames++;
                    got++;
                    if (fn) {
                        fn(arg, d->buf, d->len - 2);
                    }
                }
            }
            d->inside = true;
            d->esc = d->over = false;
            d->len = 0;
            d->fcs = STL_FCS_INIT;
            continue;
        }
        if (!d->inside) {
            continue;
        }
        if (b == STL_HDLC_ESC) {
            d->esc = true;
            continue;
        }
        if (d->esc) {
            b ^= 0x20;
            d->esc = false;
        }
        d->fcs = stl_fcs(d->fcs, &b, 1);
        if (d->len < d->cap) {
            d->buf[d->len++] = b;
        } else {
            d->over = true;
        }
    }
    return got;
}

size_t stl_pack_uint(uint8_t *out, size_t cap, uint32_t v)
{
    size_t n = 0;
    do {
        if (n >= cap) {
            return 0;
        }
        uint8_t b = v & 0x7F;
        v >>= 7;
        out[n++] = v ? (uint8_t)(b | 0x80) : b;
    } while (v);
    return n;
}

bool stl_unpack_uint(const uint8_t *p, size_t len, size_t *at, uint32_t *v)
{
    uint32_t r = 0;
    /* At most five bytes (Spinel's limit is 2^32 - 1). */
    for (int shift = 0; shift <= 28 && *at < len; shift += 7) {
        uint8_t b = p[(*at)++];
        r |= (uint32_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) {
            *v = r;
            return true;
        }
    }
    return false;
}

static size_t msg_start(uint8_t *out, size_t cap, uint8_t tid, uint32_t cmd)
{
    /* tid 0 is for the reset command only (OpenThread sends it so; the answer is unsolicited). */
    if (!out || tid > 15 || (tid == 0 && cmd != STL_CMD_RESET) || cap < 2) {
        return 0;
    }
    out[0] = (uint8_t)(0x80 | tid);
    size_t n = stl_pack_uint(out + 1, cap - 1, cmd);
    return n ? n + 1 : 0;
}

size_t stl_msg_reset(uint8_t *out, size_t cap, uint8_t tid, uint8_t reset_type)
{
    size_t n = msg_start(out, cap, tid, STL_CMD_RESET);
    if (!n || n >= cap) {
        return 0;
    }
    out[n++] = reset_type;
    return n;
}

size_t stl_msg_prop_get(uint8_t *out, size_t cap, uint8_t tid, uint32_t prop)
{
    size_t n = msg_start(out, cap, tid, STL_CMD_PROP_VALUE_GET);
    size_t p = n ? stl_pack_uint(out + n, cap - n, prop) : 0;
    return p ? n + p : 0;
}

bool stl_msg_parse(const uint8_t *f, size_t len, stl_msg_t *m)
{
    size_t at = 1;
    if (!f || !m || len < 3 || (f[0] & 0xC0) != 0x80 || (f[0] & 0x30) != 0) {
        return false;
    }
    m->tid = f[0] & 0x0F;
    if (!stl_unpack_uint(f, len, &at, &m->cmd) || !stl_unpack_uint(f, len, &at, &m->prop)) {
        return false;
    }
    m->val = f + at;
    m->val_len = len - at;
    return true;
}

bool stl_msg_is_reset(const stl_msg_t *m, uint32_t *status)
{
    size_t at = 0;
    uint32_t s;
    if (!m || m->cmd != STL_CMD_PROP_VALUE_IS || m->prop != STL_PROP_LAST_STATUS ||
        !stl_unpack_uint(m->val, m->val_len, &at, &s) || s < STL_STATUS_RESET_FIRST || s > STL_STATUS_RESET_LAST) {
        return false;
    }
    if (status) {
        *status = s;
    }
    return true;
}

bool stl_rcp_take(stl_rcp_info_t *info, const stl_msg_t *m)
{
    size_t at = 0;
    uint32_t a, b;
    if (!info || !m || m->cmd != STL_CMD_PROP_VALUE_IS) {
        return false;
    }
    switch (m->prop) {
    case STL_PROP_LAST_STATUS:
        if (stl_msg_is_reset(m, NULL)) {
            info->reset_seen = true;
            return true;
        }
        return false;
    case STL_PROP_PROTOCOL_VERSION:
        if (!stl_unpack_uint(m->val, m->val_len, &at, &a) || !stl_unpack_uint(m->val, m->val_len, &at, &b)) {
            return false;
        }
        info->proto_major = a;
        info->proto_minor = b;
        info->have_proto = true;
        return true;
    case STL_PROP_NCP_VERSION: {
        /* A UTF-8 string, NUL-terminated on the wire (the NUL may be missing; keep printable bytes). */
        size_t n = 0;
        for (size_t i = 0; i < m->val_len && m->val[i] && n + 1 < sizeof(info->ncp); i++) {
            info->ncp[n++] = isprint(m->val[i]) ? (char)m->val[i] : '?';
        }
        info->ncp[n] = 0;
        info->have_ncp = true;
        return true;
    }
    case STL_PROP_CAPS:
        info->cap_radio = info->cap_api = info->cap_min_host = false;
        while (at < m->val_len) {
            if (!stl_unpack_uint(m->val, m->val_len, &at, &a)) {
                return false;
            }
            info->cap_radio |= a == STL_CAP_CONFIG_RADIO;
            info->cap_api |= a == STL_CAP_RCP_API_VERSION;
            info->cap_min_host |= a == STL_CAP_RCP_MIN_HOST_API_VERSION;
        }
        info->have_caps = true;
        return true;
    case STL_PROP_RCP_API_VERSION:
    case STL_PROP_RCP_MIN_HOST_API_VERSION:
    case STL_PROP_RADIO_CAPS:
        if (!stl_unpack_uint(m->val, m->val_len, &at, &a)) {
            return false;
        }
        if (m->prop == STL_PROP_RCP_API_VERSION) {
            info->api = a;
            info->have_api = true;
        } else if (m->prop == STL_PROP_RCP_MIN_HOST_API_VERSION) {
            info->min_host = a;
            info->have_min_host = true;
        } else {
            info->radio_caps = a;
            info->have_radio_caps = true;
        }
        return true;
    default:
        return false;
    }
}

bool stl_version_commits(const char *ver, char *idf, size_t idf_cap, char *ot, size_t ot_cap)
{
    const char *slash = ver ? strchr(ver, '/') : NULL;
    if (!slash || !idf || !ot || !idf_cap || !ot_cap) {
        return false;
    }
    const char *p = slash + 1, *dash = p;
    while (isxdigit((unsigned char)*dash)) {
        dash++;
    }
    const char *q = dash + 1, *end = q;
    while (*dash == '-' && isxdigit((unsigned char)*end)) {
        end++;
    }
    size_t a = (size_t)(dash - p), b = (size_t)(end - q);
    if (*dash != '-' || a < 7 || b < 7 || a >= idf_cap || b >= ot_cap || (*end && *end != ';' && *end != ' ')) {
        return false;
    }
    memcpy(idf, p, a);
    idf[a] = 0;
    memcpy(ot, q, b);
    ot[b] = 0;
    return true;
}

bool stl_same_commit(const char *a, const char *b)
{
    size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0, n = la < lb ? la : lb;
    if (n < 7) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

static const char *const s_cap_names[] = {"ack-timeout", "energy-scan", "tx-retries", "CSMA-backoff", "sleep-to-tx",
                                          "tx-security", "tx-timing",   "rx-timing",  "rx-on-when-idle",
                                          "tx-frame-power"};

stl_rcp_verdict_t stl_rcp_check(const stl_rcp_info_t *info, const char *host_version, uint32_t required_radio_caps,
                                bool strict, char *msg, size_t cap)
{
    char dummy[1];
    if (!msg || !cap) {
        msg = dummy;
        cap = sizeof(dummy);
    }
    msg[0] = 0;
    if (!info || !info->have_proto) {
        snprintf(msg, cap, "the radio co-processor did not answer: no Spinel on the link (is the thread-rcp image on "
                           "the C5?)");
        return STL_RCP_NO_ANSWER;
    }
    if (info->proto_major != STL_HOST_PROTOCOL_MAJOR || info->proto_minor != STL_HOST_PROTOCOL_MINOR) {
        snprintf(msg, cap, "Spinel protocol %u.%u on the C5, this app speaks %u.%u: install a matching thread-rcp image",
                 (unsigned)info->proto_major, (unsigned)info->proto_minor, STL_HOST_PROTOCOL_MAJOR,
                 STL_HOST_PROTOCOL_MINOR);
        return STL_RCP_PROTOCOL;
    }
    if (!info->have_caps || !info->cap_radio) {
        snprintf(msg, cap, "the C5 speaks Spinel but is not a radio co-processor (%s)",
                 info->have_ncp ? info->ncp : "no version");
        return STL_RCP_NOT_RCP;
    }
    if (info->cap_api && (!info->have_api || info->api < STL_HOST_MIN_RCP_API)) {
        snprintf(msg, cap, "RCP API %u on the C5 is older than this app accepts (%u or newer)", (unsigned)info->api,
                 STL_HOST_MIN_RCP_API);
        return STL_RCP_API_OLD;
    }
    if (info->cap_min_host && (!info->have_min_host || info->min_host > STL_HOST_RCP_API)) {
        snprintf(msg, cap, "the C5's RCP needs host API %u or newer, this app has %u: update the app",
                 (unsigned)info->min_host, STL_HOST_RCP_API);
        return STL_RCP_HOST_OLD;
    }
    uint32_t missing = info->have_radio_caps ? (required_radio_caps & ~info->radio_caps) : required_radio_caps;
    if (missing) {
        size_t n = (size_t)snprintf(msg, cap, "the C5's RCP lacks radio capabilities:");
        for (size_t i = 0; i < sizeof(s_cap_names) / sizeof(s_cap_names[0]) && n < cap; i++) {
            if (missing & (1u << i)) {
                n += (size_t)snprintf(msg + n, cap - n, " %s", s_cap_names[i]);
            }
        }
        return STL_RCP_RADIO_CAPS;
    }
    char ri[24], ro[24], hi[24], ho[24];
    bool rp = info->have_ncp && stl_version_commits(info->ncp, ri, sizeof(ri), ro, sizeof(ro));
    bool hp = stl_version_commits(host_version, hi, sizeof(hi), ho, sizeof(ho));
    if (!rp || !hp || !stl_same_commit(ro, ho)) {
        snprintf(msg, cap, "OpenThread on the C5 (%s) is not the build of this app's (%s): update the app and the C5 image", rp ? ro : "unknown",
                 hp ? ho : "unknown");
        return strict ? STL_RCP_BUILD : STL_RCP_OK;
    }
    return STL_RCP_OK;
}
