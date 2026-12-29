/*
 * The C5's GATT discovery (firmware/c5_radio/main/mode_ble.c, included) over a fake NimBLE that
 * walks a made-up peripheral: the order of the events srp_ble.h gives (issue 173), a client that
 * goes by that order and one that goes by handles finding the same characteristics, and
 * peripherals with more attributes than one discovery reports.
 */
#include <string.h>
#include "t.h"
#include "../../firmware/c5_radio/main/mode_ble.c"

/* ---------------------------------------------------------------- the peripheral */

#define MAX_SVC 120
typedef struct {
    uint16_t uuid, chrs, dscs;      /* dscs: descriptors of each characteristic */
} fake_svc_t;
static fake_svc_t s_dev[MAX_SVC];
static int s_ndev;

/* Handles are given out in order: the service, then for each characteristic its declaration, its
 * value and its descriptors. */
static uint16_t svc_first(int i)
{
    uint16_t h = 1;
    for (int k = 0; k < i; k++) {
        h = (uint16_t)(h + 1 + s_dev[k].chrs * (2 + s_dev[k].dscs));
    }
    return h;
}
static uint16_t svc_last(int i) { return (uint16_t)(svc_first(i + 1) - 1); }
static uint16_t chr_uuid(int svc, int c) { return (uint16_t)(0x4000 + svc * 0x40 + c); }
static ble_uuid_any_t uuid16(uint16_t v)
{
    ble_uuid_any_t u = {0};
    u.u16.u.type = BLE_UUID_TYPE_16;
    u.u16.value = v;
    return u;
}

/* ---------------------------------------------------------------- the fake NimBLE: one procedure at a time, run by pump() */

static struct {
    int what;               /* 0 none, 1 services, 2 characteristics, 3 descriptors */
    uint16_t start, end;
    void *cb;
} s_proc;
static uint16_t s_chrs_fail;    /* the ATT error the characteristics of a service end in */

static int begin(int what, uint16_t start, uint16_t end, void *cb)
{
    CHECK(s_proc.what == 0);
    s_proc.what = what;
    s_proc.start = start;
    s_proc.end = end;
    s_proc.cb = cb;
    return 0;
}
int ble_gattc_disc_all_svcs(uint16_t c, ble_gatt_disc_svc_fn *cb, void *a) { (void)c; (void)a; return begin(1, 1, 0xffff, (void *)cb); }
int ble_gattc_disc_all_chrs(uint16_t c, uint16_t s, uint16_t e, ble_gatt_chr_fn *cb, void *a) { (void)c; (void)a; return begin(2, s, e, (void *)cb); }
int ble_gattc_disc_all_dscs(uint16_t c, uint16_t s, uint16_t e, ble_gatt_dsc_fn *cb, void *a) { (void)c; (void)a; return begin(3, s, e, (void *)cb); }

