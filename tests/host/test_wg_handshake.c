/*
 * sapp_wg/wireguard/wireguard.c: a full handshake between two devices and the first data
 * message, compared byte for byte with wg_vectors.h (worked out from the WireGuard paper with
 * Python's own crypto), then the refusals: a tampered packet, a replayed or too-quick
 * initiation, a message for someone else.
 */
#include <stdlib.h>
#include <string.h>
#include "t.h"
#include "wg_vectors.h"
#include "wireguard.h"

/* ---- the platform (wireguard-platform.h), scripted ---- */

static uint8_t s_script[64];
static size_t s_script_len, s_script_pos;
static uint32_t s_now = 10000;
static uint8_t s_ts[12];
static uint32_t s_rng = 0x12345678;

esp_err_t wireguard_platform_init(void)
{
    return ESP_OK;
}

uint32_t wireguard_sys_now(void)
{
    return s_now;
}

/* The scripted bytes first, then a fixed pseudo-random stream. */
void wireguard_random_bytes(void *bytes, size_t size)
{
    uint8_t *b = bytes;
    for (size_t i = 0; i < size; i++) {
        if (s_script_pos < s_script_len) {
            b[i] = s_script[s_script_pos++];
        } else {
            s_rng ^= s_rng << 13;
            s_rng ^= s_rng >> 17;
            s_rng ^= s_rng << 5;
            b[i] = (uint8_t)s_rng;
        }
    }
}

void wireguard_tai64n_now(uint8_t *output)
{
    memcpy(output, s_ts, sizeof(s_ts));
}

bool wireguard_is_under_load(void)
{
    return false;
}

/* The next draws: an ephemeral private key (32 bytes), then a session index (4, little-endian). */
static void script(const uint8_t eph[32], uint32_t index)
{
    memcpy(s_script, eph, 32);
    for (int i = 0; i < 4; i++) {
        s_script[32 + i] = (uint8_t)(index >> (8 * i));
    }
    s_script_len = 36;
    s_script_pos = 0;
}

