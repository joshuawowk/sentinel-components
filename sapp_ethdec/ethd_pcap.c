/* Classic pcap writer, and a reader for classic pcap and pcapng. */
#include "ethd_priv.h"

#define PCAPNG_SHB   0x0a0d0d0au
#define PCAPNG_IDB   0x00000001u
#define PCAPNG_SPB   0x00000003u
#define PCAPNG_EPB   0x00000006u
#define PCAPNG_BOM   0x1a2b3c4du
#define LINK_ETHERNET 1u
#define REC_MAX      (1u << 24)     /* larger records are taken as corruption */
#define IDB_OPT_MAX  512u           /* option bytes of an IDB that are looked at */

/* ------------------------------------------------------------------ writer */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void ethd_pcap_file_header(uint8_t out[ETHD_PCAP_HDR_LEN], uint32_t snaplen)
{
    put32(out, 0xa1b2c3d4u);
    out[4] = 2;     /* version major, 16 bits little-endian */
    out[5] = 0;
    out[6] = 4;     /* minor */
    out[7] = 0;
    put32(out + 8, 0);      /* thiszone */
    put32(out + 12, 0);     /* sigfigs */
    put32(out + 16, snaplen);
    put32(out + 20, LINK_ETHERNET);
}

size_t ethd_pcap_record(uint8_t *out, size_t cap, int64_t t_us, const uint8_t *frame, size_t len,
                        uint32_t snaplen)
{
    size_t incl = len < snaplen ? len : snaplen;
    if (!out || (!frame && incl > 0) || cap < ETHD_PCAP_REC_HDR_LEN + incl) {
        return 0;
    }
    if (t_us < 0) {
        t_us = 0;
    }
    put32(out, (uint32_t)(t_us / 1000000));
    put32(out + 4, (uint32_t)(t_us % 1000000));
    put32(out + 8, (uint32_t)incl);
    put32(out + 12, (uint32_t)len);
    if (incl > 0) {
        memcpy(out + ETHD_PCAP_REC_HDR_LEN, frame, incl);
    }
    return ETHD_PCAP_REC_HDR_LEN + incl;
}

/* ------------------------------------------------------------------ reader */

static bool host_le(void)
{
    const uint16_t one = 1;
    return *(const uint8_t *)&one == 1;
}

/* Reads exactly n bytes unless the source ends; returns the count read. */
static size_t rd_full(ethd_pcap_reader_t *r, void *buf, size_t n)
{
    uint8_t *p = buf;
    size_t got = 0;
    while (got < n) {
        size_t k = r->read(r->ctx, p + got, n - got);
        if (k == 0 || k > n - got) {
            break;
        }
        got += k;
    }
    return got;
}

static bool rd_skip(ethd_pcap_reader_t *r, uint64_t n)
{
    uint8_t tmp[128];
    while (n > 0) {
        size_t want = n < sizeof tmp ? (size_t)n : sizeof tmp;
        if (rd_full(r, tmp, want) != want) {
            return false;
        }
        n -= want;
    }
    return true;
}

/* A 16/32-bit value in the file's byte order. */
static uint32_t f32(const ethd_pcap_reader_t *r, const uint8_t *p)
{
    bool file_le = host_le() != r->swap;
    return file_le ? ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0]
                   : ethd_rd32(p);
}

static uint16_t f16(const ethd_pcap_reader_t *r, const uint8_t *p)
{
    bool file_le = host_le() != r->swap;
    return file_le ? (uint16_t)(((unsigned)p[1] << 8) | p[0]) : ethd_rd16(p);
}

static void set_order(ethd_pcap_reader_t *r, bool file_le)
{
    r->swap = file_le != host_le();
}

