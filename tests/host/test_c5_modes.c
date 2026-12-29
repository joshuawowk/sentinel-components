/*
 * The C5 radio service's plug-in point (firmware/c5_radio/main/modes.c) with fake modes and
 * modules, driven through the service core (svc.c) by raw request frames.
 */
#include <string.h>
#include "modes.h"
#include "svc.h"
#include "t.h"

/* --- what the fakes record --- */
static char trail[256];
static int fail_start_wifi;
static void note(const char *s)
{
    strncat(trail, s, sizeof(trail) - strlen(trail) - 1);
}

#define T_WIFI_SCAN 0x20
#define T_CC1101_RSSI 0x50
#define T_NRF24_SCAN 0x58

static int h_wifi_scan(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s; (void)req; (void)cap;
    if (!c5r_mode_running(SRP_MODE_WIFI)) {
        return SRP_ERR_MODE;
    }
    rsp[0] = 3;
    *rsp_len = 1;
    return SRP_OK;
}

static void wifi_init(svc_t *s) { note("Wi"); svc_register(s, T_WIFI_SCAN, h_wifi_scan); }
static int wifi_start(svc_t *s)
{
    note("W+");
    if (fail_start_wifi) {
        svc_err_text(s, "no heap");
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}
static void wifi_stop(svc_t *s) { (void)s; note("W-"); }
static int zb_start(svc_t *s) { (void)s; note("Z+"); return SRP_OK; }
static void zb_stop(svc_t *s) { (void)s; note("Z-"); }

static const c5r_mode_t mode_wifi = {SRP_MODE_WIFI, SRP_CAP_WIFI, wifi_init, wifi_start, wifi_stop};
static const c5r_mode_t mode_zb = {SRP_MODE_802154, SRP_CAP_802154, NULL, zb_start, zb_stop};

static int h_rssi(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s; (void)req; (void)cap;
    rsp[0] = 0x9c;
    *rsp_len = 1;
    return SRP_OK;
}
static bool cc_probe(void) { note("Cp"); return true; }
static void cc_init(svc_t *s) { note("Ci"); svc_register(s, T_CC1101_RSSI, h_rssi); }
static bool nrf_probe(void) { note("Np"); return false; }
static void nrf_init(svc_t *s) { note("Ni"); svc_register(s, T_NRF24_SCAN, h_rssi); }

/* types at the top of the table (0x80-0xFF, e.g. FPV video's 0x80-0x8F) */
static int high_arg = -1;
static int h_high(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s; (void)cap;
    high_arg = req->len ? req->payload[0] : -1;
    rsp[0] = req->type;
    rsp[1] = req->len ? req->payload[0] : 0;
    *rsp_len = 2;
    return SRP_OK;
}

static const c5r_module_t mod_cc = {"cc1101", SRP_CAP_CC1101, cc_probe, cc_init};
static const c5r_module_t mod_nrf = {"nrf24", SRP_CAP_NRF24, nrf_probe, nrf_init};

const c5r_mode_t *const c5r_modes[] = {&mode_wifi, &mode_zb, NULL};
const c5r_module_t *const c5r_modules[] = {&mod_cc, &mod_nrf, NULL};

/* --- the service core on a fake link --- */
static svc_t svc;
static uint8_t out[4096];
static size_t out_len;
static uint8_t seq;

static int pf_write(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    if (out_len + n <= sizeof(out)) {
        memcpy(out + out_len, d, n);
        out_len += n;
    }
    return (int)n;
}
static uint32_t pf_now(void *ctx) { (void)ctx; return 0; }
static int pf_set_mode(void *ctx, uint8_t mode) { (void)ctx; return c5r_set_mode(&svc, mode); }

typedef struct {
    int got;
    uint8_t flags, payload[64];
    size_t len;
} reply_t;

static void on_reply(void *ctx, const srp_frame_t *f)
{
    reply_t *r = ctx;
    r->got++;
    r->flags = f->flags;
    r->len = f->len < sizeof(r->payload) ? f->len : sizeof(r->payload);
    memcpy(r->payload, f->payload, r->len);
}

/* Send one request; returns SRP_OK or the error code, with the reply's first byte in *b0. */
static int call(uint8_t type, const uint8_t *req, size_t len, int *b0)
{
    uint8_t frame[64];
    size_t n = srp_encode(frame, sizeof(frame), 0, type, ++seq, req, len);
    out_len = 0;
    svc_input(&svc, frame, n);
    srp_parser_t p;
    reply_t r = {0};
    srp_parser_init(&p);
    srp_parser_feed(&p, out, out_len, on_reply, &r);
    if (r.got != 1 || !(r.flags & SRP_F_REPLY)) {
        return -100;
    }
    if (b0) {
        *b0 = r.len ? r.payload[0] : -1;
    }
    return (r.flags & SRP_F_ERROR) ? (r.len ? r.payload[0] : -101) : SRP_OK;
}

static int set_mode(uint8_t mode, int *now)
{
    return call(SRP_T_SET_MODE, &mode, 1, now);
}

int main(void)
{
    svc_platform_t pf = {.write = pf_write, .now_ms = pf_now, .set_mode = pf_set_mode};
    svc_init(&svc, &pf);
    svc.pf.caps = c5r_modes_init(&svc);

    /* every mode's init runs; modules are probed and only the one that answered is set up */
    CHECK(strcmp(trail, "WiCpCiNp") == 0);
    CHECK(svc.pf.caps == (SRP_CAP_WIFI | SRP_CAP_802154 | SRP_CAP_CC1101));

    int b = -1;
    /* a module works in any mode; an absent module's types are unknown */
    CHECK(call(T_CC1101_RSSI, NULL, 0, &b) == SRP_OK && b == 0x9c);
    CHECK(call(T_NRF24_SCAN, NULL, 0, NULL) == SRP_ERR_UNKNOWN);

    /* a mode's message before the mode runs */
    CHECK(call(T_WIFI_SCAN, NULL, 0, NULL) == SRP_ERR_MODE);

    trail[0] = '\0';
    CHECK(set_mode(SRP_MODE_WIFI, &b) == SRP_OK && b == SRP_MODE_WIFI);
    CHECK(c5r_mode_running(SRP_MODE_WIFI) && !c5r_mode_running(SRP_MODE_802154));
    CHECK(call(T_WIFI_SCAN, NULL, 0, &b) == SRP_OK && b == 3);

    /* switching stops the running mode first */
    CHECK(set_mode(SRP_MODE_802154, &b) == SRP_OK && b == SRP_MODE_802154);
    CHECK(strcmp(trail, "W+W-Z+") == 0);
    CHECK(call(T_WIFI_SCAN, NULL, 0, NULL) == SRP_ERR_MODE);

    /* a mode this firmware lacks: the C5 ends up idle, as after any error */
    trail[0] = '\0';
    CHECK(set_mode(SRP_MODE_BLE, NULL) == SRP_ERR_UNSUPPORTED);
    CHECK(strcmp(trail, "Z-") == 0);
    CHECK(svc.mode == SRP_MODE_IDLE && !c5r_mode_running(SRP_MODE_802154));

    /* a start that fails leaves the C5 idle too */
    CHECK(set_mode(SRP_MODE_802154, NULL) == SRP_OK);
    trail[0] = '\0';
    fail_start_wifi = 1;
    CHECK(set_mode(SRP_MODE_WIFI, NULL) == SRP_ERR_INTERNAL);
    CHECK(strcmp(trail, "Z-W+") == 0);
    CHECK(svc.mode == SRP_MODE_IDLE && !c5r_mode_running(SRP_MODE_WIFI) && !c5r_mode_running(SRP_MODE_802154));

    /* idle stops nothing when nothing runs; idle stops the running mode */
    trail[0] = '\0';
    fail_start_wifi = 0;
    CHECK(set_mode(SRP_MODE_IDLE, &b) == SRP_OK && b == SRP_MODE_IDLE && trail[0] == '\0');
    CHECK(set_mode(SRP_MODE_WIFI, NULL) == SRP_OK);
    CHECK(set_mode(SRP_MODE_IDLE, &b) == SRP_OK && b == SRP_MODE_IDLE);
    CHECK(strcmp(trail, "W+W-") == 0 && !c5r_mode_running(SRP_MODE_WIFI));

    /* the handler table covers every type: 0x80 and 0xFF register and dispatch, with the
     * request's payload; a high type nobody registered is unknown */
    CHECK(call(0x80, NULL, 0, NULL) == SRP_ERR_UNKNOWN && call(0xFF, NULL, 0, NULL) == SRP_ERR_UNKNOWN);
    svc_register(&svc, 0x80, h_high);
    svc_register(&svc, 0xFF, h_high);
    const uint8_t arg = 0x5A;
    CHECK(call(0x80, &arg, 1, &b) == SRP_OK && b == 0x80 && high_arg == 0x5A);
    high_arg = -1;
    CHECK(call(0xFF, &arg, 1, &b) == SRP_OK && b == 0xFF && high_arg == 0x5A);
    CHECK(call(0x90, NULL, 0, NULL) == SRP_ERR_UNKNOWN);
    CHECK(call(0x7F, NULL, 0, NULL) == SRP_ERR_UNKNOWN);
    CHECK(sizeof(svc.handlers) / sizeof(svc.handlers[0]) == 0x100);

    return DONE();
}
