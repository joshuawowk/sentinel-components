/* sapp_radio: the nRF24 module's typed calls and console command (sapp_radio_nrf24.h). */
#include <stdlib.h>
#include <string.h>
#include "sapp_console.h"
#include "sapp_radio.h"
#include "sapp_radio_nrf24.h"
#include "radio_priv.h"
#include "radio_txlog.h"

#define TIMEOUT_MS 500

/* The settings in use after this app's last config on this connect, for the transmit log. */
static srp_nrf_cfg_t s_cfg;
static uint32_t s_cfg_gen;          /* the connect it was given on (radio_link_gen); 0: none */

static bool have_cfg(void)
{
    return s_cfg_gen && s_cfg_gen == radio_link_gen();     /* a reconnect: the C5 may have restarted */
}

bool radio_nrf_present(void)
{
    srp_hello_t h;
    return radio_info(&h) && (h.caps & SRP_CAP_NRF24);
}

int radio_nrf_info(srp_nrf_info_t *out)
{
    uint8_t rsp[SRP_NRF_INFO_LEN + 16];
    size_t n = 0;
    int rc = radio_call(SRP_T_NRF_INFO, NULL, 0, rsp, sizeof(rsp), &n, TIMEOUT_MS);
    if (rc == SRP_OK && !srp_nrf_info_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_nrf_config(const srp_nrf_cfg_t *cfg, srp_nrf_cfg_t *actual)
{
    uint8_t req[SRP_NRF_CFG_LEN], rsp[SRP_NRF_CFG_LEN + 16];
    size_t n = 0;
    srp_nrf_cfg_put(req, sizeof(req), cfg);
    uint32_t gen = radio_link_gen();
    int rc = radio_call(SRP_T_NRF_CONFIG, req, sizeof(req), rsp, sizeof(rsp), &n, TIMEOUT_MS);
    srp_nrf_cfg_t got;
    bool ok = rc == SRP_OK && srp_nrf_cfg_get(rsp, n, &got);
    if (ok) {
        s_cfg = got;
        s_cfg_gen = radio_link_gen() == gen ? gen : 0;
    }
    if (rc == SRP_OK && actual) {
        if (ok) {
            *actual = got;
        } else {
            rc = SRP_E_REPLY;
        }
    }
    return rc;
}

int radio_nrf_scan(const srp_nrf_scan_t *scan)
{
    uint8_t req[SRP_NRF_SCAN_LEN];
    srp_nrf_scan_put(req, sizeof(req), scan);
    return radio_call(SRP_T_NRF_SCAN, req, sizeof(req), NULL, 0, NULL, TIMEOUT_MS);
}

int radio_nrf_packets(bool on)
{
    uint8_t req = on ? 1 : 0;
    return radio_call(SRP_T_NRF_PACKETS, &req, 1, NULL, 0, NULL, TIMEOUT_MS);
}

int radio_nrf_carrier(const srp_nrf_carrier_req_t *r)
{
    uint8_t req[SRP_NRF_CARRIER_REQ_LEN];
    srp_nrf_carrier_req_put(req, sizeof(req), r);
    return radio_call(SRP_T_NRF_CARRIER, req, sizeof(req), NULL, 0, NULL, TIMEOUT_MS);
}

int radio_nrf_tx(const uint8_t *data, uint8_t len, uint16_t repeat, uint16_t gap_ms, uint8_t flags)
{
    uint8_t req[SRP_NRF_TX_HDR + SRP_NRF_PAYLOAD_MAX];
    srp_nrf_tx_t t = {repeat, gap_ms, flags, len, data};
    size_t n = srp_nrf_tx_put(req, sizeof(req), &t);
    if (n == 0) {
        return SRP_E_TOO_BIG;
    }
    int rc = radio_call(SRP_T_NRF_TX, req, n, NULL, 0, NULL, TIMEOUT_MS);
    if (rc == SRP_OK) {
        uint32_t freq = 0;
        srp_nrf_info_t i;
        bool known = have_cfg();
        if (known) {
            freq = (2400u + s_cfg.channel) * 1000000u;
        } else if (radio_nrf_info(&i) == SRP_OK) {
            freq = (2400u + i.rf_ch) * 1000000u;    /* not configured since this connect */
        }
        uint32_t packets = repeat ? repeat : 1;
        txlog_note("nrf24", freq, known ? s_cfg.tx_dbm : TXLOG_DBM_UNKNOWN, radio_region(), packets,
                   packets * len);
    }
    return rc;
}

int radio_nrf_stop(void)
{
    return radio_call(SRP_T_NRF_STOP, NULL, 0, NULL, 0, NULL, TIMEOUT_MS);
}

/* The link transmits until stopped; the transmit log gets one entry when it starts (the
 * packets are counted by the C5, not here). */
int radio_nrf_link_start(const srp_nrf_link_t *l)
{
    uint8_t req[1 + SRP_NRF_LINK_LEN];
    req[0] = SRP_NRF_LINK_START;
    srp_nrf_link_put(req + 1, sizeof(req) - 1, l);
    int rc = radio_call(SRP_T_NRF_LINK, req, sizeof(req), NULL, 0, NULL, TIMEOUT_MS);
    if (rc == SRP_OK) {
        bool known = have_cfg();
        uint32_t freq = known ? (2400u + s_cfg.channel) * 1000000u : 0;
        txlog_note("nrf24", freq, known ? s_cfg.tx_dbm : TXLOG_DBM_UNKNOWN, radio_region(), 1, l->poll_len);
    }
    return rc;
}

int radio_nrf_link_send(const uint8_t *data, uint8_t len, uint8_t *free_slots)
{
    if (len < 1 || len > SRP_NRF_PAYLOAD_MAX) {
        return SRP_E_TOO_BIG;
    }
    uint8_t req[2 + SRP_NRF_PAYLOAD_MAX], rsp[8];
    req[0] = SRP_NRF_LINK_SEND;
    req[1] = len;
    memcpy(req + 2, data, len);
    size_t n = 0;
    int rc = radio_call(SRP_T_NRF_LINK, req, 2u + len, rsp, sizeof(rsp), &n, TIMEOUT_MS);
    if (rc == SRP_OK && free_slots) {
        *free_slots = n >= 1 ? rsp[0] : 0;
    }
    return rc;
}

int radio_nrf_link_stop(void)
{
    uint8_t req = SRP_NRF_LINK_STOP;
    return radio_call(SRP_T_NRF_LINK, &req, 1, NULL, 0, NULL, TIMEOUT_MS);
}

/* --- console: requests only; the data goes to the app's event callback --- */

static void report(const char *what, int rc)
{
    if (rc == SRP_OK) {
        console_ok("nrf24 %s", what);
    } else {
        const char *t = radio_err_text();
        console_err("nrf24 %s: %s%s%s", what, srp_err_str(rc), *t ? ": " : "", t);
    }
}

static void cmd_nrf24(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "info";
    if (strcmp(sub, "info") == 0) {
        srp_nrf_info_t i;
        int rc = radio_nrf_info(&i);
        if (rc == SRP_OK) {
            console_line("nRF24%s status 0x%02x, job 0x%02x, channel %u, RF_SETUP 0x%02x, CONFIG 0x%02x",
                         i.plus ? "L01+" : "", i.status, i.job, i.rf_ch, i.rf_setup, i.config);
            console_line("%u packets, %u sent, %u failed", (unsigned)i.packets, (unsigned)i.tx_ok,
                         (unsigned)i.tx_fail);
        }
        report("info", rc);
    } else if (strcmp(sub, "stop") == 0) {
        report("stop", radio_nrf_stop());
    } else if (strcmp(sub, "scan") == 0) {
        srp_nrf_scan_t sc = {0, SRP_NRF_CH_MAX, 0, 20, 0};
        if (argc >= 4) {
            sc.first = (uint8_t)atoi(argv[2]);
            sc.last = (uint8_t)atoi(argv[3]);
        }
        report("scan", radio_nrf_scan(&sc));
    } else if (strcmp(sub, "carrier") == 0 && argc >= 3) {
        srp_nrf_carrier_req_t r = {(uint8_t)atoi(argv[2]), 20, 50, 50};
        report("carrier", radio_nrf_carrier(&r));
    } else if (strcmp(sub, "packets") == 0) {
        report("packets", radio_nrf_packets(argc < 3 || strcmp(argv[2], "off") != 0));
    } else if (strcmp(sub, "link") == 0 && argc >= 3 && strcmp(argv[2], "start") == 0) {
        /* nrf24 link start [idle_ms]: polls with 0xFF (a CRTP null packet) */
        srp_nrf_link_t l = {argc >= 4 ? (uint16_t)atoi(argv[3]) : 5, 2, 1, {0xFF}};
        report("link start", radio_nrf_link_start(&l));
    } else if (strcmp(sub, "link") == 0 && argc >= 3 && strcmp(argv[2], "stop") == 0) {
        report("link stop", radio_nrf_link_stop());
    } else if (strcmp(sub, "link") == 0 && argc >= 4 && strcmp(argv[2], "send") == 0) {
        /* nrf24 link send <hex bytes>, e.g. "nrf24 link send FC534E544C" */
        uint8_t pkt[SRP_NRF_PAYLOAD_MAX];
        size_t n = 0;
        const char *h = argv[3];
        while (h[0] && h[1] && n < sizeof(pkt)) {
            char b[3] = {h[0], h[1], 0};
            pkt[n++] = (uint8_t)strtoul(b, NULL, 16);
            h += 2;
        }
        uint8_t free_slots = 0;
        int rc = n ? radio_nrf_link_send(pkt, (uint8_t)n, &free_slots) : SRP_ERR_BAD_PAYLOAD;
        if (rc == SRP_OK) {
            console_line("queued %u bytes, %u slots free", (unsigned)n, (unsigned)free_slots);
        }
        report("link send", rc);
    } else {
        console_err("nrf24 [info | stop | scan [first last] | carrier <channel> | packets [off] | "
                    "link start [idle_ms] | link stop | link send <hex>]");
    }
}

void radio_nrf_console(void)
{
    console_register("nrf24", "nRF24 module on the C5: info, stop, scan, carrier, packets, link", cmd_nrf24);
}
