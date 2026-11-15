#include "eth_proto.h"
#include <string.h>

#define DT_CONFIG       0x02
#define DT_INTERFACE    0x04
#define DT_ENDPOINT     0x05
#define DT_CS_INTERFACE 0x24

#define CLASS_CDC       0x02
#define CLASS_CDC_DATA  0x0A
#define SUBCLASS_ECM    0x06
#define SUBCLASS_NCM    0x0D

#define CS_UNION        0x06
#define CS_ETHERNET     0x0F
#define CS_NCM          0x1A

#define NTH16_SIG       0x484D434Eu     /* "NCMH" */
#define NDP16_SIG       0x304D434Eu     /* "NCM0" (no CRC) */
#define NTH16_LEN       12
#define NDP16_HDR       8

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }

/* The descriptor after the one at *off (the first when *off is SIZE_MAX), or NULL at the end
 * or at a malformed length. */
static const uint8_t *next_desc(const uint8_t *cfg, size_t len, size_t *off)
{
    size_t o = *off == (size_t)-1 ? 0 : *off + cfg[*off];
    if (o + 2 > len || cfg[o] < 2 || o + cfg[o] > len) {
        return NULL;
    }
    *off = o;
    return cfg + o;
}

bool ethp_find_function(const uint8_t *cfg, size_t len, ethp_func_t *out)
{
    memset(out, 0, sizeof(*out));
    if (len < 9 || cfg[1] != DT_CONFIG) {
        return false;
    }
    size_t total = le16(cfg + 2);
    if (total < len) {
        len = total;
    }
    out->config_value = cfg[5];
    out->max_segment = 1514;

    /* Pass 1: the communications interface, its functional descriptors and its interrupt
     * endpoint. Functional descriptors follow their interface descriptor. */
    bool in_ctrl = false, found = false, have_union = false;
    const uint8_t *d;
    size_t off = (size_t)-1;
    while ((d = next_desc(cfg, len, &off))) {
        if (d[1] == DT_INTERFACE && d[0] >= 9) {
            if (found) {
                in_ctrl = false;
                if (d[2] != out->ctrl_if) {
                    break;      /* past the function's communications interface */
                }
                continue;
            }
            if (d[5] == CLASS_CDC && (d[6] == SUBCLASS_ECM || d[6] == SUBCLASS_NCM)) {
                found = in_ctrl = true;
                out->proto = d[6] == SUBCLASS_ECM ? ETHP_ECM : ETHP_NCM;
                out->ctrl_if = d[2];
            }
        } else if (in_ctrl && d[1] == DT_CS_INTERFACE && d[0] >= 3) {
            if (d[2] == CS_UNION && d[0] >= 5) {
                out->data_if = d[4];
                have_union = true;
            } else if (d[2] == CS_ETHERNET && d[0] >= 13) {
                out->mac_str = d[3];
                uint16_t seg = le16(d + 8);
                if (seg >= 64) {
                    out->max_segment = seg;
                }
            } else if (d[2] == CS_NCM && d[0] >= 6) {
                out->ncm_caps = d[5];
            }
        } else if (in_ctrl && d[1] == DT_ENDPOINT && d[0] >= 7) {
            if ((d[2] & 0x80) && (d[3] & 0x03) == 0x03 && !out->notify_ep && (le16(d + 4) & 0x7FF)) {
                out->notify_ep = d[2];
                out->notify_mps = le16(d + 4) & 0x7FF;
            }
        }
    }
    if (!found) {
        return false;
    }
    if (!have_union) {
        out->data_if = (uint8_t)(out->ctrl_if + 1);
    }

    /* Pass 2: the data interface's alternate setting with a bulk IN and a bulk OUT. */
    int cur_if = -1, cur_alt = -1;
    bool is_data = false;
    uint8_t in = 0, outp = 0;
    uint16_t in_mps = 0, out_mps = 0;
    off = (size_t)-1;
    while ((d = next_desc(cfg, len, &off))) {
        if (d[1] == DT_INTERFACE && d[0] >= 9) {
            if (is_data && in && outp) {
                break;          /* the previous alternate setting had both endpoints */
            }
            cur_if = d[2];
            cur_alt = d[3];
            is_data = cur_if == out->data_if && d[5] == CLASS_CDC_DATA;
            in = outp = 0;
        } else if (is_data && d[1] == DT_ENDPOINT && d[0] >= 7 && (d[3] & 0x03) == 0x02) {
            if (d[2] & 0x80) {
                in = d[2];
                in_mps = le16(d + 4) & 0x7FF;
            } else {
                outp = d[2];
                out_mps = le16(d + 4) & 0x7FF;
            }
        }
    }
    if (!(is_data && in && outp) || !in_mps || !out_mps) {
        out->proto = 0;
        return false;
    }
    out->data_alt = (uint8_t)cur_alt;
    out->in_ep = in;
    out->out_ep = outp;
    out->in_mps = in_mps;
    out->out_mps = out_mps;
    (void)cur_if;
    return true;
}