static void pump(void)
{
    static const struct ble_gatt_error ok = {0}, done = {.status = BLE_HS_EDONE};
    while (s_proc.what) {
        const int what = s_proc.what;
        const uint16_t start = s_proc.start, end = s_proc.end;
        void *cb = s_proc.cb;
        s_proc.what = 0;
        bool stop = false;
        for (int i = 0; i < s_ndev && !stop; i++) {
            const uint16_t first = svc_first(i);
            if (what == 1) {
                struct ble_gatt_svc sv = {.start_handle = first, .end_handle = svc_last(i), .uuid = uuid16(s_dev[i].uuid)};
                stop = ((ble_gatt_disc_svc_fn *)cb)(1, &ok, &sv, NULL) != 0;
            }
            for (int c = 0; c < s_dev[i].chrs && !stop && what > 1; c++) {
                const uint16_t def = (uint16_t)(first + 1 + c * (2 + s_dev[i].dscs));
                if (what == 2 && def >= start && def <= end) {
                    struct ble_gatt_chr ch = {.def_handle = def, .val_handle = (uint16_t)(def + 1), .properties = 0x12,
                                              .uuid = uuid16(chr_uuid(i, c))};
                    stop = ((ble_gatt_chr_fn *)cb)(1, &ok, &ch, NULL) != 0;
                }
                for (int d = 0; d < s_dev[i].dscs && !stop && what == 3; d++) {
                    struct ble_gatt_dsc ds = {.handle = (uint16_t)(def + 2 + d), .uuid = uuid16(0x2902)};
                    if (ds.handle > start && ds.handle <= end) {
                        stop = ((ble_gatt_dsc_fn *)cb)(1, &ok, start, &ds, NULL) != 0;
                    }
                }
            }
        }
        if (stop) {
            continue;       /* the callback ended the procedure: no "done" */
        }
        const struct ble_gatt_error fail = {.status = (uint16_t)(BLE_HS_ERR_ATT_BASE + s_chrs_fail)};
        if (what == 1) {
            ((ble_gatt_disc_svc_fn *)cb)(1, &done, NULL, NULL);
        } else if (what == 2) {
            ((ble_gatt_chr_fn *)cb)(1, s_chrs_fail ? &fail : &done, NULL, NULL);
        } else {
            ((ble_gatt_dsc_fn *)cb)(1, &done, start, NULL, NULL);
        }
    }
}

/* ---------------------------------------------------------------- the events the C5 sends */

static srp_ble_attr_t s_ev[200];
static int s_nev, s_ndone;
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t w)
{
    (void)q; (void)w;
    const ev_item_t *it = item;
    srp_ble_attr_t a;
    CHECK(it->type == SRP_T_BLE_DISCOVER && srp_ble_attr_get(it->data, it->len, &a));
    CHECK(s_ndone == 0);            /* nothing after "done" */
    s_ndone += a.kind == SRP_BLE_ATTR_DONE;
    if (s_nev < 200) {
        s_ev[s_nev++] = a;
    }
    return pdTRUE;
}

