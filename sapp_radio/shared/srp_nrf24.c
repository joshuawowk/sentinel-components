/* Sentinel radio protocol: the nRF24 module's payloads, registers and transmit rules (srp_nrf24.h).
 * Register values follow Nordic's nRF24L01+ Product Specification v1.0. */
#include <string.h>
#include "srp.h"
#include "srp_msg.h"
#include "srp_nrf24.h"

/* ---------- codecs ---------- */

size_t srp_nrf_cfg_put(uint8_t *out, size_t cap, const srp_nrf_cfg_t *c)
{
    if (cap < SRP_NRF_CFG_LEN) {
        return 0;
    }
    out[0] = c->channel;
    out[1] = c->rate;
    out[2] = (uint8_t)c->tx_dbm;
    out[3] = c->addr_width;
    memcpy(out + 4, c->addr, 5);
    out[9] = c->crc;
    out[10] = c->payload_len;
    out[11] = c->flags;
    out[12] = c->retries;
    srp_put16(out + 13, c->retry_us);
    memcpy(out + 15, c->addr1, 5);
    return SRP_NRF_CFG_LEN;
}

bool srp_nrf_cfg_get(const uint8_t *in, size_t len, srp_nrf_cfg_t *c)
{
    if (len < SRP_NRF_CFG_LEN) {
        return false;
    }
    c->channel = in[0];
    c->rate = in[1];
    c->tx_dbm = (int8_t)in[2];
    c->addr_width = in[3];
    memcpy(c->addr, in + 4, 5);
    c->crc = in[9];
    c->payload_len = in[10];
    c->flags = in[11];
    c->retries = in[12];
    c->retry_us = srp_get16(in + 13);
    memcpy(c->addr1, in + 15, 5);
    return true;
}

size_t srp_nrf_info_put(uint8_t *out, size_t cap, const srp_nrf_info_t *i)
{
    if (cap < SRP_NRF_INFO_LEN) {
        return 0;
    }
    out[0] = i->plus;
    out[1] = i->status;
    out[2] = i->job;
    out[3] = i->rf_ch;
    out[4] = i->rf_setup;
    out[5] = i->config;
    srp_put32(out + 6, i->packets);
    srp_put32(out + 10, i->tx_ok);
    srp_put32(out + 14, i->tx_fail);
    return SRP_NRF_INFO_LEN;
}

bool srp_nrf_info_get(const uint8_t *in, size_t len, srp_nrf_info_t *i)
{
    if (len < SRP_NRF_INFO_LEN) {
        return false;
    }
    i->plus = in[0];
    i->status = in[1];
    i->job = in[2];
    i->rf_ch = in[3];
    i->rf_setup = in[4];
    i->config = in[5];
    i->packets = srp_get32(in + 6);
    i->tx_ok = srp_get32(in + 10);
    i->tx_fail = srp_get32(in + 14);
    return true;
}

size_t srp_nrf_scan_put(uint8_t *out, size_t cap, const srp_nrf_scan_t *s)
{
    if (cap < SRP_NRF_SCAN_LEN) {
        return 0;
    }
    out[0] = s->first;
    out[1] = s->last;
    srp_put16(out + 2, s->dwell_us);
    out[4] = s->samples;
    srp_put16(out + 5, s->repeat);
    return SRP_NRF_SCAN_LEN;
}

bool srp_nrf_scan_get(const uint8_t *in, size_t len, srp_nrf_scan_t *s)
{
    if (len < SRP_NRF_SCAN_LEN) {
        return false;
    }
    s->first = in[0];
    s->last = in[1];
    s->dwell_us = srp_get16(in + 2);
    s->samples = in[4];
    s->repeat = srp_get16(in + 5);
    return true;
}

size_t srp_nrf_carrier_req_put(uint8_t *out, size_t cap, const srp_nrf_carrier_req_t *r)
{
    if (cap < SRP_NRF_CARRIER_REQ_LEN) {
        return 0;
    }
    out[0] = r->channel;
    srp_put16(out + 1, r->interval_ms);
    srp_put16(out + 3, r->batch);
    out[5] = r->samples;
    return SRP_NRF_CARRIER_REQ_LEN;
}

bool srp_nrf_carrier_req_get(const uint8_t *in, size_t len, srp_nrf_carrier_req_t *r)
{
    if (len < SRP_NRF_CARRIER_REQ_LEN) {
        return false;
    }
    r->channel = in[0];
    r->interval_ms = srp_get16(in + 1);
    r->batch = srp_get16(in + 3);
    r->samples = in[5];
    return true;
}