int main(void)
{
    wireguard_init();
    struct wireguard_device *a = calloc(1, sizeof(*a)), *b = calloc(1, sizeof(*b)), *x = calloc(1, sizeof(*x));
    CHECK(wireguard_device_init(a, WGV_SI) && !memcmp(a->public_key, WGV_SI_PUB, 32));
    CHECK(wireguard_device_init(b, WGV_SR) && !memcmp(b->public_key, WGV_SR_PUB, 32));
    struct wireguard_peer *pa = peer_alloc(a);      /* a's view of b */
    CHECK(pa && wireguard_peer_init(a, pa, b->public_key, WGV_PSK));
    struct wireguard_peer *pb = peer_alloc(b);      /* b's view of a */
    CHECK(pb && wireguard_peer_init(b, pb, a->public_key, WGV_PSK));

    /* 1. a -> b: initiation */
    memcpy(s_ts, WGV_TS, sizeof(s_ts));
    script(WGV_EI_RAW, WGV_II);
    struct message_handshake_initiation mi;
    CHECK(sizeof(mi) == sizeof(WGV_INIT));
    CHECK(wireguard_create_handshake_initiation(a, pa, &mi));
    CHECK(!memcmp(&mi, WGV_INIT, sizeof(mi)));
    CHECK(wireguard_get_message_type((const uint8_t *)&mi, sizeof(mi)) == MESSAGE_HANDSHAKE_INITIATION);
    CHECK(wireguard_check_mac1(b, (const uint8_t *)&mi, sizeof(mi) - 32, mi.mac1));
    CHECK(!wireguard_check_mac1(a, (const uint8_t *)&mi, sizeof(mi) - 32, mi.mac1));   /* not for a */
    CHECK(wireguard_process_initiation_message(b, &mi) == pb);

    /* 2. b -> a: response */
    script(WGV_ER_RAW, WGV_IR);
    struct message_handshake_response mr;
    CHECK(sizeof(mr) == sizeof(WGV_RESP));
    CHECK(wireguard_create_handshake_response(b, pb, &mr));
    CHECK(!memcmp(&mr, WGV_RESP, sizeof(mr)));
    wireguard_start_session(pb, false);
    CHECK(wireguard_check_mac1(a, (const uint8_t *)&mr, sizeof(mr) - 32, mr.mac1));
    CHECK(peer_lookup_by_handshake(a, mr.receiver) == pa);
    CHECK(wireguard_process_handshake_response(a, pa, &mr));
    wireguard_start_session(pa, true);

    /* 3. transport keys and the first data message */
    struct wireguard_keypair *ka = &pa->curr_keypair;
    CHECK(ka->valid && ka->initiator && ka->remote_index == WGV_IR && ka->local_index == WGV_II);
    CHECK(!memcmp(ka->sending_key, WGV_T_SEND_I, 32) && !memcmp(ka->receiving_key, WGV_T_RECV_I, 32));
    uint8_t pkt[sizeof(WGV_PLAIN) + 16], back[sizeof(WGV_PLAIN)];
    wireguard_encrypt_packet(pkt, WGV_PLAIN, sizeof(WGV_PLAIN), ka);
    CHECK(sizeof(pkt) == sizeof(WGV_DATA) && !memcmp(pkt, WGV_DATA, sizeof(pkt)));
    CHECK(ka->sending_counter == 1);
    struct wireguard_keypair *kb = get_peer_keypair_for_idx(pb, WGV_IR);
    CHECK(kb != NULL);
    if (kb) {
        CHECK(!memcmp(kb->receiving_key, WGV_T_SEND_I, 32) && !memcmp(kb->sending_key, WGV_T_RECV_I, 32));
        CHECK(wireguard_decrypt_packet(back, pkt, sizeof(pkt), 0, kb) && !memcmp(back, WGV_PLAIN, sizeof(back)));
        CHECK(wireguard_check_replay(kb, 0));           /* first time: fresh */
        CHECK(!wireguard_check_replay(kb, 0));          /* again: a replay */
        pkt[20] ^= 1;
        CHECK(!wireguard_decrypt_packet(back, pkt, sizeof(pkt), 0, kb));  /* tampered */
        pkt[20] ^= 1;
        CHECK(!wireguard_decrypt_packet(back, pkt, sizeof(pkt), 1, kb));  /* wrong counter */
    }

    /* 4. refusals */
    s_now += 2000;
    CHECK(wireguard_process_initiation_message(b, &mi) == NULL);        /* same timestamp: replay */
    s_ts[11]++;
    script(WGV_EI_RAW, 0x01020304);
    struct message_handshake_initiation m2;
    CHECK(wireguard_create_handshake_initiation(a, pa, &m2));
    CHECK(wireguard_process_initiation_message(b, &m2) == pb);          /* newer timestamp: fine */
    s_ts[11]++;
    script(WGV_EI_RAW, 0x01020305);
    CHECK(wireguard_create_handshake_initiation(a, pa, &m2));
    CHECK(wireguard_process_initiation_message(b, &m2) == NULL);        /* again within 500 ms */
    s_now += 600;
    CHECK(wireguard_process_initiation_message(b, &m2) == pb);          /* after 500 ms: fine */

    /* a third device b does not know is refused, and a's response check rejects b's mac on garbage */
    uint8_t xk[32];
    memcpy(xk, WGV_PSK, 32);
    CHECK(wireguard_device_init(x, xk));
    struct wireguard_peer *px = peer_alloc(x);
    CHECK(px && wireguard_peer_init(x, px, b->public_key, NULL));
    s_ts[11]++;
    struct message_handshake_initiation m3;
    CHECK(wireguard_create_handshake_initiation(x, px, &m3));
    CHECK(wireguard_check_mac1(b, (const uint8_t *)&m3, sizeof(m3) - 32, m3.mac1));  /* addressed to b */
    s_now += 600;
    CHECK(wireguard_process_initiation_message(b, &m3) == NULL);        /* but b has no such peer */
    mr.ephemeral[0] ^= 1;
    CHECK(!wireguard_check_mac1(a, (const uint8_t *)&mr, sizeof(mr) - 32, mr.mac1));

    free(a);
    free(b);
    free(x);
    return DONE();
}
