/* Sentinel radio protocol: the CC1101 module's payloads, registers and transmit rules (srp_cc1101.h).
 * Register values and formulas follow TI's CC1101 datasheet (SWRS061). */
#include <stdio.h>
#include <string.h>
#include "srp.h"
#include "srp_msg.h"
#include "srp_cc1101.h"

/* ---------- codecs ---------- */

size_t srp_cc_cfg_put(uint8_t *out, size_t cap, const srp_cc_cfg_t *c)
{
    if (cap < SRP_CC_CFG_LEN) {
        return 0;
    }
    srp_put32(out + 0, c->freq_hz);
    out[4] = c->mod;
    srp_put32(out + 5, c->rate_bps);
    srp_put32(out + 9, c->dev_hz);
    srp_put32(out + 13, c->rxbw_hz);
    out[17] = c->sync_mode;
    srp_put16(out + 18, c->sync_word);
    out[20] = c->len_mode;
    srp_put16(out + 21, c->pkt_len);
    out[23] = c->flags;
    out[24] = c->preamble;
    out[25] = (uint8_t)c->tx_dbm;
    return SRP_CC_CFG_LEN;
}

bool srp_cc_cfg_get(const uint8_t *in, size_t len, srp_cc_cfg_t *c)
{
    if (len < SRP_CC_CFG_LEN) {
        return false;
    }
    c->freq_hz = srp_get32(in + 0);
    c->mod = in[4];
    c->rate_bps = srp_get32(in + 5);
    c->dev_hz = srp_get32(in + 9);
    c->rxbw_hz = srp_get32(in + 13);
    c->sync_mode = in[17];
    c->sync_word = srp_get16(in + 18);
    c->len_mode = in[20];
    c->pkt_len = srp_get16(in + 21);
    c->flags = in[23];
    c->preamble = in[24];
    c->tx_dbm = (int8_t)in[25];
    return true;
}

size_t srp_cc_info_put(uint8_t *out, size_t cap, const srp_cc_info_t *i)
{
    if (cap < SRP_CC_INFO_LEN) {
        return 0;
    }
    out[0] = i->partnum;
    out[1] = i->version;
    out[2] = i->job;
    out[3] = i->marcstate;
    srp_put32(out + 4, i->freq_hz);
    srp_put32(out + 8, i->rated_lo_hz);
    srp_put32(out + 12, i->rated_hi_hz);
    srp_put32(out + 16, i->packets);
    srp_put32(out + 20, i->bursts);
    srp_put32(out + 24, i->tx_count);
    return SRP_CC_INFO_LEN;
}

bool srp_cc_info_get(const uint8_t *in, size_t len, srp_cc_info_t *i)
{
    if (len < SRP_CC_INFO_LEN) {
        return false;
    }
    i->partnum = in[0];
    i->version = in[1];
    i->job = in[2];
    i->marcstate = in[3];
    i->freq_hz = srp_get32(in + 4);
    i->rated_lo_hz = srp_get32(in + 8);
    i->rated_hi_hz = srp_get32(in + 12);
    i->packets = srp_get32(in + 16);
    i->bursts = srp_get32(in + 20);
    i->tx_count = srp_get32(in + 24);
    return true;
}

size_t srp_cc_sweep_put(uint8_t *out, size_t cap, const srp_cc_sweep_t *s)
{
    if (cap < SRP_CC_SWEEP_LEN) {
        return 0;
    }
    srp_put32(out + 0, s->start_hz);
    srp_put32(out + 4, s->step_hz);
    srp_put16(out + 8, s->count);
    srp_put16(out + 10, s->dwell_us);
    srp_put32(out + 12, s->rxbw_hz);
    srp_put16(out + 16, s->repeat);
    return SRP_CC_SWEEP_LEN;
}