size_t srp_nrf_txdone_put(uint8_t *out, size_t cap, const srp_nrf_txdone_t *d)
{
    if (cap < SRP_NRF_TXDONE_LEN) {
        return 0;
    }
    srp_put16(out + 0, d->sent);
    srp_put16(out + 2, d->acked);
    srp_put16(out + 4, d->retries);
    srp_put16(out + 6, d->lost);
    return SRP_NRF_TXDONE_LEN;
}

bool srp_nrf_txdone_get(const uint8_t *in, size_t len, srp_nrf_txdone_t *d)
{
    if (len < SRP_NRF_TXDONE_LEN) {
        return false;
    }
    d->sent = srp_get16(in + 0);
    d->acked = srp_get16(in + 2);
    d->retries = srp_get16(in + 4);
    d->lost = srp_get16(in + 6);
    return true;
}

size_t srp_nrf_row_put(uint8_t *out, size_t cap, const srp_nrf_row_t *r, const uint8_t *hits)
{
    size_t len = SRP_NRF_ROW_HDR + (size_t)r->n;
    if ((unsigned)r->first + r->n > SRP_NRF_CHANNELS || cap < len) {
        return 0;
    }
    srp_put16(out + 0, r->sweep);
    out[2] = r->first;
    out[3] = r->n;
    out[4] = r->samples;
    if (r->n) {
        memcpy(out + SRP_NRF_ROW_HDR, hits, r->n);
    }
    return len;
}

bool srp_nrf_row_get(const uint8_t *in, size_t len, srp_nrf_row_t *r)
{
    if (len < SRP_NRF_ROW_HDR) {
        return false;
    }
    r->sweep = srp_get16(in + 0);
    r->first = in[2];
    r->n = in[3];
    r->samples = in[4];
    if (len < SRP_NRF_ROW_HDR + (size_t)r->n || (unsigned)r->first + r->n > SRP_NRF_CHANNELS) {
        return false;
    }
    r->hits = in + SRP_NRF_ROW_HDR;
    return true;
}

size_t srp_nrf_packet_put(uint8_t *out, size_t cap, const srp_nrf_packet_t *p)
{
    size_t len = SRP_NRF_PACKET_HDR + (size_t)p->len;
    if (p->len > SRP_NRF_PAYLOAD_MAX || cap < len) {
        return 0;
    }
    srp_put32(out + 0, p->t_ms);
    out[4] = p->pipe;
    out[5] = p->rpd;
    out[6] = p->len;
    if (p->len) {
        memcpy(out + SRP_NRF_PACKET_HDR, p->data, p->len);
    }
    return len;
}

bool srp_nrf_packet_get(const uint8_t *in, size_t len, srp_nrf_packet_t *p)
{
    if (len < SRP_NRF_PACKET_HDR) {
        return false;
    }
    p->t_ms = srp_get32(in + 0);
    p->pipe = in[4];
    p->rpd = in[5];
    p->len = in[6];
    if (p->len > SRP_NRF_PAYLOAD_MAX || len < SRP_NRF_PACKET_HDR + (size_t)p->len) {
        return false;
    }
    p->data = in + SRP_NRF_PACKET_HDR;
    return true;
}

size_t srp_nrf_carrier_put(uint8_t *out, size_t cap, const srp_nrf_carrier_t *r, const uint8_t *hits)
{
    size_t len = SRP_NRF_CARRIER_HDR + (size_t)r->n;
    if (r->n > SRP_NRF_CARRIER_MAX || cap < len) {
        return 0;
    }
    srp_put32(out + 0, r->t_ms);
    out[4] = r->channel;
    out[5] = r->samples;
    srp_put16(out + 6, r->n);
    if (r->n) {
        memcpy(out + SRP_NRF_CARRIER_HDR, hits, r->n);
    }
    return len;
}

bool srp_nrf_carrier_get(const uint8_t *in, size_t len, srp_nrf_carrier_t *r)
{
    if (len < SRP_NRF_CARRIER_HDR) {
        return false;
    }
    r->t_ms = srp_get32(in + 0);
    r->channel = in[4];
    r->samples = in[5];
    r->n = srp_get16(in + 6);
    if (r->n > SRP_NRF_CARRIER_MAX || len < SRP_NRF_CARRIER_HDR + (size_t)r->n) {
        return false;
    }
    r->hits = in + SRP_NRF_CARRIER_HDR;
    return true;
}