int ethd_pcap_open(ethd_pcap_reader_t *r, ethd_read_fn read, void *ctx)
{
    if (!r) {
        return ETHD_PCAP_E_FORMAT;
    }
    memset(r, 0, sizeof *r);
    if (!read) {
        return ETHD_PCAP_E_FORMAT;
    }
    r->read = read;
    r->ctx = ctx;
    uint8_t h[24];
    if (rd_full(r, h, 4) != 4) {
        return ETHD_PCAP_E_FORMAT;
    }
    uint32_t be = ethd_rd32(h);
    if (be == PCAPNG_SHB) {
        /* The section header: type (read), length, byte-order magic, then the rest of the block. */
        if (rd_full(r, h + 4, 8) != 8) {
            return ETHD_PCAP_E_FORMAT;
        }
        uint32_t bom_be = ethd_rd32(h + 8);
        if (bom_be == PCAPNG_BOM) {
            set_order(r, false);
        } else if (bom_be == 0x4d3c2b1au) {
            set_order(r, true);
        } else {
            return ETHD_PCAP_E_FORMAT;
        }
        uint32_t total = f32(r, h + 4);
        if (total < 28 || (total & 3u) != 0) {
            return ETHD_PCAP_E_FORMAT;
        }
        if (!rd_skip(r, total - 12u)) {
            return ETHD_PCAP_E_FORMAT;
        }
        r->fmt = 2;
        return ETHD_PCAP_OK;
    }
    bool le, nsec;
    if (be == 0xa1b2c3d4u) {
        le = false;
        nsec = false;
    } else if (be == 0xd4c3b2a1u) {
        le = true;
        nsec = false;
    } else if (be == 0xa1b23c4du) {
        le = false;
        nsec = true;
    } else if (be == 0x4d3cb2a1u) {
        le = true;
        nsec = true;
    } else {
        return ETHD_PCAP_E_FORMAT;
    }
    if (rd_full(r, h + 4, 20) != 20) {
        return ETHD_PCAP_E_FORMAT;
    }
    set_order(r, le);
    r->nsec = nsec;
    if (f16(r, h + 4) != 2) {
        return ETHD_PCAP_E_FORMAT;
    }
    r->snaplen = f32(r, h + 16);
    if ((f32(r, h + 20) & 0x0fffffffu) != LINK_ETHERNET) {
        return ETHD_PCAP_E_LINK;
    }
    r->fmt = 1;
    r->n_ifs = 1;
    r->if_ok[0] = 1;
    r->if_tsdiv[0] = nsec ? 1000000000u : 1000000u;
    return ETHD_PCAP_OK;
}

/* Ticks of a pcapng timestamp to microseconds without overflowing 64 bits. */
static int64_t ticks_to_us(uint64_t ticks, uint64_t div)
{
    if (div == 0) {
        div = 1000000;
    }
    uint64_t sec = ticks / div;
    uint64_t rem = ticks % div;
    while (div > 1000000000000ull) {
        div /= 10;
        rem /= 10;
    }
    return (int64_t)(sec * 1000000u + rem * 1000000u / div);
}

static int classic_next(ethd_pcap_reader_t *r, uint8_t *buf, size_t cap, size_t *caplen,
                        size_t *origlen, int64_t *t_us)
{
    uint8_t h[ETHD_PCAP_REC_HDR_LEN];
    size_t got = rd_full(r, h, sizeof h);
    if (got == 0) {
        return ETHD_PCAP_EOF;
    }
    if (got != sizeof h) {
        return ETHD_PCAP_E_FORMAT;
    }
    uint32_t sec = f32(r, h), frac = f32(r, h + 4), incl = f32(r, h + 8), orig = f32(r, h + 12);
    if (incl > REC_MAX) {
        return ETHD_PCAP_E_FORMAT;
    }
    *caplen = incl;
    *origlen = orig;
    *t_us = (int64_t)sec * 1000000 + (r->nsec ? frac / 1000u : frac);
    if (incl > cap) {
        r->frames_skipped++;
        return rd_skip(r, incl) ? ETHD_PCAP_E_SIZE : ETHD_PCAP_E_FORMAT;
    }
    if (rd_full(r, buf, incl) != incl) {
        return ETHD_PCAP_E_FORMAT;
    }
    r->frames_read++;
    return ETHD_PCAP_OK;
}