bool srp_cc_sweep_get(const uint8_t *in, size_t len, srp_cc_sweep_t *s)
{
    if (len < SRP_CC_SWEEP_LEN) {
        return false;
    }
    s->start_hz = srp_get32(in + 0);
    s->step_hz = srp_get32(in + 4);
    s->count = srp_get16(in + 8);
    s->dwell_us = srp_get16(in + 10);
    s->rxbw_hz = srp_get32(in + 12);
    s->repeat = srp_get16(in + 16);
    return true;
}

size_t srp_cc_pulses_req_put(uint8_t *out, size_t cap, const srp_cc_pulses_req_t *r)
{
    if (cap < SRP_CC_PULSES_REQ_LEN) {
        return 0;
    }
    srp_put32(out + 0, r->freq_hz);
    srp_put32(out + 4, r->rxbw_hz);
    srp_put16(out + 8, (uint16_t)r->squelch_x2);
    srp_put16(out + 10, r->min_pulse_us);
    srp_put16(out + 12, r->end_gap_us);
    srp_put16(out + 14, r->min_pulses);
    return SRP_CC_PULSES_REQ_LEN;
}

bool srp_cc_pulses_req_get(const uint8_t *in, size_t len, srp_cc_pulses_req_t *r)
{
    if (len < SRP_CC_PULSES_REQ_LEN) {
        return false;
    }
    r->freq_hz = srp_get32(in + 0);
    r->rxbw_hz = srp_get32(in + 4);
    r->squelch_x2 = (int16_t)srp_get16(in + 8);
    r->min_pulse_us = srp_get16(in + 10);
    r->end_gap_us = srp_get16(in + 12);
    r->min_pulses = srp_get16(in + 14);
    return true;
}

size_t srp_cc_rssi_req_put(uint8_t *out, size_t cap, const srp_cc_rssi_req_t *r)
{
    if (cap < SRP_CC_RSSI_REQ_LEN) {
        return 0;
    }
    srp_put32(out + 0, r->freq_hz);
    srp_put32(out + 4, r->rxbw_hz);
    srp_put16(out + 8, r->interval_ms);
    srp_put16(out + 10, r->batch);
    return SRP_CC_RSSI_REQ_LEN;
}

bool srp_cc_rssi_req_get(const uint8_t *in, size_t len, srp_cc_rssi_req_t *r)
{
    if (len < SRP_CC_RSSI_REQ_LEN) {
        return false;
    }
    r->freq_hz = srp_get32(in + 0);
    r->rxbw_hz = srp_get32(in + 4);
    r->interval_ms = srp_get16(in + 8);
    r->batch = srp_get16(in + 10);
    return true;
}

size_t srp_cc_txdone_put(uint8_t *out, size_t cap, const srp_cc_txdone_t *d)
{
    if (cap < SRP_CC_TXDONE_LEN) {
        return 0;
    }
    srp_put16(out + 0, d->sent);
    srp_put16(out + 2, d->len);
    srp_put32(out + 4, d->air_ms);
    return SRP_CC_TXDONE_LEN;
}

bool srp_cc_txdone_get(const uint8_t *in, size_t len, srp_cc_txdone_t *d)
{
    if (len < SRP_CC_TXDONE_LEN) {
        return false;
    }
    d->sent = srp_get16(in + 0);
    d->len = srp_get16(in + 2);
    d->air_ms = srp_get32(in + 4);
    return true;
}

static void put16s(uint8_t *out, const int16_t *v, uint16_t n)
{
    for (uint16_t i = 0; i < n; i++) {
        srp_put16(out + 2 * i, (uint16_t)v[i]);
    }
}

size_t srp_cc_row_put(uint8_t *out, size_t cap, const srp_cc_row_t *r, const int16_t *dbm_x2)
{
    size_t len = SRP_CC_ROW_HDR + 2u * r->n;
    if (r->n > SRP_CC_ROW_MAX || cap < len) {
        return 0;
    }
    srp_put16(out + 0, r->sweep);
    srp_put32(out + 2, r->start_hz);
    srp_put32(out + 6, r->step_hz);
    srp_put16(out + 10, r->total);
    srp_put16(out + 12, r->first);
    srp_put16(out + 14, r->n);
    put16s(out + SRP_CC_ROW_HDR, dbm_x2, r->n);
    return len;
}