/* The rest of what mode_ble.c calls: not reached by a discovery. */
struct ble_hs_cfg ble_hs_cfg;
bool c5r_mode_running(uint8_t m) { return m == SRP_MODE_BLE; }
void svc_err_text(svc_t *s, const char *t) { (void)s; (void)t; }
int svc_event(svc_t *s, uint8_t t, const void *p, size_t n) { (void)s; (void)t; (void)p; (void)n; return 0; }
void svc_register(svc_t *s, uint8_t t, svc_handler_t h) { (void)s; (void)t; (void)h; }
int64_t esp_timer_get_time(void) { return 0; }
const char *esp_err_to_name(esp_err_t e) { (void)e; return ""; }
size_t heap_caps_get_free_size(uint32_t c) { (void)c; return 0; }
esp_err_t esp_ble_tx_power_set(int t, esp_power_level_t l) { (void)t; (void)l; return 0; }
QueueHandle_t xQueueCreate(UBaseType_t l, UBaseType_t i) { (void)l; (void)i; return NULL; }
void vQueueDelete(QueueHandle_t q) { (void)q; }
BaseType_t xQueueReceive(QueueHandle_t q, void *i, TickType_t w) { (void)q; (void)i; (void)w; return pdFALSE; }
BaseType_t xTaskCreate(void (*f)(void *), const char *n, uint32_t s, void *a, UBaseType_t p, void *h)
{
    (void)f; (void)n; (void)s; (void)a; (void)p; (void)h;
    return pdFALSE;
}
void vTaskDelete(void *h) { (void)h; }
int ble_hs_mbuf_to_flat(const struct os_mbuf *o, void *f, uint16_t m, uint16_t *n) { (void)o; (void)f; (void)m; *n = 0; return 0; }
struct os_mbuf *ble_hs_mbuf_from_flat(const void *b, uint16_t n) { (void)b; (void)n; return NULL; }
int ble_gap_disc(uint8_t o, int32_t ms, const struct ble_gap_disc_params *p, ble_gap_event_fn *cb, void *a)
{
    (void)o; (void)ms; (void)p; (void)cb; (void)a;
    return 0;
}
int ble_gap_disc_cancel(void) { return 0; }
int ble_gap_connect(uint8_t o, const ble_addr_t *p, int32_t ms, const void *pr, ble_gap_event_fn *cb, void *a)
{
    (void)o; (void)p; (void)ms; (void)pr; (void)cb; (void)a;
    return 0;
}
int ble_gap_conn_cancel(void) { return 0; }
int ble_gap_terminate(uint16_t c, uint8_t r) { (void)c; (void)r; return 0; }
int ble_gattc_exchange_mtu(uint16_t c, ble_gatt_mtu_fn *cb, void *a) { (void)c; (void)cb; (void)a; return 0; }
int ble_gattc_read_long(uint16_t c, uint16_t h, uint16_t o, ble_gatt_attr_fn *cb, void *a) { (void)c; (void)h; (void)o; (void)cb; (void)a; return 0; }
int ble_gattc_write_flat(uint16_t c, uint16_t h, const void *d, uint16_t n, ble_gatt_attr_fn *cb, void *a)
{
    (void)c; (void)h; (void)d; (void)n; (void)cb; (void)a;
    return 0;
}
int ble_gattc_write_long(uint16_t c, uint16_t h, uint16_t o, struct os_mbuf *m, ble_gatt_attr_fn *cb, void *a)
{
    (void)c; (void)h; (void)o; (void)m; (void)cb; (void)a;
    return 0;
}
int ble_gattc_write_no_rsp_flat(uint16_t c, uint16_t h, const void *d, uint16_t n) { (void)c; (void)h; (void)d; (void)n; return 0; }
int ble_hs_util_ensure_addr(int r) { (void)r; return 0; }
int ble_hs_id_infer_auto(int p, uint8_t *t) { (void)p; *t = 0; return 0; }
int ble_hs_id_copy_addr(uint8_t t, uint8_t *a, int *n) { (void)t; (void)a; (void)n; return 0; }
int ble_att_set_preferred_mtu(uint16_t m) { (void)m; return 0; }
esp_err_t nimble_port_init(void) { return 0; }
esp_err_t nimble_port_deinit(void) { return 0; }
void nimble_port_run(void) { }
int nimble_port_stop(void) { return 0; }
void nimble_port_freertos_init(void (*f)(void *)) { (void)f; }
void nimble_port_freertos_deinit(void) { }

/* ---------------------------------------------------------------- the tests */

/* One BLE_DISCOVER request, answered to its end; the status of its "done". */
static uint8_t discover(void)
{
    static const srp_frame_t req = {.type = SRP_T_BLE_DISCOVER};
    size_t n = 1;
    s_nev = s_ndone = 0;
    CHECK(h_discover(NULL, &req, NULL, 0, &n) == SRP_OK && n == 0);
    CHECK(h_discover(NULL, &req, NULL, 0, &n) == SRP_ERR_BUSY);
    pump();
    CHECK(s_ndone == 1 && !s_disc_busy);
    CHECK(s_nev >= 1 && s_ev[s_nev - 1].kind == SRP_BLE_ATTR_DONE);
    return s_ev[--s_nev].status;
}

/* The service (its UUID) of the characteristic in event i: by the handle ranges, and as a client
 * does that takes the service that came last (IoT Setup up to v0.4.3). */
static uint16_t by_range(int i)
{
    for (int k = 0; k < s_nev; k++) {
        if (s_ev[k].kind == SRP_BLE_ATTR_SERVICE && s_ev[k].handle <= s_ev[i].handle && s_ev[i].handle <= s_ev[k].handle2) {
            return srp_get16(s_ev[k].uuid);
        }
    }
    return 0;
}
static uint16_t by_order(int i)
{
    while (i >= 0 && s_ev[i].kind != SRP_BLE_ATTR_SERVICE) {
        i--;
    }
    return i >= 0 ? srp_get16(s_ev[i].uuid) : 0;
}