static int parse_idb(ethd_pcap_reader_t *r, uint32_t total)
{
    uint8_t b[8];
    if (total < 20 || rd_full(r, b, 8) != 8) {
        return ETHD_PCAP_E_FORMAT;
    }
    uint32_t snap = f32(r, b + 4);
    bool ok = f16(r, b) == LINK_ETHERNET;
    uint64_t div = 1000000;
    uint32_t optlen = total - 20;   /* options, then the trailing length */
    uint8_t opt[IDB_OPT_MAX];
    uint32_t have = optlen < sizeof opt ? optlen : (uint32_t)sizeof opt;
    if (rd_full(r, opt, have) != have || !rd_skip(r, (uint64_t)(optlen - have) + 4)) {
        return ETHD_PCAP_E_FORMAT;
    }
    for (uint32_t off = 0; off + 4 <= have;) {
        uint16_t code = f16(r, opt + off);
        uint32_t l = f16(r, opt + off + 2);
        off += 4;
        if (code == 0 || off + l > have) {
            break;
        }
        if (code == 9 && l >= 1) {      /* if_tsresol */
            uint8_t v = opt[off];
            uint32_t e = v & 0x7fu;
            if (v & 0x80u) {
                if (e > 62) {
                    ok = false;
                } else {
                    div = 1ull << e;
                }
            } else if (e > 18) {
                ok = false;
            } else {
                div = 1;
                for (uint32_t i = 0; i < e; i++) {
                    div *= 10;
                }
            }
        }
        off += (l + 3u) & ~3u;
    }
    if (r->n_ifs < ETHD_PCAP_MAX_IFS) {
        if (r->n_ifs == 0) {
            r->snaplen = snap;
        }
        r->if_ok[r->n_ifs] = ok;
        r->if_tsdiv[r->n_ifs] = div;
        r->n_ifs++;
    }
    return ETHD_PCAP_OK;
}