bool srp_cc_row_get(const uint8_t *in, size_t len, srp_cc_row_t *r)
{
    if (len < SRP_CC_ROW_HDR) {
        return false;
    }
    r->sweep = srp_get16(in + 0);
    r->start_hz = srp_get32(in + 2);
    r->step_hz = srp_get32(in + 6);
    r->total = srp_get16(in + 10);
    r->first = srp_get16(in + 12);
    r->n = srp_get16(in + 14);
    if (len < SRP_CC_ROW_HDR + 2u * r->n || (uint32_t)r->first + r->n > r->total) {
        return false;
    }
    r->dbm_x2 = in + SRP_CC_ROW_HDR;
    return true;
}

size_t srp_cc_packet_put(uint8_t *out, size_t cap, const srp_cc_packet_t *p)
{
    size_t len = SRP_CC_PACKET_HDR + p->len;
    if (p->len > SRP_CC_PKT_MAX || cap < len) {
        return 0;
    }
    srp_put32(out + 0, p->t_ms);
    srp_put16(out + 4, (uint16_t)p->rssi_x2);
    out[6] = p->lqi;
    out[7] = p->crc_ok;
    srp_put16(out + 8, p->len);
    if (p->len) {
        memcpy(out + SRP_CC_PACKET_HDR, p->data, p->len);
    }
    return len;
}

bool srp_cc_packet_get(const uint8_t *in, size_t len, srp_cc_packet_t *p)
{
    if (len < SRP_CC_PACKET_HDR) {
        return false;
    }
    p->t_ms = srp_get32(in + 0);
    p->rssi_x2 = (int16_t)srp_get16(in + 4);
    p->lqi = in[6];
    p->crc_ok = in[7];
    p->len = srp_get16(in + 8);
    if (len < SRP_CC_PACKET_HDR + (size_t)p->len) {
        return false;
    }
    p->data = in + SRP_CC_PACKET_HDR;
    return true;
}

size_t srp_cc_pulses_put(uint8_t *out, size_t cap, const srp_cc_pulses_t *p, const uint16_t *us)
{
    size_t len = SRP_CC_PULSES_HDR + 2u * p->n;
    if (p->n > SRP_CC_PULSES_MAX || cap < len) {
        return 0;
    }
    srp_put32(out + 0, p->t_ms);
    srp_put32(out + 4, p->freq_hz);
    srp_put16(out + 8, (uint16_t)p->rssi_x2);
    srp_put16(out + 10, p->n);
    for (uint16_t i = 0; i < p->n; i++) {
        srp_put16(out + SRP_CC_PULSES_HDR + 2 * i, us[i]);
    }
    return len;
}

bool srp_cc_pulses_get(const uint8_t *in, size_t len, srp_cc_pulses_t *p)
{
    if (len < SRP_CC_PULSES_HDR) {
        return false;
    }
    p->t_ms = srp_get32(in + 0);
    p->freq_hz = srp_get32(in + 4);
    p->rssi_x2 = (int16_t)srp_get16(in + 8);
    p->n = srp_get16(in + 10);
    if (len < SRP_CC_PULSES_HDR + 2u * p->n) {
        return false;
    }
    p->us = in + SRP_CC_PULSES_HDR;
    return true;
}

size_t srp_cc_rssi_put(uint8_t *out, size_t cap, const srp_cc_rssi_t *r, const int16_t *dbm_x2)
{
    size_t len = SRP_CC_RSSI_HDR + 2u * r->n;
    if (r->n > SRP_CC_RSSI_MAX || cap < len) {
        return 0;
    }
    srp_put32(out + 0, r->t_ms);
    srp_put32(out + 4, r->freq_hz);
    srp_put16(out + 8, r->interval_ms);
    srp_put16(out + 10, r->n);
    put16s(out + SRP_CC_RSSI_HDR, dbm_x2, r->n);
    return len;
}