/* Both kinds of client put every characteristic in its own service, and handles only go up. */
static int check_chrs(void)
{
    int n = 0;
    for (int i = 0; i < s_nev; i++) {
        CHECK(i == 0 || s_ev[i].handle > s_ev[i - 1].handle);
        if (s_ev[i].kind == SRP_BLE_ATTR_CHR) {
            const uint16_t want = s_dev[(srp_get16(s_ev[i].uuid) - 0x4000) / 0x40].uuid;
            CHECK(by_range(i) == want && by_order(i) == want);
            n++;
        }
    }
    return n;
}

static void device(int n, const fake_svc_t *d)
{
    memcpy(s_dev, d, (size_t)n * sizeof(*d));
    s_ndev = n;
}

static void test_order(void)
{
    static const fake_svc_t dev[] = {{0x1800, 2, 0}, {0x1801, 0, 0}, {0x180f, 1, 1}, {0x1234, 3, 2}};
    device(4, dev);
    CHECK(discover() == 0);
    /* S C C, S, S C D, S C D D C D D C D D */
    static const uint8_t kinds[] = {1, 2, 2, 1, 1, 2, 3, 1, 2, 3, 3, 2, 3, 3, 2, 3, 3};
    CHECK(s_nev == (int)sizeof(kinds));
    for (int i = 0; i < s_nev && i < (int)sizeof(kinds); i++) {
        CHECK(s_ev[i].kind == kinds[i]);
    }
    CHECK(check_chrs() == 6);
    CHECK(s_ev[0].handle == 1 && s_ev[0].handle2 == 5 && srp_get16(s_ev[0].uuid) == 0x1800);

    device(0, dev);
    CHECK(discover() == 0 && s_nev == 0);
}

static void test_full(void)
{
    /* Exactly as many attributes as one discovery reports, then one more. */
    fake_svc_t dev[MAX_SVC] = {{0x1800, 46, 1}, {0x1801, 1, 1}};      /* 1 + 92, 1 + 2 */
    device(2, dev);
    CHECK(discover() == 0 && s_nev == (int)SRP_BLE_DISC_MAX && check_chrs() == 47);
    dev[1].dscs = 2;
    device(2, dev);
    CHECK(discover() == SRP_BLE_STATUS_FULL && s_nev == (int)SRP_BLE_DISC_MAX && check_chrs() == 47);

    /* More characteristics in one service, and more services, than the tables hold. */
    dev[0] = (fake_svc_t){0x1800, 63, 0};
    dev[1] = (fake_svc_t){0x1801, 63, 0};
    device(2, dev);
    CHECK(discover() == SRP_BLE_STATUS_FULL && s_nev == (int)SRP_BLE_DISC_MAX && check_chrs() == 94);
    for (int i = 0; i < MAX_SVC; i++) {
        dev[i] = (fake_svc_t){(uint16_t)(0x2000 + i), 0, 0};
    }
    device(MAX_SVC, dev);
    CHECK(discover() == SRP_BLE_STATUS_FULL && s_nev == (int)SRP_BLE_DISC_MAX);
    dev[0].chrs = 1;                /* the first service is not the end of it */
    device(MAX_SVC, dev);
    CHECK(discover() == SRP_BLE_STATUS_FULL && s_nev == (int)SRP_BLE_DISC_MAX && check_chrs() == 1);
    device((int)SRP_BLE_DISC_MAX - 1, dev);
    CHECK(discover() == 0 && s_nev == (int)SRP_BLE_DISC_MAX);
}

static void test_error(void)
{
    static const fake_svc_t dev[] = {{0x1800, 2, 0}, {0x1801, 1, 0}};
    device(2, dev);
    s_chrs_fail = 0x0e;             /* the peripheral answers with an ATT error */
    CHECK(discover() == 0x0e);
    s_chrs_fail = 0;
    CHECK(discover() == 0 && check_chrs() == 3);
}

int main(void)
{
    static big_t big;
    static int queue;
    s_big = &big;
    s_qev = (QueueHandle_t)&queue;
    s_conn_state = CONN_UP;
    s_conn_handle = 1;
    test_order();
    test_full();
    test_error();
    return DONE();
}
