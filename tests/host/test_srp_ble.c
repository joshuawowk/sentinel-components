/* Sentinel radio protocol, BLE mode: payload codecs, the advertising-data and address helpers, and
 * the Tab5's typed calls (sapp_radio/radio_ble.c) against a fake radio_call(). */
#include <string.h>
#include "sapp_radio_ble.h"
#include "srp_ble.h"
#include "t.h"

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = 0;
    while (s[0] && s[1]) {
        unsigned v = 0;
        for (int i = 0; i < 2; i++) {
            char c = s[i];
            v = v * 16 + (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
        }
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static void test_sizes(void)
{
    CHECK(SRP_BLE_SCAN_LEN == 5 && SRP_BLE_CONNECT_LEN == 11 && SRP_BLE_CONN_LEN == 13 && SRP_BLE_ATTR_LEN == 24);
    CHECK(SRP_BLE_INFO_LEN == 27 && SRP_MESH_START_LEN == 3 && SRP_MESH_STARTED_LEN == 8);
    CHECK(SRP_MESH_UNPROV_LEN == 27 && SRP_MESH_PROV_LEN == 28 && SRP_MESH_PROV_EV_LEN == 20);
    CHECK(SRP_MESH_NODE_LEN == 24 && SRP_MESH_KEYS_LEN == 38);
    /* the hello capability bits of the BLE mode: the mesh bit is its own, next to the FPV bit */
    CHECK(SRP_CAP_BLE == (1u << 3) && SRP_CAP_BLE_MESH == (1u << 7) && SRP_CAP_MESH_MODELS == (1u << 13));
    CHECK((SRP_CAP_MESH_MODELS & (SRP_CAP_802154 | SRP_CAP_OT_RCP | SRP_CAP_WIFI | SRP_CAP_BLE | SRP_CAP_ESPNOW |
                                  SRP_CAP_PPP | SRP_CAP_FPV | SRP_CAP_BLE_MESH | SRP_CAP_CC1101 | SRP_CAP_NRF24 |
                                  SRP_CAP_SX1262 | SRP_CAP_LR2021 | SRP_CAP_ZIGBEE)) == 0);
    CHECK((SRP_CAP_BLE_MESH & (SRP_CAP_802154 | SRP_CAP_OT_RCP | SRP_CAP_WIFI | SRP_CAP_BLE | SRP_CAP_ESPNOW |
                               SRP_CAP_PPP | SRP_CAP_FPV | SRP_CAP_CC1101 | SRP_CAP_NRF24 | SRP_CAP_SX1262 |
                               SRP_CAP_LR2021)) == 0);
    CHECK(SRP_T_BLE_SCAN == 0x30 && SRP_T_BLE_INFO == 0x37 && SRP_T_MESH_START == 0x38 && SRP_T_MESH_ADMIN == 0x3F);
    /* the biggest payloads fit in one frame */
    CHECK(SRP_BLE_READ_EV_HDR + SRP_BLE_ATTR_MAX <= SRP_MAX_PAYLOAD);
    CHECK(SRP_BLE_WRITE_REQ_HDR + SRP_BLE_ATTR_MAX <= SRP_MAX_PAYLOAD);
}

static void test_scan(void)
{
    uint8_t b[64], x[64];
    srp_ble_scan_t s = {.on = 1, .flags = SRP_BLE_SCAN_ACTIVE | SRP_BLE_SCAN_ALL, .duration_s = 0x1234, .min_rssi = -90};
    CHECK(srp_ble_scan_put(b, sizeof(b), &s) == 5);
    CHECK(memcmp(b, x, unhex("01033412a6", x)) == 0);
    srp_ble_scan_t q;
    CHECK(srp_ble_scan_get(b, 5, &q) && q.on == 1 && q.flags == 3 && q.duration_s == 0x1234 && q.min_rssi == -90);
    b[5] = 0xEE;
    CHECK(srp_ble_scan_get(b, 6, &q));                  /* longer: read the same */
    CHECK(!srp_ble_scan_get(b, 4, &q));                 /* short */
    b[0] = 2;
    CHECK(!srp_ble_scan_get(b, 5, &q));                 /* on out of range */
    b[0] = 0;
    b[1] = 0x04;
    CHECK(!srp_ble_scan_get(b, 5, &q));                 /* reserved flag */
    s.flags = 0x80;
    CHECK(srp_ble_scan_put(b, sizeof(b), &s) == 0);
    s.flags = 0;
    CHECK(srp_ble_scan_put(b, 4, &s) == 0);

    /* report: exact layout */
    srp_ble_scan_ev_t e = {.kind = SRP_BLE_SCAN_EV_REPORT, .addr_type = 1, .addr = {0x66, 0x55, 0x44, 0x33, 0x22, 0x11},
                           .rssi = -60, .pdu = 4, .len = 3, .data = {0x02, 0x01, 0x06}};
    CHECK(srp_ble_scan_ev_put(b, sizeof(b), &e) == 14);
    CHECK(memcmp(b, x, unhex("0001665544332211c40403020106", x)) == 0);
    srp_ble_scan_ev_t r;
    CHECK(srp_ble_scan_ev_get(b, 14, &r) && r.kind == 0 && r.addr_type == 1 && r.addr[5] == 0x11 && r.rssi == -60 &&
          r.pdu == 4 && r.len == 3 && r.data[2] == 0x06);
    CHECK(srp_ble_scan_ev_get(b, 15, &r));
    CHECK(!srp_ble_scan_ev_get(b, 13, &r));             /* data cut short */
    b[10] = 32;
    CHECK(!srp_ble_scan_ev_get(b, 64, &r));             /* data length over 31 */
    b[10] = 3;
    b[9] = 5;
    CHECK(!srp_ble_scan_ev_get(b, 14, &r));             /* no such PDU */
    b[9] = 4;
    b[1] = 2;
    CHECK(!srp_ble_scan_ev_get(b, 14, &r));             /* bad address type */
    e.len = 32;
    CHECK(srp_ble_scan_ev_put(b, sizeof(b), &e) == 0);
    e.len = 31;
    CHECK(srp_ble_scan_ev_put(b, sizeof(b), &e) == 42);
    CHECK(srp_ble_scan_ev_put(b, 41, &e) == 0);

    srp_ble_scan_ev_t d = {.kind = SRP_BLE_SCAN_EV_DONE, .reason = SRP_BLE_SCAN_END_STOPPED, .sent = 0x01020304, .dropped = 5};
    CHECK(srp_ble_scan_ev_put(b, sizeof(b), &d) == 10);
    CHECK(memcmp(b, x, unhex("01010403020105000000", x)) == 0);
    CHECK(srp_ble_scan_ev_get(b, 10, &r) && r.kind == 1 && r.reason == 1 && r.sent == 0x01020304 && r.dropped == 5);
    CHECK(!srp_ble_scan_ev_get(b, 9, &r));
    b[1] = 3;
    CHECK(!srp_ble_scan_ev_get(b, 10, &r));
    b[0] = 2;
    CHECK(!srp_ble_scan_ev_get(b, 10, &r));             /* unknown kind */
    CHECK(!srp_ble_scan_ev_get(b, 0, &r));
}

static void test_connect(void)
{
    uint8_t b[32], x[32];
    srp_ble_connect_t c = {.addr_type = 0, .addr = {1, 2, 3, 4, 5, 6}, .timeout_ms = 3000, .mtu = 517};
    CHECK(srp_ble_connect_put(b, sizeof(b), &c) == 11);
    CHECK(memcmp(b, x, unhex("00010203040506b80b0502", x)) == 0);
    srp_ble_connect_t q;
    CHECK(srp_ble_connect_get(b, 11, &q) && q.timeout_ms == 3000 && q.mtu == 517 && q.addr[0] == 1);
    CHECK(!srp_ble_connect_get(b, 10, &q));
    c.mtu = 518;
    CHECK(srp_ble_connect_put(b, sizeof(b), &c) == 0);
    c.mtu = 22;
    CHECK(srp_ble_connect_put(b, sizeof(b), &c) == 0);
    c.mtu = 0;                                          /* the default */
    CHECK(srp_ble_connect_put(b, sizeof(b), &c) == 11 && srp_ble_connect_get(b, 11, &q) && q.mtu == 0);
    c.mtu = 23;
    CHECK(srp_ble_connect_put(b, sizeof(b), &c) == 11);
    srp_put16(b + 9, 600);
    CHECK(!srp_ble_connect_get(b, 11, &q));
    srp_put16(b + 9, 10);
    CHECK(!srp_ble_connect_get(b, 11, &q));
    srp_put16(b + 9, 247);
    b[0] = 2;
    CHECK(!srp_ble_connect_get(b, 11, &q));

    srp_ble_conn_t e = {.state = SRP_BLE_CONN_UP, .reason = 0, .handle = 1, .mtu = 247, .addr_type = 1,
                        .addr = {0xA, 0xB, 0xC, 0xD, 0xE, 0xF}};
    CHECK(srp_ble_conn_put(b, sizeof(b), &e) == 13);
    CHECK(memcmp(b, x, unhex("01000100f700010a0b0c0d0e0f", x)) == 0);
    srp_ble_conn_t r;
    CHECK(srp_ble_conn_get(b, 13, &r) && r.state == 1 && r.handle == 1 && r.mtu == 247 && r.addr[5] == 0xF);
    CHECK(!srp_ble_conn_get(b, 12, &r));
    b[0] = 3;
    CHECK(!srp_ble_conn_get(b, 13, &r));
    e.mtu = 10;
    CHECK(srp_ble_conn_put(b, sizeof(b), &e) == 0);     /* connected with an impossible MTU */
    e.state = SRP_BLE_CONN_DOWN;
    e.reason = 0x13;
    CHECK(srp_ble_conn_put(b, sizeof(b), &e) == 13 && srp_ble_conn_get(b, 13, &r) && r.reason == 0x13);
}

static void test_attr(void)
{
    uint8_t b[32], x[32];
    srp_ble_attr_t a = {.kind = SRP_BLE_ATTR_CHR, .handle = 0x0010, .handle2 = 0x0011, .props = 0x1A, .uuid_len = 2,
                        .uuid = {0x37, 0x2A, 0x99}};
    CHECK(srp_ble_attr_put(b, sizeof(b), &a) == 24);
    CHECK(memcmp(b, x, unhex("020010001100" "1a02" "372a0000000000000000000000000000", x)) == 0);  /* the rest zeroed */
    srp_ble_attr_t r;
    CHECK(srp_ble_attr_get(b, 24, &r) && r.kind == 2 && r.handle == 0x10 && r.handle2 == 0x11 && r.props == 0x1A &&
          r.uuid_len == 2 && r.uuid[1] == 0x2A && r.uuid[2] == 0);
    CHECK(!srp_ble_attr_get(b, 23, &r));
    b[7] = 4;
    CHECK(!srp_ble_attr_get(b, 24, &r));                /* UUID length 4 */
    b[7] = 0;
    CHECK(!srp_ble_attr_get(b, 24, &r));                /* a characteristic needs a UUID */
    b[0] = 0;
    CHECK(srp_ble_attr_get(b, 24, &r) && r.kind == SRP_BLE_ATTR_DONE);
    b[0] = 4;
    CHECK(!srp_ble_attr_get(b, 24, &r));
    srp_ble_attr_t d = {.kind = SRP_BLE_ATTR_DONE, .status = SRP_BLE_STATUS_FULL};
    CHECK(srp_ble_attr_put(b, sizeof(b), &d) == 24 && b[1] == 0xFE && b[7] == 0);
    d.uuid_len = 2;
    CHECK(srp_ble_attr_put(b, sizeof(b), &d) == 0);
    srp_ble_attr_t s = {.kind = SRP_BLE_ATTR_SERVICE, .handle = 1, .handle2 = 9, .uuid_len = 16};
    for (int i = 0; i < 16; i++) {
        s.uuid[i] = (uint8_t)(i + 1);
    }
    CHECK(srp_ble_attr_put(b, sizeof(b), &s) == 24 && srp_ble_attr_get(b, 24, &r) && r.uuid_len == 16 && r.uuid[15] == 16);
    CHECK(srp_ble_attr_put(b, 23, &s) == 0);
}

static void test_values(void)
{
    uint8_t b[SRP_BLE_READ_EV_HDR + SRP_BLE_ATTR_MAX + 4], x[32];
    uint8_t data[SRP_BLE_ATTR_MAX + 1];
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)i;
    }
    uint16_t h;
    CHECK(srp_ble_handle_put(b, sizeof(b), 0x0203) == 2 && b[0] == 3 && b[1] == 2);
    CHECK(srp_ble_handle_get(b, 2, &h) && h == 0x0203 && !srp_ble_handle_get(b, 1, &h));

    /* read event */
    srp_ble_value_t v = {.handle = 0x0021, .status = 0, .len = 3, .data = data + 1};
    CHECK(srp_ble_read_ev_put(b, sizeof(b), &v) == 8);
    CHECK(memcmp(b, x, unhex("2100000300010203", x)) == 0);
    srp_ble_value_t r;
    CHECK(srp_ble_read_ev_get(b, 8, &r) && r.handle == 0x21 && r.status == 0 && r.len == 3 && r.data == b + 5);
    CHECK(srp_ble_read_ev_get(b, 9, &r) && r.len == 3);
    CHECK(!srp_ble_read_ev_get(b, 7, &r));
    v.len = 512;
    v.data = data;
    CHECK(srp_ble_read_ev_put(b, sizeof(b), &v) == 517 && srp_ble_read_ev_get(b, 517, &r) && r.len == 512 &&
          r.data[511] == (uint8_t)511);
    v.len = 513;
    CHECK(srp_ble_read_ev_put(b, sizeof(b), &v) == 0);
    srp_put16(b + 3, 513);
    CHECK(!srp_ble_read_ev_get(b, sizeof(b), &r));      /* length over 512 */
    srp_ble_value_t err = {.handle = 5, .status = 0x0A};
    CHECK(srp_ble_read_ev_put(b, sizeof(b), &err) == 5 && srp_ble_read_ev_get(b, 5, &r) && r.status == 0x0A && r.len == 0);

    /* write request */
    srp_ble_value_t w = {.handle = 0x0030, .flags = SRP_BLE_WRITE_NO_RSP, .len = 2, .data = data + 1};
    CHECK(srp_ble_write_put(b, sizeof(b), &w) == 5);
    CHECK(memcmp(b, x, unhex("3000010102", x)) == 0);
    CHECK(srp_ble_write_get(b, 5, &r) && r.handle == 0x30 && r.flags == 1 && r.len == 2 && r.data[1] == 2);
    CHECK(!srp_ble_write_get(b, 3, &r));                /* no data */
    b[2] = 2;
    CHECK(!srp_ble_write_get(b, 5, &r));                /* reserved flag */
    w.flags = 0;
    w.len = 512;
    w.data = data;
    CHECK(srp_ble_write_put(b, sizeof(b), &w) == 515 && srp_ble_write_get(b, 515, &r) && r.len == 512);
    CHECK(!srp_ble_write_get(b, 516, &r));              /* 513 bytes */
    w.len = 513;
    CHECK(srp_ble_write_put(b, sizeof(b), &w) == 0);
    w.len = 0;
    CHECK(srp_ble_write_put(b, sizeof(b), &w) == 0);
    w.len = 1;
    w.flags = 0x02;
    CHECK(srp_ble_write_put(b, sizeof(b), &w) == 0);

    /* write event */
    srp_ble_value_t we = {.handle = 0x0102, .status = SRP_BLE_STATUS_TIMEOUT};
    CHECK(srp_ble_write_ev_put(b, sizeof(b), &we) == 3 && b[0] == 2 && b[1] == 1 && b[2] == 0xFF);
    CHECK(srp_ble_write_ev_get(b, 3, &r) && r.handle == 0x0102 && r.status == 0xFF && !srp_ble_write_ev_get(b, 2, &r));

    /* notify */
    srp_ble_value_t n = {.handle = 0x0040, .flags = 1, .len = 1, .data = data + 7};
    CHECK(srp_ble_notify_put(b, sizeof(b), &n) == 6);
    CHECK(memcmp(b, x, unhex("400001010007", x)) == 0);
    CHECK(srp_ble_notify_get(b, 6, &r) && r.flags == 1 && r.len == 1 && r.data[0] == 7);
    b[2] = 2;
    CHECK(!srp_ble_notify_get(b, 6, &r));
    n.flags = 2;
    CHECK(srp_ble_notify_put(b, sizeof(b), &n) == 0);
    n.flags = 0;
    n.len = 4;
    CHECK(srp_ble_notify_put(b, sizeof(b), &n) == 9 && !srp_ble_notify_get(b, 8, &r));
}