bool srp_cc_rssi_get(const uint8_t *in, size_t len, srp_cc_rssi_t *r)
{
    if (len < SRP_CC_RSSI_HDR) {
        return false;
    }
    r->t_ms = srp_get32(in + 0);
    r->freq_hz = srp_get32(in + 4);
    r->interval_ms = srp_get16(in + 8);
    r->n = srp_get16(in + 10);
    if (len < SRP_CC_RSSI_HDR + 2u * r->n) {
        return false;
    }
    r->dbm_x2 = in + SRP_CC_RSSI_HDR;
    return true;
}

size_t srp_cc_tx_put(uint8_t *out, size_t cap, const srp_cc_tx_t *t)
{
    size_t len = SRP_CC_TX_HDR + t->len;
    if (t->len > SRP_CC_PKT_MAX || cap < len) {
        return 0;
    }
    srp_put16(out + 0, t->repeat);
    srp_put16(out + 2, t->gap_ms);
    srp_put16(out + 4, t->len);
    if (t->len) {
        memcpy(out + SRP_CC_TX_HDR, t->data, t->len);
    }
    return len;
}

bool srp_cc_tx_get(const uint8_t *in, size_t len, srp_cc_tx_t *t)
{
    if (len < SRP_CC_TX_HDR) {
        return false;
    }
    t->repeat = srp_get16(in + 0);
    t->gap_ms = srp_get16(in + 2);
    t->len = srp_get16(in + 4);
    if (t->len > SRP_CC_PKT_MAX || len < SRP_CC_TX_HDR + (size_t)t->len) {
        return false;
    }
    t->data = in + SRP_CC_TX_HDR;
    return true;
}

/* ---------- ranges and names ---------- */

bool srp_cc_freq_ok(uint32_t f)
{
    return (f >= 300000000u && f <= 348000000u) || (f >= 387000000u && f <= 464000000u) ||
           (f >= 779000000u && f <= 928000000u);
}

/* Datasheet values at 433 MHz; SRP_CC_TX_MIN is PATABLE 0x00, below the datasheet's lowest. */
static const int8_t k_pa_dbm[] = {SRP_CC_TX_MIN, -30, -20, -15, -10, 0, 5, 7, 10};
static const uint8_t k_pa_433[] = {0x00, 0x12, 0x0E, 0x1D, 0x34, 0x60, 0x84, 0xC8, 0xC0};
static const uint8_t k_preamble[] = {2, 3, 4, 6, 8, 12, 16, 24};

static int pa_index(int8_t dbm)
{
    for (int i = 0; i < (int)sizeof(k_pa_dbm); i++) {
        if (k_pa_dbm[i] == dbm) {
            return i;
        }
    }
    return -1;
}

static int preamble_index(uint8_t bytes)
{
    for (int i = 0; i < (int)sizeof(k_preamble); i++) {
        if (k_preamble[i] == bytes) {
            return i;
        }
    }
    return -1;
}