static int ng_next(ethd_pcap_reader_t *r, uint8_t *buf, size_t cap, size_t *caplen, size_t *origlen,
                   int64_t *t_us)
{
    for (;;) {
        uint8_t h[12];
        size_t got = rd_full(r, h, 8);
        if (got == 0) {
            return ETHD_PCAP_EOF;
        }
        if (got != 8) {
            return ETHD_PCAP_E_FORMAT;
        }
        uint32_t type = ethd_rd32(h);
        uint32_t total;
        if (type == PCAPNG_SHB) {   /* a new section: the byte order may change, interfaces restart */
            if (rd_full(r, h + 8, 4) != 4) {
                return ETHD_PCAP_E_FORMAT;
            }
            uint32_t bom_be = ethd_rd32(h + 8);
            if (bom_be == PCAPNG_BOM) {
                set_order(r, false);
            } else if (bom_be == 0x4d3c2b1au) {
                set_order(r, true);
            } else {
                return ETHD_PCAP_E_FORMAT;
            }
            total = f32(r, h + 4);
            if (total < 28 || (total & 3u) != 0 || !rd_skip(r, total - 12u)) {
                return ETHD_PCAP_E_FORMAT;
            }
            r->n_ifs = 0;
            memset(r->if_ok, 0, sizeof r->if_ok);
            continue;
        }
        type = f32(r, h);
        total = f32(r, h + 4);
        if (total < 12 || (total & 3u) != 0) {
            return ETHD_PCAP_E_FORMAT;
        }
        if (type == PCAPNG_IDB) {
            int e = parse_idb(r, total);
            if (e != ETHD_PCAP_OK) {
                return e;
            }
        } else if (type == PCAPNG_EPB) {
            uint8_t b[20];
            if (total < 32 || rd_full(r, b, 20) != 20) {
                return ETHD_PCAP_E_FORMAT;
            }
            uint32_t id = f32(r, b), cl = f32(r, b + 12), ol = f32(r, b + 16);
            if (((uint64_t)cl + 3u) / 4u * 4u > (uint64_t)total - 32u) {
                return ETHD_PCAP_E_FORMAT;
            }
            uint64_t rest = (uint64_t)total - 28u - cl;     /* padding, options, trailing length */
            if (id >= r->n_ifs || !r->if_ok[id]) {
                r->frames_skipped++;
                if (!rd_skip(r, (uint64_t)cl + rest)) {
                    return ETHD_PCAP_E_FORMAT;
                }
                continue;
            }
            uint64_t ticks = ((uint64_t)f32(r, b + 4) << 32) | f32(r, b + 8);
            *caplen = cl;
            *origlen = ol;
            *t_us = ticks_to_us(ticks, r->if_tsdiv[id]);
            if (cl > cap) {
                r->frames_skipped++;
                return rd_skip(r, (uint64_t)cl + rest) ? ETHD_PCAP_E_SIZE : ETHD_PCAP_E_FORMAT;
            }
            if (rd_full(r, buf, cl) != cl || !rd_skip(r, rest)) {
                return ETHD_PCAP_E_FORMAT;
            }
            r->frames_read++;
            return ETHD_PCAP_OK;
        } else if (type == PCAPNG_SPB) {
            uint8_t b[4];
            if (total < 16 || rd_full(r, b, 4) != 4) {
                return ETHD_PCAP_E_FORMAT;
            }
            uint32_t ol = f32(r, b);
            uint64_t area = (uint64_t)total - 16u;      /* packet data with its padding */
            if (r->n_ifs == 0 || !r->if_ok[0]) {
                r->frames_skipped++;
                if (!rd_skip(r, area + 4)) {
                    return ETHD_PCAP_E_FORMAT;
                }
                continue;
            }
            uint64_t cl = ol;
            if (r->snaplen && cl > r->snaplen) {
                cl = r->snaplen;
            }
            if (cl > area) {
                cl = area;
            }
            *caplen = (size_t)cl;
            *origlen = ol;
            *t_us = 0;
            if (cl > cap) {
                r->frames_skipped++;
                return rd_skip(r, area + 4) ? ETHD_PCAP_E_SIZE : ETHD_PCAP_E_FORMAT;
            }
            if (rd_full(r, buf, (size_t)cl) != cl || !rd_skip(r, area - cl + 4)) {
                return ETHD_PCAP_E_FORMAT;
            }
            r->frames_read++;
            return ETHD_PCAP_OK;
        } else if (!rd_skip(r, (uint64_t)total - 8u)) {
            return ETHD_PCAP_E_FORMAT;
        }
    }
}

int ethd_pcap_next(ethd_pcap_reader_t *r, uint8_t *buf, size_t cap, size_t *caplen, size_t *origlen,
                   int64_t *t_us)
{
    size_t c, o;
    int64_t t;
    if (!r || !r->read || !buf) {
        return ETHD_PCAP_E_FORMAT;
    }
    if (!caplen) {
        caplen = &c;
    }
    if (!origlen) {
        origlen = &o;
    }
    if (!t_us) {
        t_us = &t;
    }
    *caplen = 0;
    *origlen = 0;
    *t_us = 0;
    int e;
    if (r->fmt == 1) {
        e = classic_next(r, buf, cap, caplen, origlen, t_us);
    } else if (r->fmt == 2) {
        e = ng_next(r, buf, cap, caplen, origlen, t_us);
    } else {
        return ETHD_PCAP_E_FORMAT;
    }
    if (e == ETHD_PCAP_E_FORMAT) {
        r->fmt = 0;     /* the stream is out of step: stop */
    }
    return e;
}