static void test_info(void)
{
    uint8_t b[32], x[32];
    srp_ble_info_t i = {.addr = {1, 2, 3, 4, 5, 6}, .flags = SRP_BLE_INFO_CONNECTED, .tx_dbm = -3, .conn_handle = 0xFFFF,
                        .mtu = 23, .peer_type = 1, .peer = {9, 9, 9, 9, 9, 9}, .sent = 7, .dropped = 0x01000000};
    CHECK(srp_ble_info_put(b, sizeof(b), &i) == 27);
    CHECK(memcmp(b, x, unhex("010203040506" "02fd" "ffff1700" "01090909090909" "07000000" "00000001", x)) == 0);
    srp_ble_info_t r;
    CHECK(srp_ble_info_get(b, 27, &r) && r.tx_dbm == -3 && r.conn_handle == 0xFFFF && r.peer[0] == 9 &&
          r.dropped == 0x01000000 && r.sent == 7);
    CHECK(!srp_ble_info_get(b, 26, &r) && srp_ble_info_put(b, 26, &i) == 0);
}

static void test_mesh_basic(void)
{
    uint8_t b[64], x[64];
    srp_mesh_start_t s = {.own_addr = 0x0001, .flags = SRP_BLE_MESH_FRESH};
    CHECK(srp_mesh_start_put(b, sizeof(b), &s) == 3 && memcmp(b, x, unhex("010001", x)) == 0);
    srp_mesh_start_t q;
    CHECK(srp_mesh_start_get(b, 3, &q) && q.own_addr == 1 && q.flags == 1 && !srp_mesh_start_get(b, 2, &q));
    s.own_addr = 0x8000;                                /* a group address cannot be ours */
    CHECK(srp_mesh_start_put(b, sizeof(b), &s) == 0);
    s.own_addr = 0;
    s.flags = 2;
    CHECK(srp_mesh_start_put(b, sizeof(b), &s) == 0);

    srp_mesh_started_t st = {.own_addr = 1, .nodes = 3, .iv_index = 0x11223344};
    CHECK(srp_mesh_started_put(b, sizeof(b), &st) == 8 && memcmp(b, x, unhex("0100030044332211", x)) == 0);
    srp_mesh_started_t sr;
    CHECK(srp_mesh_started_get(b, 8, &sr) && sr.iv_index == 0x11223344 && !srp_mesh_started_get(b, 7, &sr));

    srp_mesh_unprov_t u = {.addr = {1, 2, 3, 4, 5, 6}, .addr_type = 0, .oob = 0x0102, .bearer = SRP_BLE_BEARER_GATT,
                           .rssi = -70};
    memset(u.uuid, 0xDD, 16);
    CHECK(srp_mesh_unprov_put(b, sizeof(b), &u) == 27);
    CHECK(memcmp(b, x, unhex("dddddddddddddddddddddddddddddddd" "010203040506" "00" "0201" "02" "ba", x)) == 0);
    srp_mesh_unprov_t ur;
    CHECK(srp_mesh_unprov_get(b, 27, &ur) && ur.oob == 0x0102 && ur.bearer == 2 && ur.rssi == -70 && ur.uuid[15] == 0xDD);
    CHECK(!srp_mesh_unprov_get(b, 26, &ur));
    b[25] = 3;
    CHECK(!srp_mesh_unprov_get(b, 27, &ur));            /* bad bearer */
    u.bearer = 0;
    CHECK(srp_mesh_unprov_put(b, sizeof(b), &u) == 0);

    srp_mesh_prov_t p = {.addr = {6, 5, 4, 3, 2, 1}, .addr_type = 1, .bearer = SRP_BLE_BEARER_ADV, .unicast = 0x0005,
                         .oob = 0};
    memset(p.uuid, 0x11, 16);
    CHECK(srp_mesh_prov_put(b, sizeof(b), &p) == 28);
    CHECK(memcmp(b + 16, x, unhex("060504030201" "01" "01" "0500" "0000", x)) == 0);
    srp_mesh_prov_t pr;
    CHECK(srp_mesh_prov_get(b, 28, &pr) && pr.unicast == 5 && pr.bearer == 1 && pr.addr_type == 1);
    CHECK(srp_mesh_prov_get(b, 29, &pr) && !srp_mesh_prov_get(b, 27, &pr));
    b[23] = 0;
    CHECK(!srp_mesh_prov_get(b, 28, &pr));              /* bad bearer */
    b[23] = 1;
    srp_put16(b + 24, 0xC000);
    CHECK(!srp_mesh_prov_get(b, 28, &pr));              /* not a unicast address */
    p.bearer = 3;
    CHECK(srp_mesh_prov_put(b, sizeof(b), &p) == 0);

    srp_mesh_prov_ev_t pe = {.status = SRP_BLE_PROV_TIMEOUT, .unicast = 0x0102, .elements = 2};
    memset(pe.uuid, 0x22, 16);
    CHECK(srp_mesh_prov_ev_put(b, sizeof(b), &pe) == 20 && b[16] == 3 && b[17] == 2 && b[18] == 1 && b[19] == 2);
    srp_mesh_prov_ev_t per;
    CHECK(srp_mesh_prov_ev_get(b, 20, &per) && per.status == 3 && per.unicast == 0x0102 && per.elements == 2);
    b[16] = 4;
    CHECK(!srp_mesh_prov_ev_get(b, 20, &per) && !srp_mesh_prov_ev_get(b, 19, &per));

    srp_mesh_node_t nd = {.unicast = 0x0005, .elements = 1, .flags = 1, .net_idx = 0, .dev_key_hint = {0xAB, 0xCD}};
    memset(nd.uuid, 0x33, 16);
    CHECK(srp_mesh_node_put(b, sizeof(b), &nd) == 24 && b[0] == 5 && b[3] == 1 && b[22] == 0xAB && b[23] == 0xCD);
    srp_mesh_node_t ndr;
    CHECK(srp_mesh_node_get(b, 24, &ndr) && ndr.unicast == 5 && ndr.uuid[0] == 0x33 && !srp_mesh_node_get(b, 23, &ndr));

    srp_mesh_keys_t k = {.iv_index = 1, .own_addr = 0x0001};
    memset(k.net_key, 0xA1, 16);
    memset(k.app_key, 0xB2, 16);
    CHECK(srp_mesh_keys_put(b, sizeof(b), &k) == 38 && b[15] == 0xA1 && b[16] == 0xB2 && b[32] == 1 && b[36] == 1);
    srp_mesh_keys_t kr;
    CHECK(srp_mesh_keys_get(b, 38, &kr) && kr.app_key[15] == 0xB2 && kr.own_addr == 1 && !srp_mesh_keys_get(b, 37, &kr));
}