const char *srp_cc_cfg_check(const srp_cc_cfg_t *c)
{
    if (!srp_cc_freq_ok(c->freq_hz)) {
        return "frequency outside the chip's bands";
    }
    if (c->mod != SRP_CC_2FSK && c->mod != SRP_CC_GFSK && c->mod != SRP_CC_OOK && c->mod != SRP_CC_4FSK &&
        c->mod != SRP_CC_MSK) {
        return "unknown modulation";
    }
    if (c->rate_bps < 25 || c->rate_bps > 500000) {
        return "symbol rate out of range (25 to 500000)";
    }
    if ((c->mod == SRP_CC_OOK || c->mod == SRP_CC_4FSK) && c->rate_bps > 250000) {
        return "OOK and 4-FSK stop at 250000";
    }
    if (c->mod == SRP_CC_MSK && c->rate_bps < 26000) {
        return "MSK needs 26000 or more";
    }
    if (c->rxbw_hz < 50000 || c->rxbw_hz > 812500) {
        return "receive filter out of range (58 to 812 kHz)";
    }
    if (c->sync_mode > SRP_CC_SYNC_30_32CS) {
        return "unknown sync mode";
    }
    if (c->len_mode > SRP_CC_LEN_VARIABLE) {
        return "unknown length mode";
    }
    if (c->pkt_len == 0 || c->pkt_len > SRP_CC_PKT_MAX) {
        return "packet length out of range (1 to 1024)";
    }
    if (c->len_mode == SRP_CC_LEN_VARIABLE && c->pkt_len > 255) {
        return "variable length stops at 255";
    }
    if ((c->flags & SRP_CC_F_FEC) && (c->len_mode != SRP_CC_LEN_FIXED || (c->flags & SRP_CC_F_MANCHESTER))) {
        return "FEC needs fixed length and no Manchester";
    }
    if ((c->flags & SRP_CC_F_MANCHESTER) && (c->mod == SRP_CC_4FSK || c->mod == SRP_CC_MSK)) {
        return "Manchester is not offered with 4-FSK or MSK";
    }
    if (preamble_index(c->preamble) < 0) {
        return "preamble must be 2, 3, 4, 6, 8, 12, 16 or 24 bytes";
    }
    if (pa_index(c->tx_dbm) < 0) {
        return "transmit power must be minimum, -30, -20, -15, -10, 0, 5, 7 or 10 dBm";
    }
    return NULL;
}

const char *srp_cc_mod_str(uint8_t mod)
{
    switch (mod) {
    case SRP_CC_2FSK: return "2-FSK";
    case SRP_CC_GFSK: return "GFSK";
    case SRP_CC_OOK:  return "OOK";
    case SRP_CC_4FSK: return "4-FSK";
    case SRP_CC_MSK:  return "MSK";
    default:          return "?";
    }
}

/* ---------- register math (datasheet sections 12, 13, 16 and 21) ---------- */

uint32_t srp_cc_freq_word(uint32_t freq_hz)
{
    /* f = fxosc / 2^16 * FREQ */
    return (uint32_t)((((uint64_t)freq_hz << 16) + SRP_CC_XOSC_HZ / 2) / SRP_CC_XOSC_HZ) & 0x3FFFFFu;
}

uint32_t srp_cc_freq_hz(uint32_t word)
{
    return (uint32_t)(((uint64_t)word * SRP_CC_XOSC_HZ + (1u << 15)) >> 16);
}

/* R = (256 + M) * 2^E * fxosc / 2^28 */
static uint32_t rate_of(uint8_t e, uint8_t m)
{
    return (uint32_t)((((uint64_t)(256u + m) << e) * SRP_CC_XOSC_HZ + (1ull << 27)) >> 28);
}

static void rate_bits(uint32_t rate, uint8_t *e_out, uint8_t *m_out)
{
    uint8_t best_e = 0, best_m = 0;
    uint32_t best_err = UINT32_MAX;
    for (uint8_t e = 0; e < 16; e++) {
        /* M = R * 2^28 / (fxosc * 2^E) - 256, rounded */
        uint64_t num = ((uint64_t)rate << 28);
        uint64_t den = (uint64_t)SRP_CC_XOSC_HZ << e;
        int64_t m = (int64_t)((num + den / 2) / den) - 256;
        if (m < 0 || m > 255) {
            continue;
        }
        uint32_t got = rate_of(e, (uint8_t)m);
        uint32_t err = got > rate ? got - rate : rate - got;
        if (err < best_err) {
            best_err = err;
            best_e = e;
            best_m = (uint8_t)m;
        }
    }
    *e_out = best_e;
    *m_out = best_m;
}

/* f_dev = fxosc / 2^17 * (8 + M) * 2^E */
static uint32_t dev_of(uint8_t e, uint8_t m)
{
    return (uint32_t)((((uint64_t)(8u + m) << e) * SRP_CC_XOSC_HZ + (1u << 16)) >> 17);
}