size_t srp_nrf_tx_put(uint8_t *out, size_t cap, const srp_nrf_tx_t *t)
{
    size_t len = SRP_NRF_TX_HDR + (size_t)t->len;
    if (t->len > SRP_NRF_PAYLOAD_MAX || cap < len) {
        return 0;
    }
    srp_put16(out + 0, t->repeat);
    srp_put16(out + 2, t->gap_ms);
    out[4] = t->flags;
    out[5] = t->len;
    if (t->len) {
        memcpy(out + SRP_NRF_TX_HDR, t->data, t->len);
    }
    return len;
}

bool srp_nrf_tx_get(const uint8_t *in, size_t len, srp_nrf_tx_t *t)
{
    if (len < SRP_NRF_TX_HDR) {
        return false;
    }
    t->repeat = srp_get16(in + 0);
    t->gap_ms = srp_get16(in + 2);
    t->flags = in[4];
    t->len = in[5];
    if (t->len > SRP_NRF_PAYLOAD_MAX || len < SRP_NRF_TX_HDR + (size_t)t->len) {
        return false;
    }
    t->data = in + SRP_NRF_TX_HDR;
    return true;
}

/* ---------- ranges ---------- */

const char *srp_nrf_cfg_check(const srp_nrf_cfg_t *c)
{
    if (c->channel > SRP_NRF_CH_MAX) {
        return "channel out of range (0 to 125)";
    }
    if (c->rate > SRP_NRF_250K) {
        return "unknown data rate";
    }
    if (c->tx_dbm != -18 && c->tx_dbm != -12 && c->tx_dbm != -6 && c->tx_dbm != 0) {
        return "power must be -18, -12, -6 or 0 dBm";
    }
    if (c->addr_width < 3 || c->addr_width > 5) {
        return "address width must be 3 to 5 bytes";
    }
    if (c->crc > 2) {
        return "CRC must be 0, 1 or 2 bytes";
    }
    if (c->payload_len > SRP_NRF_PAYLOAD_MAX) {
        return "payload length out of range (0 to 32)";
    }
    if ((c->flags & SRP_NRF_F_AUTOACK) && c->crc == 0) {
        return "auto-acknowledge needs a CRC";
    }
    if (c->retries > 15) {
        return "retries out of range (0 to 15)";
    }
    if (c->retry_us < 250 || c->retry_us > 4000 || c->retry_us % 250 != 0) {
        return "retry wait must be 250 to 4000 us, by 250";
    }
    return NULL;
}

const char *srp_nrf_scan_check(const srp_nrf_scan_t *s)
{
    if (s->first > s->last || s->last > SRP_NRF_CH_MAX) {
        return "channels out of range (first <= last <= 125)";
    }
    if (s->samples == 0) {
        return "samples must be 1 to 255";
    }
    return NULL;
}

const char *srp_nrf_carrier_check(const srp_nrf_carrier_req_t *r)
{
    if (r->channel > SRP_NRF_CH_MAX) {
        return "channel out of range (0 to 125)";
    }
    if (r->interval_ms < 1 || r->interval_ms > 1000) {
        return "interval must be 1 to 1000 ms";
    }
    if (r->batch < 1 || r->batch > SRP_NRF_CARRIER_MAX) {
        return "batch must be 1 to 500";
    }
    if (r->samples == 0) {
        return "samples must be 1 to 255";
    }
    return NULL;
}

const char *srp_nrf_txreq_check(const srp_nrf_tx_t *t)
{
    if (t->len < 1 || t->len > SRP_NRF_PAYLOAD_MAX) {
        return "payload must be 1 to 32 bytes";
    }
    return NULL;
}

/* ---------- registers ---------- */

#define RF_DR_LOW  0x20u
#define RF_DR_HIGH 0x08u
#define FEATURE_EN_DPL     0x04u
#define FEATURE_EN_ACK_PAY 0x02u
#define FEATURE_EN_DYN_ACK 0x01u