static void test_mesh_req(void)
{
    uint8_t b[64], x[64];
    CHECK(srp_mesh_cfg_params_len(1) == 0 && srp_mesh_cfg_params_len(2) == 4 && srp_mesh_cfg_params_len(3) == 8);
    CHECK(srp_mesh_cfg_params_len(4) == 13 && srp_mesh_cfg_params_len(5) == 8 && srp_mesh_cfg_params_len(6) == 8);
    CHECK(srp_mesh_cfg_params_len(7) == 0 && srp_mesh_cfg_params_len(8) == 1 && srp_mesh_cfg_params_len(9) == 6);
    CHECK(srp_mesh_cfg_params_len(10) == 6);                    /* MODEL_SUB_GET */
    CHECK(srp_mesh_cfg_params_len(0) == -1 && srp_mesh_cfg_params_len(11) == -1);
    CHECK(srp_mesh_msg_params_len(1) == 0 && srp_mesh_msg_params_len(2) == 1 && srp_mesh_msg_params_len(3) == 1);
    CHECK(srp_mesh_msg_params_len(4) == 2 && srp_mesh_msg_params_len(5) == 1);
    CHECK(srp_mesh_msg_params_len(6) == 3 && srp_mesh_msg_params_len(7) == 2);   /* FAULT_TEST, FAULT_CLEAR */
    CHECK(srp_mesh_msg_params_len(8) == -1 && srp_mesh_msg_params_len(0) == -1); /* HEALTH_CURRENT: an event only */
    CHECK(SRP_MESH_CFG_MODEL_SUB_GET == 10 && SRP_MESH_MSG_HEALTH_FAULT_TEST == 6 &&
          SRP_MESH_MSG_HEALTH_FAULT_CLEAR == 7 && SRP_MESH_MSG_HEALTH_CURRENT == 8);

    /* MODEL_APP_BIND to 0x0005: element 0x0005, app key 0, model 0x1000 (Generic OnOff Server), SIG */
    srp_mesh_req_t r = {.op = SRP_MESH_CFG_MODEL_APP_BIND, .dst = 5, .plen = 8,
                        .params = {0x05, 0x00, 0x00, 0x00, 0x00, 0x10, 0xFF, 0xFF}};
    CHECK(srp_mesh_req_put(b, sizeof(b), &r, false) == 11);
    CHECK(memcmp(b, x, unhex("030500" "0500000000" "10ffff", x)) == 0);
    srp_mesh_req_t q;
    CHECK(srp_mesh_req_get(b, 11, &r, false) && srp_mesh_req_get(b, 11, &q, false) && q.op == 3 && q.dst == 5 &&
          q.plen == 8 && q.params[5] == 0x10);
    CHECK(srp_mesh_req_get(b, 12, &q, false) && q.plen == 8);   /* longer: the extra is ignored */
    CHECK(!srp_mesh_req_get(b, 10, &q, false));                 /* params cut short */
    b[0] = 0x0C;
    CHECK(!srp_mesh_req_get(b, 11, &q, false));                 /* unknown op */
    b[0] = 3;
    srp_put16(b + 1, 0xC001);
    CHECK(!srp_mesh_req_get(b, 11, &q, false));                 /* config to a group */
    r.plen = 7;
    CHECK(srp_mesh_req_put(b, sizeof(b), &r, false) == 0);      /* wrong params length for the op */
    r.plen = 8;
    r.dst = 0;
    CHECK(srp_mesh_req_put(b, sizeof(b), &r, false) == 0);

    /* MESH_MSG ONOFF_SET to group 0xC000 with app key 0 */
    srp_mesh_req_t m = {.op = SRP_MESH_MSG_ONOFF_SET, .dst = 0xC000, .app_idx = 0, .plen = 1, .params = {1}};
    CHECK(srp_mesh_req_put(b, sizeof(b), &m, true) == 6 && memcmp(b, x, unhex("0200c0000001", x)) == 0);
    CHECK(srp_mesh_req_get(b, 6, &q, true) && q.dst == 0xC000 && q.app_idx == 0 && q.params[0] == 1);
    CHECK(!srp_mesh_req_get(b, 5, &q, true));
    b[0] = 9;
    CHECK(!srp_mesh_req_get(b, 6, &q, true));                   /* unknown msg op */
    /* MODEL_SUB_GET of node 0x0005's Generic OnOff Server (SIG) */
    srp_mesh_req_t sg = {.op = SRP_MESH_CFG_MODEL_SUB_GET, .dst = 5, .plen = 6, .params = {0x05, 0x00, 0x00, 0x10, 0xFF, 0xFF}};
    CHECK(srp_mesh_req_put(b, sizeof(b), &sg, false) == 9 && memcmp(b, x, unhex("0a0500" "05000010ffff", x)) == 0);
    CHECK(srp_mesh_req_get(b, 9, &q, false) && q.op == 10 && q.plen == 6 && !srp_mesh_req_get(b, 8, &q, false));
    /* FAULT_TEST (test 0, company 0x02E5) to 0x0005, and FAULT_CLEAR; HEALTH_CURRENT is never a request */
    srp_mesh_req_t ft = {.op = SRP_MESH_MSG_HEALTH_FAULT_TEST, .dst = 5, .app_idx = 0, .plen = 3, .params = {0x00, 0xE5, 0x02}};
    CHECK(srp_mesh_req_put(b, sizeof(b), &ft, true) == 8 && memcmp(b, x, unhex("0605000000" "00e502", x)) == 0);
    CHECK(srp_mesh_req_get(b, 8, &q, true) && q.op == 6 && q.params[1] == 0xE5 && !srp_mesh_req_get(b, 7, &q, true));
    srp_mesh_req_t fc = {.op = SRP_MESH_MSG_HEALTH_FAULT_CLEAR, .dst = 5, .app_idx = 0, .plen = 2, .params = {0xE5, 0x02}};
    CHECK(srp_mesh_req_put(b, sizeof(b), &fc, true) == 7 && srp_mesh_req_get(b, 7, &q, true) && q.plen == 2);
    srp_mesh_req_t cur = {.op = SRP_MESH_MSG_HEALTH_CURRENT, .dst = 5, .app_idx = 0, .plen = 0};
    CHECK(srp_mesh_req_put(b, sizeof(b), &cur, true) == 0);
    b[0] = SRP_MESH_MSG_HEALTH_CURRENT;
    CHECK(!srp_mesh_req_get(b, 7, &q, true));

    srp_mesh_req_t g = {.op = SRP_MESH_MSG_ONOFF_GET, .dst = 7, .app_idx = 1, .plen = 0};
    CHECK(srp_mesh_req_put(b, sizeof(b), &g, true) == 5 && srp_mesh_req_get(b, 5, &q, true) && q.plen == 0);
    CHECK(srp_mesh_req_put(b, 4, &g, true) == 0);

    /* events */
    const uint8_t data[3] = {1, 1, 0};
    srp_mesh_ev_t e = {.op = 1, .src = 0x0005, .status = 0, .flags = SRP_BLE_MESH_UNSOLICITED, .len = 3, .data = data};
    CHECK(srp_mesh_ev_put(b, sizeof(b), &e, true) == 10 && memcmp(b, x, unhex("01050000010300010100", x)) == 0);
    srp_mesh_ev_t er;
    CHECK(srp_mesh_ev_get(b, 10, &er, true) && er.flags == 1 && er.len == 3 && er.data == b + 7);
    CHECK(!srp_mesh_ev_get(b, 9, &er, true) && !srp_mesh_ev_get(b, 6, &er, true));
    e.status = SRP_BLE_MESH_TIMEOUT;
    e.len = 0;
    CHECK(srp_mesh_ev_put(b, sizeof(b), &e, false) == 6 && memcmp(b, x, unhex("010500ff0000", x)) == 0);
    CHECK(srp_mesh_ev_get(b, 6, &er, false) && er.status == 0xFF && er.flags == 0 && er.len == 0);
    e.len = 3;
    CHECK(srp_mesh_ev_put(b, 8, &e, false) == 0);
}