static uint8_t dev_bits(uint32_t dev, uint32_t *actual)
{
    uint8_t best = 0;
    uint32_t best_err = UINT32_MAX;
    for (uint8_t e = 0; e < 8; e++) {
        for (uint8_t m = 0; m < 8; m++) {
            uint32_t got = dev_of(e, m);
            uint32_t err = got > dev ? got - dev : dev - got;
            if (err < best_err) {
                best_err = err;
                best = (uint8_t)((e << 4) | m);
                *actual = got;
            }
        }
    }
    return best;
}

/* BW = fxosc / (8 * (4 + M) * 2^E) */
static uint32_t bw_of(uint8_t e, uint8_t m)
{
    return SRP_CC_XOSC_HZ / (8u * (4u + m) << e);
}

uint8_t srp_cc_rxbw_bits(uint32_t rxbw_hz, uint32_t *actual_hz)
{
    uint8_t best = 0;           /* E=0, M=0: 812.5 kHz, the widest */
    uint32_t best_bw = bw_of(0, 0);
    for (uint8_t e = 0; e < 4; e++) {
        for (uint8_t m = 0; m < 4; m++) {
            uint32_t bw = bw_of(e, m);
            if (bw >= rxbw_hz && bw < best_bw) {
                best_bw = bw;
                best = (uint8_t)((e << 2) | m);
            }
        }
    }
    if (actual_hz) {
        *actual_hz = best_bw;
    }
    return (uint8_t)(best << 4);
}