static int hexval(uint16_t c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool ethp_parse_mac(const uint8_t *s, size_t len, uint8_t mac[6])
{
    /* bLength, bDescriptorType (3), then 12 UTF-16LE characters */
    if (len < 26 || s[0] < 26 || s[1] != 0x03) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        int hi = hexval(le16(s + 2 + i * 4)), lo = hexval(le16(s + 4 + i * 4));
        if (hi < 0 || lo < 0) {
            return false;
        }
        mac[i] = (uint8_t)(hi << 4 | lo);
    }
    /* all zero or multicast is not a station address */
    return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) && !(mac[0] & 1);
}

bool ethp_parse_ntb_params(const uint8_t *p, size_t len, ethp_ntb_params_t *o)
{
    if (len < 28 || le16(p) < 28) {
        return false;
    }
    o->formats = le16(p + 2);
    o->in_max = le32(p + 4);
    o->in_divisor = le16(p + 8);
    o->in_remainder = le16(p + 10);
    o->in_align = le16(p + 12);
    o->out_max = le32(p + 16);
    o->out_divisor = le16(p + 20);
    o->out_remainder = le16(p + 22);
    o->out_align = le16(p + 24);
    o->out_max_datagrams = le16(p + 26);
    return (o->formats & 1) != 0;       /* NTB16 is mandatory for us */
}

/* Smallest offset >= at with offset % div == rem (div 0 or 1: any). */
static size_t place(size_t at, uint16_t div, uint16_t rem)
{
    if (div <= 1) {
        return at;
    }
    rem %= div;
    size_t r = at % div;
    return r <= rem ? at - r + rem : at - r + div + rem;
}

size_t ethp_ncm_build(uint8_t *out, size_t cap, const uint8_t *frame, size_t len, uint16_t seq,
                      const ethp_ntb_params_t *prm)
{
    uint16_t align = prm->out_align >= 4 ? prm->out_align : 4;
    if (align & (align - 1)) {
        align = 4;      /* must be a power of two; fall back to the minimum */
    }
    size_t ndp = (NTH16_LEN + align - 1) & ~(size_t)(align - 1);
    size_t ndp_len = NDP16_HDR + 2 * 4;          /* one datagram pointer and the terminator */
    size_t dg = place(ndp + ndp_len, prm->out_divisor, prm->out_remainder);
    size_t total = dg + len;
    if (!len || total > cap || total > 0xFFFF || (prm->out_max && total > prm->out_max)) {
        return 0;
    }
    memset(out, 0, dg);
    put32(out, NTH16_SIG);
    put16(out + 4, NTH16_LEN);
    put16(out + 6, seq);
    put16(out + 8, (uint16_t)total);
    put16(out + 10, (uint16_t)ndp);
    put32(out + ndp, NDP16_SIG);
    put16(out + ndp + 4, (uint16_t)ndp_len);
    put16(out + ndp + 6, 0);                     /* wNextNdpIndex */
    put16(out + ndp + 8, (uint16_t)dg);
    put16(out + ndp + 10, (uint16_t)len);
    /* the terminating entry (0, 0) is already zero */
    memcpy(out + dg, frame, len);
    return total;
}

int ethp_ncm_parse(const uint8_t *ntb, size_t len, ethp_dgram_cb_t cb, void *ctx)
{
    if (len < NTH16_LEN || le32(ntb) != NTH16_SIG || le16(ntb + 4) != NTH16_LEN) {
        return -1;
    }
    size_t blk = le16(ntb + 8);
    if (blk < NTH16_LEN || blk > len) {
        return -1;
    }
    int n = 0;
    size_t ndp = le16(ntb + 10);
    for (int hops = 0; ndp && hops < 8; hops++) {
        if ((ndp & 3) || ndp < NTH16_LEN || ndp + NDP16_HDR > blk || le32(ntb + ndp) != NDP16_SIG) {
            return n ? n : -1;
        }
        size_t ndp_len = le16(ntb + ndp + 4);
        if (ndp_len < NDP16_HDR + 4 || ndp + ndp_len > blk) {
            return n ? n : -1;
        }
        for (size_t e = ndp + NDP16_HDR; e + 4 <= ndp + ndp_len; e += 4) {
            size_t idx = le16(ntb + e), dl = le16(ntb + e + 2);
            if (!idx || !dl) {
                break;          /* terminator */
            }
            if (idx < NTH16_LEN || idx + dl > blk || dl < 14) {
                continue;       /* a bad pointer: skip that datagram, keep the rest */
            }
            cb(ntb + idx, dl, ctx);
            n++;
        }
        ndp = le16(ntb + ndp + 6);
    }
    return n;
}