static void test_ad(void)
{
    uint8_t ad[31];
    /* flags, complete name "Model A", 16-bit list (0x180F, 0x180A), short name */
    size_t n = unhex("020106" "08094d6f64656c2041" "05030f180a18" "03084d6f", ad);
    size_t l = 0;
    const uint8_t *f = srp_ble_ad_find(ad, n, 0x01, &l);
    CHECK(f == ad + 2 && l == 1 && f[0] == 6);
    CHECK(srp_ble_ad_find(ad, n, 0xFF, &l) == NULL);
    char name[16];
    srp_ble_ad_name(ad, n, name, sizeof(name));
    CHECK(strcmp(name, "Model A") == 0);
    srp_ble_ad_name(ad, n, name, 4);
    CHECK(strcmp(name, "Mod") == 0);                    /* cut to fit */
    srp_ble_ad_name(ad + 12, n - 12, name, sizeof(name));   /* no complete name: the short one */
    CHECK(strcmp(name, "Mo") == 0);
    srp_ble_ad_name(ad, 3, name, sizeof(name));
    CHECK(name[0] == '\0');
    const uint8_t batt[2] = {0x0F, 0x18}, dis[2] = {0x0A, 0x18}, hr[2] = {0x0D, 0x18};
    CHECK(srp_ble_ad_has_uuid(ad, n, batt, 2) && srp_ble_ad_has_uuid(ad, n, dis, 2) && !srp_ble_ad_has_uuid(ad, n, hr, 2));
    CHECK(!srp_ble_ad_has_uuid(ad, n, batt, 3));

    /* 128-bit list */
    uint8_t u128[16];
    for (int i = 0; i < 16; i++) {
        u128[i] = (uint8_t)(0xF0 + i);
    }
    uint8_t ad2[31] = {17, 0x07};
    memcpy(ad2 + 2, u128, 16);
    CHECK(srp_ble_ad_has_uuid(ad2, 18, u128, 16) && !srp_ble_ad_has_uuid(ad2, 18, u128, 2));
    u128[0] ^= 1;
    CHECK(!srp_ble_ad_has_uuid(ad2, 18, u128, 16));

    /* malformed: a length that runs past the end */
    uint8_t bad[5];
    size_t bn = unhex("020106" "0509", bad);
    CHECK(srp_ble_ad_find(bad, bn, 0x09, &l) == NULL);
    srp_ble_ad_name(bad, bn, name, sizeof(name));
    CHECK(name[0] == '\0');
    CHECK(srp_ble_ad_find(bad, bn, 0x01, &l) != NULL);  /* what comes before the damage is still found */
    /* a 16-bit list of odd length is ignored */
    uint8_t odd[5];
    size_t on = unhex("04030f180a", odd);
    CHECK(!srp_ble_ad_has_uuid(odd, on, batt, 2));
    /* zero length byte: the rest is padding */
    uint8_t pad[6] = {0, 0, 2, 0x01, 0x06, 0};
    CHECK(srp_ble_ad_find(pad, 6, 0x01, &l) == NULL);
    CHECK(srp_ble_ad_find(NULL, 0, 0x01, &l) == NULL);
}