const char *srp_cc_build(const srp_cc_cfg_t *c, srp_cc_job_t job, srp_cc_regs_t *out, srp_cc_cfg_t *actual)
{
    const char *why = srp_cc_cfg_check(c);
    if (why) {
        return why;
    }
    srp_cc_cfg_t a = *c;
    uint8_t *r = out->r;
    memset(out, 0, sizeof(*out));
    bool ook = c->mod == SRP_CC_OOK;

    r[0x00] = 0x0E;                             /* IOCFG2: carrier sense */
    r[0x01] = 0x2E;                             /* IOCFG1: high impedance (GDO1 is MISO) */
    r[0x02] = job == SRP_CC_JOB_PULSES ? 0x0D   /* IOCFG0: asynchronous serial data out */
            : job == SRP_CC_JOB_PACKETS ? 0x06  /* sync word to end of packet */
            : 0x2E;
    r[0x03] = 0x47;                             /* FIFOTHR: ADC retention, 32 bytes in RX / 33 free in TX */
    r[0x04] = (uint8_t)(c->sync_word >> 8);     /* SYNC1 */
    r[0x05] = (uint8_t)c->sync_word;            /* SYNC0 */
    r[0x06] = (uint8_t)(c->len_mode == SRP_CC_LEN_VARIABLE ? c->pkt_len : (c->pkt_len & 0xFF));  /* PKTLEN */
    r[0x07] = 0x04;                             /* PKTCTRL1: append RSSI and LQI/CRC_OK */
    uint8_t length_config = c->len_mode == SRP_CC_LEN_VARIABLE ? 1 : (c->pkt_len > 255 ? 2 : 0);
    uint8_t pkt_format = job == SRP_CC_JOB_PULSES ? 3 : 0;
    r[0x08] = (uint8_t)(((c->flags & SRP_CC_F_WHITEN) ? 0x40 : 0) | (pkt_format << 4) |
                        ((c->flags & SRP_CC_F_CRC) ? 0x04 : 0) | length_config);   /* PKTCTRL0 */
    r[0x09] = 0x00;                             /* ADDR */
    r[0x0A] = 0x00;                             /* CHANNR */
    r[0x0B] = c->rxbw_hz > 325000 ? 0x0C : 0x06;    /* FSCTRL1: IF 304 or 152 kHz */
    r[0x0C] = 0x00;                             /* FSCTRL0 */
    uint32_t fw = srp_cc_freq_word(c->freq_hz);
    r[0x0D] = (uint8_t)(fw >> 16);
    r[0x0E] = (uint8_t)(fw >> 8);
    r[0x0F] = (uint8_t)fw;
    a.freq_hz = srp_cc_freq_hz(fw);

    uint8_t de, dm;
    rate_bits(c->rate_bps, &de, &dm);
    a.rate_bps = rate_of(de, dm);
    uint8_t bw = srp_cc_rxbw_bits(c->rxbw_hz, &a.rxbw_hz);
    r[0x10] = (uint8_t)(bw | de);               /* MDMCFG4 */
    r[0x11] = dm;                               /* MDMCFG3 */
    r[0x12] = (uint8_t)((a.rate_bps > 250000 ? 0x80 : 0) | (c->mod << 4) |
                        ((c->flags & SRP_CC_F_MANCHESTER) ? 0x08 : 0) | (c->sync_mode & 7));   /* MDMCFG2 */
    r[0x13] = (uint8_t)(((c->flags & SRP_CC_F_FEC) ? 0x80 : 0) | (preamble_index(c->preamble) << 4) | 0x02);  /* MDMCFG1 */
    r[0x14] = 0xF8;                             /* MDMCFG0: channel spacing (unused, CHANNR 0) */
    if (ook) {
        r[0x15] = 0x00;
        a.dev_hz = 0;
    } else {
        r[0x15] = dev_bits(c->dev_hz, &a.dev_hz);   /* DEVIATN */
    }
    r[0x16] = 0x07;                             /* MCSM2 */
    r[0x17] = 0x0C;                             /* MCSM1: stay in RX after a packet, idle after TX */
    r[0x18] = 0x18;                             /* MCSM0: calibrate from idle to RX or TX */
    r[0x19] = 0x16;                             /* FOCCFG */
    r[0x1A] = 0x6C;                             /* BSCFG */
    r[0x1B] = ook ? 0x03 : 0x43;                /* AGCCTRL2 */
    r[0x1C] = ook ? 0x00 : 0x40;                /* AGCCTRL1 */
    r[0x1D] = ook ? 0x92 : 0x91;                /* AGCCTRL0 */
    r[0x1E] = 0x87;                             /* WOREVT1 (reset value) */
    r[0x1F] = 0x6B;                             /* WOREVT0 */
    r[0x20] = 0xFB;                             /* WORCTRL */
    r[0x21] = a.rate_bps > 100000 ? 0xB6 : 0x56;    /* FREND1 */
    r[0x22] = ook ? 0x11 : 0x10;                /* FREND0: PA_POWER index 1 for OOK (0 = off) */
    r[0x23] = 0xE9;                             /* FSCAL3 */
    r[0x24] = 0x2A;                             /* FSCAL2 */
    r[0x25] = 0x00;                             /* FSCAL1 */
    r[0x26] = 0x1F;                             /* FSCAL0 */
    r[0x27] = 0x41;                             /* RCCTRL1 (reset value) */
    r[0x28] = 0x00;                             /* RCCTRL0 */
    r[0x29] = 0x59;                             /* FSTEST */
    r[0x2A] = 0x7F;                             /* PTEST */
    r[0x2B] = 0x3F;                             /* AGCTEST */
    r[0x2C] = a.rate_bps > 100000 ? 0x88 : 0x81;    /* TEST2 */
    r[0x2D] = a.rate_bps > 100000 ? 0x31 : 0x35;    /* TEST1 */
    r[0x2E] = 0x09;                             /* TEST0 */

    uint8_t pa = k_pa_433[pa_index(c->tx_dbm)];
    if (ook) {
        out->patable[0] = 0x00;
        out->patable[1] = pa;
    } else {
        out->patable[0] = pa;
    }
    if (actual) {
        *actual = a;
    }
    return NULL;
}

