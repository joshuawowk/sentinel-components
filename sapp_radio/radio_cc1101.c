/* sapp_radio: the CC1101 module's typed calls and console command (sapp_radio_cc1101.h). */
#include <stdlib.h>
#include <string.h>
#include "sapp_console.h"
#include "sapp_radio.h"
#include "sapp_radio_cc1101.h"
#include "radio_priv.h"
#include "radio_txlog.h"

#define TIMEOUT_MS 500

/* The settings in use after this app's last config on this connect, for the transmit log. */
static srp_cc_cfg_t s_cfg;
static uint32_t s_cfg_gen;          /* the connect it was given on (radio_link_gen); 0: none */

static bool have_cfg(void)
{
    return s_cfg_gen && s_cfg_gen == radio_link_gen();     /* a reconnect: the C5 may have restarted */
}

bool radio_cc_present(void)
{
    srp_hello_t h;
    return radio_info(&h) && (h.caps & SRP_CAP_CC1101);
}

int radio_cc_info(srp_cc_info_t *out)
{
    uint8_t rsp[SRP_CC_INFO_LEN + 16];
    size_t n = 0;
    int rc = radio_call(SRP_T_CC_INFO, NULL, 0, rsp, sizeof(rsp), &n, TIMEOUT_MS);
    if (rc == SRP_OK && !srp_cc_info_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_cc_config(const srp_cc_cfg_t *cfg, srp_cc_cfg_t *actual)
{
    uint8_t req[SRP_CC_CFG_LEN], rsp[SRP_CC_CFG_LEN + 16];
    size_t n = 0;
    srp_cc_cfg_put(req, sizeof(req), cfg);
    uint32_t gen = radio_link_gen();
    int rc = radio_call(SRP_T_CC_CONFIG, req, sizeof(req), rsp, sizeof(rsp), &n, TIMEOUT_MS);
    srp_cc_cfg_t got;
    bool ok = rc == SRP_OK && srp_cc_cfg_get(rsp, n, &got);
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

int radio_cc_sweep(const srp_cc_sweep_t *sweep)
{
    uint8_t req[SRP_CC_SWEEP_LEN];
    srp_cc_sweep_put(req, sizeof(req), sweep);
    return radio_call(SRP_T_CC_SWEEP, req, sizeof(req), NULL, 0, NULL, TIMEOUT_MS);
}

int radio_cc_packets(bool on)
{
    uint8_t req = on ? 1 : 0;
    return radio_call(SRP_T_CC_PACKETS, &req, 1, NULL, 0, NULL, TIMEOUT_MS);
}

int radio_cc_pulses(const srp_cc_pulses_req_t *r)
{
    uint8_t req[SRP_CC_PULSES_REQ_LEN];
    srp_cc_pulses_req_put(req, sizeof(req), r);
    return radio_call(SRP_T_CC_PULSES, req, sizeof(req), NULL, 0, NULL, TIMEOUT_MS);
}

int radio_cc_rssi(const srp_cc_rssi_req_t *r)
{
    uint8_t req[SRP_CC_RSSI_REQ_LEN];
    srp_cc_rssi_req_put(req, sizeof(req), r);
    return radio_call(SRP_T_CC_RSSI, req, sizeof(req), NULL, 0, NULL, TIMEOUT_MS);
}

int radio_cc_tx(const uint8_t *data, uint16_t len, uint16_t repeat, uint16_t gap_ms)
{
    static uint8_t req[SRP_CC_TX_HDR + SRP_CC_PKT_MAX];
    srp_cc_tx_t t = {repeat, gap_ms, len, data};
    size_t n = srp_cc_tx_put(req, sizeof(req), &t);
    if (n == 0) {
        return SRP_E_TOO_BIG;
    }
    int rc = radio_call(SRP_T_CC_TX, req, n, NULL, 0, NULL, TIMEOUT_MS);
    if (rc == SRP_OK) {
        bool known = have_cfg();
        uint32_t freq = known ? s_cfg.freq_hz : 0;
        int16_t dbm = !known ? TXLOG_DBM_UNKNOWN : s_cfg.tx_dbm == SRP_CC_TX_MIN ? TXLOG_DBM_MIN : s_cfg.tx_dbm;
        srp_cc_info_t i;
        if (!known && radio_cc_info(&i) == SRP_OK) {
            freq = i.freq_hz;           /* not configured since this connect: the power is not known */
        }
        uint32_t packets = repeat ? repeat : 1;
        txlog_note("cc1101", freq, dbm, radio_region(), packets, packets * len);
    }
    return rc;
}

int radio_cc_stop(void)
{
    return radio_call(SRP_T_CC_STOP, NULL, 0, NULL, 0, NULL, TIMEOUT_MS);
}

/* --- console: requests only; the data goes to the app's event callback --- */

static void report(const char *what, int rc)
{
    if (rc == SRP_OK) {
        console_ok("cc1101 %s", what);
    } else {
        const char *t = radio_err_text();
        console_err("cc1101 %s: %s%s%s", what, srp_err_str(rc), *t ? ": " : "", t);
    }
}

static uint32_t hz(const char *s)
{
    return (uint32_t)strtod(s, NULL);
}

static void cmd_cc1101(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "info";
    if (strcmp(sub, "info") == 0) {
        srp_cc_info_t i;
        int rc = radio_cc_info(&i);
        if (rc == SRP_OK) {
            console_line("CC1101 partnum 0x%02x version 0x%02x, job 0x%02x, state %u, %u Hz",
                         i.partnum, i.version, i.job, i.marcstate, (unsigned)i.freq_hz);
            console_line("rated %u-%u Hz; %u packets, %u bursts, %u sent", (unsigned)i.rated_lo_hz,
                         (unsigned)i.rated_hi_hz, (unsigned)i.packets, (unsigned)i.bursts, (unsigned)i.tx_count);
        }
        report("info", rc);
    } else if (strcmp(sub, "stop") == 0) {
        report("stop", radio_cc_stop());
    } else if (strcmp(sub, "sweep") == 0 && argc >= 5) {
        srp_cc_sweep_t sw = {hz(argv[2]), hz(argv[3]), (uint16_t)atoi(argv[4]), 0, 58000, 1};
        report("sweep", radio_cc_sweep(&sw));
    } else if (strcmp(sub, "rssi") == 0 && argc >= 3) {
        srp_cc_rssi_req_t r = {hz(argv[2]), 0, 50, 10};
        report("rssi", radio_cc_rssi(&r));
    } else if (strcmp(sub, "pulses") == 0 && argc >= 3) {
        srp_cc_pulses_req_t r = {.freq_hz = hz(argv[2]), .rxbw_hz = 270000};
        report("pulses", radio_cc_pulses(&r));
    } else if (strcmp(sub, "packets") == 0) {
        report("packets", radio_cc_packets(argc < 3 || strcmp(argv[2], "off") != 0));
    } else {
        console_err("cc1101 [info | stop | sweep <start Hz> <step Hz> <count> | rssi <Hz> | pulses <Hz> | packets [off]]");
    }
}

void radio_cc_console(void)
{
    console_register("cc1101", "CC1101 module on the C5: info, stop, sweep, rssi, pulses, packets", cmd_cc1101);
}