static void test_addr(void)
{
    const uint8_t a[6] = {0x66, 0x55, 0x44, 0x33, 0x22, 0xA1};
    char s[18];
    srp_ble_addr_str(a, s);
    CHECK(strcmp(s, "a1:22:33:44:55:66") == 0);
    uint8_t p[6];
    CHECK(srp_ble_addr_parse("a1:22:33:44:55:66", p) && memcmp(p, a, 6) == 0);
    CHECK(srp_ble_addr_parse("A1223344556 6", p) == false);
    CHECK(srp_ble_addr_parse("A12233445566", p) && memcmp(p, a, 6) == 0);
    memset(p, 0, 6);
    CHECK(!srp_ble_addr_parse("a1:22:33:44:55", p) && p[0] == 0);
    CHECK(!srp_ble_addr_parse("a1-22-33-44-55-66", p));
    CHECK(!srp_ble_addr_parse("g1:22:33:44:55:66", p));
    CHECK(!srp_ble_addr_parse("", p) && !srp_ble_addr_parse(NULL, p));
}

/* --- the Tab5's typed calls, against a fake radio_call() --- */

static struct {
    int calls;
    uint8_t type;
    uint8_t req[SRP_MAX_PAYLOAD];
    size_t req_len;
    uint32_t timeout_ms;
    int rc;
    uint8_t rsp[SRP_MAX_PAYLOAD];
    size_t rsp_len;
} fake;