uint32_t srp_cc_air_ms(const srp_cc_cfg_t *c, uint16_t len)
{
    uint32_t sync = (c->sync_mode & 3) == 3 ? 4 : ((c->sync_mode & 3) ? 2 : 0);
    uint32_t body = (uint32_t)len + (c->len_mode == SRP_CC_LEN_VARIABLE ? 1 : 0) + ((c->flags & SRP_CC_F_CRC) ? 2 : 0);
    if (c->flags & SRP_CC_F_FEC) {
        body *= 2;
    }
    uint32_t bits = (c->preamble + sync + body) * 8u;
    if (c->flags & SRP_CC_F_MANCHESTER) {
        bits *= 2;
    }
    if (c->mod == SRP_CC_4FSK) {
        bits = (bits + 1) / 2;      /* two bits per symbol */
    }
    uint32_t rate = c->rate_bps ? c->rate_bps : 1;
    return (uint32_t)(((uint64_t)bits * 1000u + rate - 1) / rate);
}

uint32_t srp_cc_tx_ms(const srp_cc_cfg_t *c, uint16_t len, uint16_t repeat, uint16_t gap_ms,
                      uint32_t overhead_ms)
{
    uint32_t times = repeat ? repeat : 1u;
    return (srp_cc_air_ms(c, len) + overhead_ms) * times + (uint32_t)gap_ms * (times - 1u);
}

/* ---------- transmit rules ---------- */

#define USCA_MIN_QUIET_MS  10000u
#define USCA_QUIET_FACTOR  30u

const char *srp_cc_tx_check(uint8_t region, const srp_cc_cfg_t *c, uint32_t dur_ms,
                            const srp_cc_duty_t *d, uint32_t now_ms, char *why, size_t why_cap)
{
    const char *bad = srp_cc_cfg_check(c);
    if (bad) {
        return bad;
    }
    if (region == SRP_REGION_LAB) {
        return NULL;
    }
    if (region != SRP_REGION_US_CA) {
        return "no radio region set";
    }
    if (c->freq_hz < SRP_CC_USCA_LO_HZ || c->freq_hz > SRP_CC_USCA_HI_HZ) {
        return "US/Canada: transmit only from 433.05 to 434.79 MHz";
    }
    if (c->tx_dbm != SRP_CC_USCA_TX_DBM) {
        return "US/Canada: transmit power must be the chip's minimum";
    }
    if (dur_ms > SRP_CC_USCA_PLAN_MS) {
        return "US/Canada: one transmission, repeats and gaps included, plans at most 0.9 s";
    }
    if (d && d->any) {
        uint32_t quiet = d->last_len_ms * USCA_QUIET_FACTOR;
        if (quiet < USCA_MIN_QUIET_MS) {
            quiet = USCA_MIN_QUIET_MS;
        }
        /* signed: the noted end is in the future while a transmission is planned or running */
        int32_t since = (int32_t)(now_ms - d->last_end_ms);
        if (since < (int32_t)quiet) {
            if (why && why_cap) {
                snprintf(why, why_cap, "US/Canada: wait %u s between transmissions",
                         (unsigned)(((int64_t)quiet - since + 999) / 1000));
                return why;
            }
            return "US/Canada: too soon after the last transmission";
        }
    }
    return NULL;
}

void srp_cc_duty_note(srp_cc_duty_t *d, uint32_t end_ms, uint32_t dur_ms)
{
    d->any = true;
    d->last_end_ms = end_ms;
    d->last_len_ms = dur_ms;
}

void srp_cc_duty_done(srp_cc_duty_t *d, uint32_t end_ms, uint32_t dur_ms)
{
    if (!d->any) {
        srp_cc_duty_note(d, end_ms, dur_ms);
        return;
    }
    if ((int32_t)(end_ms - d->last_end_ms) > 0) {
        d->last_end_ms = end_ms;
    }
    if (dur_ms > d->last_len_ms) {
        d->last_len_ms = dur_ms;
    }
}