const char *srp_nrf_build(const srp_nrf_cfg_t *c, bool rx, srp_nrf_regs_t *out)
{
    const char *why = srp_nrf_cfg_check(c);
    if (why) {
        return why;
    }
    memset(out, 0, sizeof(*out));
    bool pipe1 = (c->flags & SRP_NRF_F_PIPE1) != 0;
    bool dyn = srp_nrf_dynamic(c);

    out->config = (uint8_t)((c->crc ? SRP_NRF_CONFIG_EN_CRC : 0) | (c->crc == 2 ? SRP_NRF_CONFIG_CRCO : 0) |
                            SRP_NRF_CONFIG_PWR_UP | (rx ? SRP_NRF_CONFIG_PRIM_RX : 0));
    out->en_aa = (c->flags & SRP_NRF_F_AUTOACK) ? (pipe1 ? 0x03 : 0x01) : 0x00;
    out->en_rxaddr = pipe1 ? 0x03 : 0x01;              /* pipe 0 is always on: it takes the acknowledgement */
    out->setup_aw = (uint8_t)(c->addr_width - 2);
    out->setup_retr = (uint8_t)(((c->retry_us / 250 - 1) << 4) | c->retries);
    out->rf_ch = c->channel;
    uint8_t rate = c->rate == SRP_NRF_2M ? RF_DR_HIGH : c->rate == SRP_NRF_250K ? RF_DR_LOW : 0;
    uint8_t pwr = c->tx_dbm == -18 ? 0 : c->tx_dbm == -12 ? 1 : c->tx_dbm == -6 ? 2 : 3;
    out->rf_setup = (uint8_t)(rate | (pwr << 1));
    out->rx_pw_p0 = c->payload_len;
    out->rx_pw_p1 = c->payload_len;
    out->dynpd = dyn ? (pipe1 ? 0x03 : 0x01) : 0x00;
    out->feature = (uint8_t)((dyn ? FEATURE_EN_DPL : 0) | FEATURE_EN_DYN_ACK);
    out->addr_len = c->addr_width;
    memcpy(out->tx_addr, c->addr, 5);
    memcpy(out->rx_addr_p0, c->addr, 5);
    memcpy(out->rx_addr_p1, c->addr1, 5);
    return NULL;
}

const char *srp_nrf_build_link(const srp_nrf_cfg_t *c, srp_nrf_regs_t *out)
{
    srp_nrf_cfg_t l = *c;
    l.flags = (uint8_t)((l.flags | SRP_NRF_F_AUTOACK | SRP_NRF_F_DYNPD) & ~SRP_NRF_F_PIPE1);
    l.payload_len = 0;
    if (l.crc == 0) {
        return "the link needs a CRC";
    }
    /* nRF24L01+ datasheet 7.4.2: the wait must cover an acknowledgement with a 32-byte payload */
    if (l.retry_us < (l.rate == SRP_NRF_250K ? 1500 : 500)) {
        return l.rate == SRP_NRF_250K ? "link retry wait must be >= 1500 us at 250k" : "link retry wait must be >= 500 us";
    }
    const char *why = srp_nrf_build(&l, false, out);
    if (why) {
        return why;
    }
    out->feature |= FEATURE_EN_ACK_PAY;
    return NULL;
}

/* ---------- ESB link codecs ---------- */

size_t srp_nrf_link_put(uint8_t *out, size_t cap, const srp_nrf_link_t *l)
{
    if (cap < SRP_NRF_LINK_LEN) {
        return 0;
    }
    srp_put16(out, l->idle_ms);
    out[2] = l->resend;
    out[3] = l->poll_len;
    memcpy(out + 4, l->poll, 4);
    return SRP_NRF_LINK_LEN;
}

bool srp_nrf_link_get(const uint8_t *in, size_t len, srp_nrf_link_t *l)
{
    if (len < SRP_NRF_LINK_LEN) {
        return false;
    }
    l->idle_ms = srp_get16(in);
    l->resend = in[2];
    l->poll_len = in[3];
    memcpy(l->poll, in + 4, 4);
    return true;
}

const char *srp_nrf_link_check(const srp_nrf_link_t *l)
{
    if (l->idle_ms > 1000) {
        return "idle gap must be 0 to 1000 ms";
    }
    if (l->resend > 15) {
        return "resend must be 0 to 15";
    }
    if (l->poll_len < 1 || l->poll_len > 4) {
        return "poll packet must be 1 to 4 bytes";
    }
    return NULL;
}