/* radio_refused_here(): the real one is in radio.c; this counts the calls. */
static int g_refused;
int radio_refused_here(void)
{
    g_refused++;
    return SRP_ERR_BAD_PAYLOAD;
}

int radio_call(uint8_t type, const void *req, size_t req_len, void *rsp, size_t rsp_cap, size_t *rsp_len,
               uint32_t timeout_ms)
{
    fake.calls++;
    fake.type = type;
    fake.req_len = req_len;
    fake.timeout_ms = timeout_ms;
    if (req_len) {
        memcpy(fake.req, req, req_len);
    }
    if (fake.rc != SRP_OK) {
        return fake.rc;
    }
    size_t n = fake.rsp_len < rsp_cap ? fake.rsp_len : rsp_cap;
    if (rsp && n) {
        memcpy(rsp, fake.rsp, n);
    }
    *rsp_len = n;
    return SRP_OK;
}

static struct {
    int scan, conn, attr, read, write, notify, unprov, prov, cfg, msg;
    void *ctx;
    srp_ble_scan_ev_t last_scan;
    srp_ble_conn_t last_conn;
    srp_ble_value_t last_value;
    uint8_t value_copy[SRP_BLE_ATTR_MAX];
    srp_mesh_ev_t last_mesh;
} got;

static void on_scan(void *ctx, const srp_ble_scan_ev_t *e) { got.scan++; got.ctx = ctx; got.last_scan = *e; }
static void on_conn(void *ctx, const srp_ble_conn_t *c) { got.conn++; got.ctx = ctx; got.last_conn = *c; }
static void on_attr(void *ctx, const srp_ble_attr_t *a) { (void)a; got.attr++; got.ctx = ctx; }
static void on_value(srp_ble_value_t const *v)
{
    got.last_value = *v;
    if (v->len) {
        memcpy(got.value_copy, v->data, v->len);
    }
}
static void on_read(void *ctx, const srp_ble_value_t *v) { got.read++; got.ctx = ctx; on_value(v); }
static void on_write(void *ctx, const srp_ble_value_t *v) { got.write++; got.ctx = ctx; on_value(v); }
static void on_notify(void *ctx, const srp_ble_value_t *v) { got.notify++; got.ctx = ctx; on_value(v); }
static void on_unprov(void *ctx, const srp_mesh_unprov_t *u) { (void)u; got.unprov++; got.ctx = ctx; }
static void on_prov(void *ctx, const srp_mesh_prov_ev_t *p) { (void)p; got.prov++; got.ctx = ctx; }
static void on_cfg(void *ctx, const srp_mesh_ev_t *e) { got.cfg++; got.ctx = ctx; got.last_mesh = *e; }
static void on_msg(void *ctx, const srp_mesh_ev_t *e) { got.msg++; got.ctx = ctx; got.last_mesh = *e; }