size_t srp_nrf_link_ev_put(uint8_t *out, size_t cap, const srp_nrf_link_ev_t *ev)
{
    if (cap < SRP_NRF_LINK_EV_HDR) {
        return 0;
    }
    srp_put32(out, ev->t_ms);
    srp_put16(out + 4, ev->sent);
    srp_put16(out + 6, ev->acked);
    srp_put16(out + 8, ev->retries);
    srp_put16(out + 10, ev->lost);
    out[12] = ev->queue_free;
    out[13] = ev->n;
    out[14] = ev->flags;
    out[15] = 0;
    return SRP_NRF_LINK_EV_HDR;
}

bool srp_nrf_link_ev_get(const uint8_t *in, size_t len, srp_nrf_link_ev_t *ev)
{
    if (len < SRP_NRF_LINK_EV_HDR) {
        return false;
    }
    ev->t_ms = srp_get32(in);
    ev->sent = srp_get16(in + 4);
    ev->acked = srp_get16(in + 6);
    ev->retries = srp_get16(in + 8);
    ev->lost = srp_get16(in + 10);
    ev->queue_free = in[12];
    ev->n = in[13];
    ev->flags = in[14];
    ev->recs = in + SRP_NRF_LINK_EV_HDR;
    ev->recs_len = len - SRP_NRF_LINK_EV_HDR;
    /* the n records must fill the rest exactly */
    size_t off = 0;
    for (uint8_t i = 0; i < ev->n; i++) {
        if (off + 2 > ev->recs_len) {
            return false;
        }
        uint8_t l = ev->recs[off + 1];
        if (l < 1 || l > SRP_NRF_PAYLOAD_MAX || off + 2 + l > ev->recs_len) {
            return false;
        }
        off += 2u + l;
    }
    return off == ev->recs_len;
}

bool srp_nrf_link_rec_put(uint8_t *out, size_t cap, size_t *off, const srp_nrf_link_rec_t *r)
{
    if (r->len < 1 || r->len > SRP_NRF_PAYLOAD_MAX || *off + 2u + r->len > cap) {
        return false;
    }
    out[*off] = r->flags;
    out[*off + 1] = r->len;
    memcpy(out + *off + 2, r->data, r->len);
    *off += 2u + r->len;
    return true;
}

bool srp_nrf_link_rec_next(const srp_nrf_link_ev_t *ev, size_t *off, srp_nrf_link_rec_t *r)
{
    if (*off + 2 > ev->recs_len) {
        return false;
    }
    uint8_t l = ev->recs[*off + 1];
    if (l < 1 || l > SRP_NRF_PAYLOAD_MAX || *off + 2u + l > ev->recs_len) {
        return false;
    }
    r->flags = ev->recs[*off];
    r->len = l;
    r->data = ev->recs + *off + 2;
    *off += 2u + l;
    return true;
}

/* ---------- transmit rules ---------- */

const char *srp_nrf_tx_check(uint8_t region, const srp_nrf_cfg_t *c)
{
    const char *bad = srp_nrf_cfg_check(c);
    if (bad) {
        return bad;
    }
    if (region == SRP_REGION_LAB) {
        return NULL;
    }
    if (region != SRP_REGION_US_CA) {
        return "no radio region set";
    }
    if (c->rate == SRP_NRF_250K) {
        return "US/Canada: no transmit at 250 kbit/s";
    }
    if (c->rate == SRP_NRF_2M) {
        if (c->channel < SRP_NRF_USCA_2M_LO_CH || c->channel > SRP_NRF_USCA_2M_HI_CH) {
            return "US/Canada: 2 Mbit/s only on channels 6-70";
        }
    } else if (c->channel < SRP_NRF_USCA_1M_LO_CH || c->channel > SRP_NRF_USCA_1M_HI_CH) {
        return "US/Canada: 1 Mbit/s only on channels 4-76";
    }
    if (c->tx_dbm > SRP_NRF_USCA_MAX_DBM) {
        return "US/Canada: power is limited to -18 dBm";
    }
    return NULL;
}

const char *srp_nrf_rx_check(uint8_t region, const srp_nrf_cfg_t *c)
{
    if (c->flags & SRP_NRF_F_AUTOACK) {
        return srp_nrf_tx_check(region, c);
    }
    return srp_nrf_cfg_check(c);
}

bool srp_nrf_job_gated(uint8_t type, const srp_nrf_cfg_t *c)
{
    switch (type) {
    case SRP_T_NRF_TX:
    case SRP_T_NRF_CARRIER:
    case SRP_T_NRF_LINK:
        return true;
    case SRP_T_NRF_PACKETS:
        return (c->flags & SRP_NRF_F_AUTOACK) != 0;
    default:
        return false;
    }
}