static void test_calls(void)
{
    const uint8_t addr[6] = {1, 2, 3, 4, 5, 6};
    uint8_t big[SRP_BLE_ATTR_MAX + 1] = {0};
    memset(&fake, 0, sizeof(fake));

    CHECK(radio_ble_scan(true, SRP_BLE_SCAN_ACTIVE, 10, -80) == SRP_OK && fake.type == 0x30 && fake.req_len == 5 &&
          fake.req[0] == 1 && fake.req[1] == 1 && fake.req[2] == 10 && fake.req[4] == (uint8_t)-80);
    int calls = fake.calls;
    CHECK(radio_ble_scan(true, 0x10, 0, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == calls);

    CHECK(radio_ble_connect(1, addr, 0, 0) == SRP_OK && fake.type == 0x31 && fake.req_len == 11 && fake.req[0] == 1 &&
          fake.req[6] == 6);
    calls = fake.calls;
    CHECK(radio_ble_connect(1, addr, 0, 600) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_connect(1, NULL, 0, 0) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_connect(2, addr, 0, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == calls);
    fake.rc = SRP_ERR_BUSY;
    CHECK(radio_ble_connect(0, addr, 0, 0) == SRP_ERR_BUSY);
    fake.rc = SRP_OK;

    CHECK(radio_ble_disconnect() == SRP_OK && fake.type == 0x32 && fake.req_len == 0);
    CHECK(radio_ble_discover() == SRP_OK && fake.type == 0x33 && fake.req_len == 0);
    CHECK(radio_ble_read(0x0203) == SRP_OK && fake.type == 0x34 && fake.req_len == 2 && fake.req[0] == 3);
    CHECK(radio_ble_write(0x0010, 0, big, 512) == SRP_OK && fake.type == 0x35 && fake.req_len == 515);
    calls = fake.calls;
    CHECK(radio_ble_write(0x0010, 0, big, 513) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_write(0x0010, 0, big, 0) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_write(0x0010, 0, NULL, 1) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_write(0x0010, 4, big, 1) == SRP_ERR_BAD_PAYLOAD && fake.calls == calls);

    srp_ble_info_t in = {.tx_dbm = 9, .mtu = 23, .conn_handle = 0xFFFF}, out;
    fake.rsp_len = srp_ble_info_put(fake.rsp, sizeof(fake.rsp), &in);
    CHECK(radio_ble_info(&out) == SRP_OK && fake.type == 0x37 && fake.req_len == 0 && out.tx_dbm == 9);
    CHECK(radio_ble_set_tx(-12, &out) == SRP_OK && fake.req_len == 1 && fake.req[0] == (uint8_t)-12);
    CHECK(radio_ble_set_tx(5, NULL) == SRP_OK);
    calls = fake.calls;
    CHECK(radio_ble_set_tx(21, &out) == SRP_ERR_BAD_PAYLOAD && radio_ble_set_tx(-25, &out) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_info(NULL) == SRP_ERR_BAD_PAYLOAD && fake.calls == calls);
    fake.rsp_len = 26;
    CHECK(radio_ble_info(&out) == SRP_E_REPLY);

    /* mesh */
    srp_mesh_started_t ms = {.own_addr = 1, .nodes = 2, .iv_index = 3}, mo;
    fake.rsp_len = srp_mesh_started_put(fake.rsp, sizeof(fake.rsp), &ms);
    CHECK(radio_ble_mesh_start(0, SRP_BLE_MESH_FRESH, &mo) == SRP_OK && fake.type == 0x38 && fake.req_len == 3 &&
          fake.req[2] == 1 && mo.nodes == 2 && mo.iv_index == 3 && fake.timeout_ms > 500);
    CHECK(radio_ble_mesh_start(0x8000, 0, &mo) == SRP_ERR_BAD_PAYLOAD);
    fake.rsp_len = 7;
    CHECK(radio_ble_mesh_start(0, 0, &mo) == SRP_E_REPLY);
    CHECK(radio_ble_mesh_stop(SRP_BLE_MESH_ERASE) == SRP_OK && fake.type == 0x39 && fake.req_len == 1 && fake.req[0] == 1);
    CHECK(radio_ble_mesh_stop(2) == SRP_ERR_BAD_PAYLOAD);

    srp_mesh_prov_t dev = {.bearer = SRP_BLE_BEARER_ADV};
    CHECK(radio_ble_mesh_prov(&dev) == SRP_OK && fake.type == 0x3B && fake.req_len == 28);
    dev.bearer = 0;
    CHECK(radio_ble_mesh_prov(&dev) == SRP_ERR_BAD_PAYLOAD && radio_ble_mesh_prov(NULL) == SRP_ERR_BAD_PAYLOAD);

    /* nodes: total 5, two records */
    srp_put16(fake.rsp, 5);
    fake.rsp[2] = 2;
    srp_mesh_node_t n0 = {.unicast = 5, .elements = 1}, n1 = {.unicast = 6, .elements = 2};
    srp_mesh_node_put(fake.rsp + 3, SRP_MESH_NODE_LEN, &n0);
    srp_mesh_node_put(fake.rsp + 3 + SRP_MESH_NODE_LEN, SRP_MESH_NODE_LEN, &n1);
    fake.rsp_len = 3 + 2 * SRP_MESH_NODE_LEN;
    srp_mesh_node_t nodes[4];
    uint16_t total = 0;
    size_t count = 9;
    CHECK(radio_ble_mesh_nodes(3, nodes, 4, &total, &count) == SRP_OK && fake.type == 0x3C && fake.req_len == 2 &&
          fake.req[0] == 3 && total == 5 && count == 2 && nodes[1].unicast == 6 && nodes[1].elements == 2);
    CHECK(radio_ble_mesh_nodes(0, nodes, 1, NULL, &count) == SRP_OK && count == 1);
    fake.rsp_len = 3 + SRP_MESH_NODE_LEN;                   /* says 2, carries 1 */
    CHECK(radio_ble_mesh_nodes(0, nodes, 4, &total, &count) == SRP_E_REPLY && count == 0);

    const uint8_t bind[8] = {5, 0, 0, 0, 0, 0x10, 0xFF, 0xFF};
    CHECK(radio_ble_mesh_cfg(SRP_MESH_CFG_MODEL_APP_BIND, 5, bind, 8) == SRP_OK && fake.type == 0x3D && fake.req_len == 11);
    CHECK(radio_ble_mesh_cfg(SRP_MESH_CFG_COMP_GET, 5, NULL, 0) == SRP_OK && fake.req_len == 3);
    calls = fake.calls;
    CHECK(radio_ble_mesh_cfg(SRP_MESH_CFG_MODEL_APP_BIND, 5, bind, 7) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_mesh_cfg(42, 5, NULL, 0) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_ble_mesh_cfg(SRP_MESH_CFG_APPKEY_ADD, 5, NULL, 4) == SRP_ERR_BAD_PAYLOAD && fake.calls == calls);
    const uint8_t on = 1;
    CHECK(radio_ble_mesh_msg(SRP_MESH_MSG_ONOFF_SET_UNACK, 0xC000, 0, &on, 1) == SRP_OK && fake.type == 0x3E &&
          fake.req_len == 6 && fake.req[5] == 1);
    const uint8_t two[2] = {1, 0};
    CHECK(radio_ble_mesh_msg(SRP_MESH_MSG_ONOFF_SET, 0xC000, 0, two, 2) == SRP_ERR_BAD_PAYLOAD);

    srp_mesh_keys_t k = {.own_addr = 1, .iv_index = 0}, ko;
    memset(k.net_key, 7, 16);
    fake.rsp_len = srp_mesh_keys_put(fake.rsp, sizeof(fake.rsp), &k);
    CHECK(radio_ble_mesh_keys(&ko) == SRP_OK && fake.type == 0x3F && fake.req_len == 1 && fake.req[0] == 1 &&
          ko.net_key[15] == 7 && ko.own_addr == 1);
    CHECK(radio_ble_mesh_node_del(0x0102) == SRP_OK && fake.req_len == 3 && fake.req[0] == 2 && fake.req[1] == 2 &&
          fake.req[2] == 1);
    CHECK(radio_ble_mesh_node_del(0) == SRP_ERR_BAD_PAYLOAD && radio_ble_mesh_node_del(0x8000) == SRP_ERR_BAD_PAYLOAD);
    fake.rc = SRP_ERR_MODE;
    CHECK(radio_ble_mesh_keys(&ko) == SRP_ERR_MODE);
    fake.rc = SRP_OK;
}

static void test_events(void)
{
    int ctx;
    uint8_t pl[64];
    memset(&got, 0, sizeof(got));

    srp_ble_conn_t c = {.state = SRP_BLE_CONN_UP, .handle = 1, .mtu = 247};
    size_t n = srp_ble_conn_put(pl, sizeof(pl), &c);
    srp_frame_t ev = {.flags = SRP_F_EVENT, .type = SRP_T_BLE_CONN, .len = (uint16_t)n, .payload = pl};
    radio_ble_on_events(NULL, NULL);
    CHECK(radio_ble_handle_event(&ev) && got.conn == 0);    /* ours, with no callback set: swallowed */

    radio_ble_cbs_t cbs = {on_scan, on_conn, on_attr, on_read, on_write, on_notify, on_unprov, on_prov, on_cfg, on_msg};
    radio_ble_on_events(&cbs, &ctx);
    CHECK(radio_ble_handle_event(&ev) && got.conn == 1 && got.ctx == &ctx && got.last_conn.mtu == 247);
    ev.len = 12;                                            /* damaged: dropped, still ours */
    CHECK(radio_ble_handle_event(&ev) && got.conn == 1);

    srp_ble_scan_ev_t se = {.kind = SRP_BLE_SCAN_EV_DONE, .reason = 0, .sent = 4};
    n = srp_ble_scan_ev_put(pl, sizeof(pl), &se);
    srp_frame_t e2 = {.flags = SRP_F_EVENT, .type = SRP_T_BLE_SCAN, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e2) && got.scan == 1 && got.last_scan.kind == 1 && got.last_scan.sent == 4);

    srp_ble_attr_t a = {.kind = SRP_BLE_ATTR_DONE};
    n = srp_ble_attr_put(pl, sizeof(pl), &a);
    srp_frame_t e3 = {.flags = SRP_F_EVENT, .type = SRP_T_BLE_DISCOVER, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e3) && got.attr == 1);

    const uint8_t d[2] = {0xAA, 0xBB};
    srp_ble_value_t v = {.handle = 9, .status = 0, .len = 2, .data = d};
    n = srp_ble_read_ev_put(pl, sizeof(pl), &v);
    srp_frame_t e4 = {.flags = SRP_F_EVENT, .type = SRP_T_BLE_READ, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e4) && got.read == 1 && got.last_value.len == 2 && got.value_copy[1] == 0xBB);
    v.flags = 1;
    n = srp_ble_notify_put(pl, sizeof(pl), &v);
    srp_frame_t e5 = {.flags = SRP_F_EVENT, .type = SRP_T_BLE_NOTIFY, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e5) && got.notify == 1 && got.last_value.flags == 1);
    n = srp_ble_write_ev_put(pl, sizeof(pl), &v);
    srp_frame_t e6 = {.flags = SRP_F_EVENT, .type = SRP_T_BLE_WRITE, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e6) && got.write == 1 && got.last_value.handle == 9);

    srp_mesh_unprov_t u = {.bearer = 1};
    n = srp_mesh_unprov_put(pl, sizeof(pl), &u);
    srp_frame_t e7 = {.flags = SRP_F_EVENT, .type = SRP_T_MESH_UNPROV, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e7) && got.unprov == 1);
    srp_mesh_prov_ev_t pe = {.status = 0, .unicast = 5};
    n = srp_mesh_prov_ev_put(pl, sizeof(pl), &pe);
    srp_frame_t e8 = {.flags = SRP_F_EVENT, .type = SRP_T_MESH_PROV, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e8) && got.prov == 1);
    srp_mesh_ev_t me = {.op = 1, .src = 5, .status = 0xFF};
    n = srp_mesh_ev_put(pl, sizeof(pl), &me, false);
    srp_frame_t e9 = {.flags = SRP_F_EVENT, .type = SRP_T_MESH_CFG, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e9) && got.cfg == 1 && got.last_mesh.status == 0xFF);
    me.flags = SRP_BLE_MESH_UNSOLICITED;
    n = srp_mesh_ev_put(pl, sizeof(pl), &me, true);
    srp_frame_t e10 = {.flags = SRP_F_EVENT, .type = SRP_T_MESH_MSG, .len = (uint16_t)n, .payload = pl};
    CHECK(radio_ble_handle_event(&e10) && got.msg == 1 && got.last_mesh.flags == 1);

    /* not ours: another type, a reply, or a type of the range that has no events */
    srp_frame_t other = {.flags = SRP_F_EVENT, .type = 0x40, .len = (uint16_t)n, .payload = pl};
    CHECK(!radio_ble_handle_event(&other));
    srp_frame_t rep = {.flags = SRP_F_REPLY, .type = SRP_T_MESH_MSG, .len = (uint16_t)n, .payload = pl};
    CHECK(!radio_ble_handle_event(&rep) && got.msg == 1);
    srp_frame_t info = {.flags = SRP_F_EVENT, .type = SRP_T_BLE_INFO, .len = 0, .payload = pl};
    CHECK(!radio_ble_handle_event(&info));
}

int main(void)
{
    test_sizes();
    test_scan();
    test_connect();
    test_attr();
    test_values();
    test_info();
    test_mesh_basic();
    test_mesh_req();
    test_ad();
    test_addr();
    test_calls();
    test_events();
    return DONE();
}
