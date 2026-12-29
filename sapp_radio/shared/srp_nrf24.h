/*
 * Sentinel radio protocol: the nRF24 2.4 GHz module on the C5 (types 0x58-0x5F).
 *
 * The full set carries an Ebyte E01-2G4M27SX: a Nordic nRF24L01+ with a PA and an LNA. It covers
 * 2400 to 2525 MHz in 126 channels of 1 MHz (channel 0 to 125). The module has no pins for the PA
 * and LNA: CE high turns the LNA on too. The chip's RF_PWR settings of -18, -12, -6 and 0 dBm
 * give about 14, 22, 25 and 27 dBm out of the module. The C5 drives it over SPI
 * (firmware/c5_radio/main/mod_nrf24.c). SRP_CAP_NRF24 in the hello says the chip answered its
 * probe. Register map and timing: Nordic's nRF24L01+ Product Specification v1.0.
 *
 * One job runs at a time: a scan, packet receive, a carrier watch or a transmit. Starting a job
 * stops the one before. Every job sends its data as events of its own type. The chip's IRQ line is
 * not wired, so the C5 polls its STATUS register.
 *
 * Payloads, little-endian.
 *
 *   SRP_T_NRF_INFO    request empty. reply srp_nrf_info_t.
 *   SRP_T_NRF_CONFIG  request srp_nrf_cfg_t. reply srp_nrf_cfg_t with the values in use.
 *                     Applies to the packet job and to transmit (the scan and the carrier watch
 *                     take the channel from their own request); stops the current job.
 *   SRP_T_NRF_SCAN    request srp_nrf_scan_t. reply empty. events: srp_nrf_row_t, one per sweep.
 *   SRP_T_NRF_PACKETS request u8 on. reply empty. events: srp_nrf_packet_t, one per packet.
 *   SRP_T_NRF_CARRIER request srp_nrf_carrier_req_t. reply empty. events: srp_nrf_carrier_t, a
 *                     batch of carrier readings on one channel (for the signal hunter).
 *   SRP_T_NRF_TX      request srp_nrf_tx_t. reply empty once the transmit is checked and queued;
 *                     SRP_ERR_DENIED (with the reason) when the region does not allow it.
 *                     event: srp_nrf_txdone_t when it has been sent.
 *   SRP_T_NRF_STOP    request empty. reply empty. Stops the current job; the chip powers down.
 *   SRP_T_NRF_LINK    request u8 op, then the op's part (see "ESB link" below). events:
 *                     srp_nrf_link_ev_t, acknowledgement payloads and link counters.
 *
 * Plain C with no ESP-IDF dependency: both ends compile this file and tests/host checks it.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SRP_T_NRF_INFO    = 0x58,
    SRP_T_NRF_CONFIG  = 0x59,
    SRP_T_NRF_SCAN    = 0x5A,
    SRP_T_NRF_PACKETS = 0x5B,
    SRP_T_NRF_CARRIER = 0x5C,
    SRP_T_NRF_TX      = 0x5D,
    SRP_T_NRF_STOP    = 0x5E,
    SRP_T_NRF_LINK    = 0x5F,
};

#define SRP_NRF_CH_MAX      125u    /* channels 0 to 125: 2400 + channel MHz */
#define SRP_NRF_CHANNELS    126u
#define SRP_NRF_PAYLOAD_MAX 32u     /* the chip's FIFO payload */

/* Air data rate (srp_nrf_cfg_t.rate). */
typedef enum {
    SRP_NRF_1M   = 0,               /* 1 Mbit/s */
    SRP_NRF_2M   = 1,               /* 2 Mbit/s */
    SRP_NRF_250K = 2,               /* 250 kbit/s */
} srp_nrf_rate_t;

#define SRP_NRF_F_AUTOACK 0x01u     /* auto-acknowledge (needs CRC) */
#define SRP_NRF_F_DYNPD   0x02u     /* dynamic payload length */
#define SRP_NRF_F_PIPE1   0x04u     /* receive pipe 1 on, at addr1 */

typedef struct {
    uint8_t channel;                /* 0 to 125 */
    uint8_t rate;                   /* srp_nrf_rate_t */
    int8_t tx_dbm;                  /* chip output: -18, -12, -6 or 0 dBm (the module's PA adds about 32 dB) */
    uint8_t addr_width;             /* 3 to 5 bytes */
    uint8_t addr[5];                /* TX address and receive pipe 0; the first addr_width bytes are used,
                                       least significant byte first (the order the chip's registers take) */
    uint8_t crc;                    /* 0 off, 1 or 2 bytes; auto-acknowledge needs it */
    uint8_t payload_len;            /* 1 to 32 bytes; 0: dynamic payload length */
    uint8_t flags;                  /* SRP_NRF_F_*; the payload length is dynamic when payload_len is 0
                                       or SRP_NRF_F_DYNPD is set */
    uint8_t retries;                /* automatic retransmits, 0 to 15 */
    uint16_t retry_us;              /* wait for the acknowledgement: 250 to 4000, steps of 250 */
    uint8_t addr1[5];               /* receive pipe 1's address (SRP_NRF_F_PIPE1), same byte order */
} srp_nrf_cfg_t;
#define SRP_NRF_CFG_LEN 20u

typedef struct {
    uint8_t plus;                   /* 1 when the nRF24L01+ register test passed */
    uint8_t status;                 /* the chip's STATUS register */
    uint8_t job;                    /* the type of the running job (SRP_T_NRF_*), 0 when idle */
    uint8_t rf_ch;                  /* RF_CH, RF_SETUP and CONFIG as the chip holds them */
    uint8_t rf_setup;
    uint8_t config;
    uint32_t packets;               /* received since the C5 started */
    uint32_t tx_ok;                 /* transmitted without a failure (TX_DS) */
    uint32_t tx_fail;               /* given up: no acknowledgement after all retries, or no answer */
} srp_nrf_info_t;
#define SRP_NRF_INFO_LEN 18u

typedef struct {
    uint8_t first;                  /* channels first to last, last <= 125 */
    uint8_t last;
    uint16_t dwell_us;              /* time in receive on each channel before the reading, 0: 200; the C5
                                       raises anything below 170 (the chip's RPD needs that long) */
    uint8_t samples;                /* passes over the channels per sweep, 1 to 255 */
    uint16_t repeat;                /* sweeps to run; 0 until stopped */
} srp_nrf_scan_t;
#define SRP_NRF_SCAN_LEN 7u

#define SRP_NRF_ROW_HDR 5u
typedef struct {
    uint16_t sweep;                 /* sweep number, counting from 0 */
    uint8_t first;                  /* channel of the first count */
    uint8_t n;                      /* channels here */
    uint8_t samples;                /* passes in this sweep */
    const uint8_t *hits;            /* n counts: the passes in which RPD (a carrier above -64 dBm) was set */
} srp_nrf_row_t;

#define SRP_NRF_PACKET_HDR 7u
typedef struct {
    uint32_t t_ms;                  /* C5 time when the packet was read */
    uint8_t pipe;                   /* receive pipe, 0 to 5 */
    uint8_t rpd;                    /* RPD when the packet was read: 1 above -64 dBm */
    uint8_t len;                    /* 1 to 32 */
    const uint8_t *data;
} srp_nrf_packet_t;

#define SRP_NRF_CARRIER_MAX 500u    /* readings per event */
typedef struct {
    uint8_t channel;
    uint16_t interval_ms;           /* 1 to 1000 */
    uint16_t batch;                 /* intervals per event, 1 to SRP_NRF_CARRIER_MAX */
    uint8_t samples;                /* RPD samples per interval, spread over it, 1 to 255 */
} srp_nrf_carrier_req_t;
#define SRP_NRF_CARRIER_REQ_LEN 6u

#define SRP_NRF_CARRIER_HDR 8u
typedef struct {
    uint32_t t_ms;                  /* C5 time of the first interval */
    uint8_t channel;
    uint8_t samples;                /* samples per interval */
    uint16_t n;                     /* intervals here */
    const uint8_t *hits;            /* n counts: samples with RPD set in each interval */
} srp_nrf_carrier_t;

#define SRP_NRF_TXF_NOACK 0x01u     /* send without asking for an acknowledgement */

#define SRP_NRF_TX_HDR 6u
typedef struct {
    uint16_t repeat;                /* times to send; 0 and 1 both send once */
    uint16_t gap_ms;                /* between repeats */
    uint8_t flags;                  /* SRP_NRF_TXF_* */
    uint8_t len;                    /* 1 to 32 */
    const uint8_t *data;
} srp_nrf_tx_t;

typedef struct {
    uint16_t sent;                  /* packets transmitted, lost ones included */
    uint16_t acked;                 /* of those, acknowledged (only counts when one was asked for) */
    uint16_t retries;               /* retransmits, the sum of the chip's ARC_CNT */
    uint16_t lost;                  /* no acknowledgement after all retries, or no answer from the chip */
} srp_nrf_txdone_t;
#define SRP_NRF_TXDONE_LEN 8u

size_t srp_nrf_cfg_put(uint8_t *out, size_t cap, const srp_nrf_cfg_t *c);
bool srp_nrf_cfg_get(const uint8_t *in, size_t len, srp_nrf_cfg_t *c);
size_t srp_nrf_info_put(uint8_t *out, size_t cap, const srp_nrf_info_t *i);
bool srp_nrf_info_get(const uint8_t *in, size_t len, srp_nrf_info_t *i);
size_t srp_nrf_scan_put(uint8_t *out, size_t cap, const srp_nrf_scan_t *s);
bool srp_nrf_scan_get(const uint8_t *in, size_t len, srp_nrf_scan_t *s);
size_t srp_nrf_carrier_req_put(uint8_t *out, size_t cap, const srp_nrf_carrier_req_t *r);
bool srp_nrf_carrier_req_get(const uint8_t *in, size_t len, srp_nrf_carrier_req_t *r);
size_t srp_nrf_txdone_put(uint8_t *out, size_t cap, const srp_nrf_txdone_t *d);
bool srp_nrf_txdone_get(const uint8_t *in, size_t len, srp_nrf_txdone_t *d);

/* Events and requests with a variable part: _put writes the header and copies the values; _get
 * points into in. */
size_t srp_nrf_row_put(uint8_t *out, size_t cap, const srp_nrf_row_t *r, const uint8_t *hits);
bool srp_nrf_row_get(const uint8_t *in, size_t len, srp_nrf_row_t *r);
size_t srp_nrf_packet_put(uint8_t *out, size_t cap, const srp_nrf_packet_t *p);
bool srp_nrf_packet_get(const uint8_t *in, size_t len, srp_nrf_packet_t *p);
size_t srp_nrf_carrier_put(uint8_t *out, size_t cap, const srp_nrf_carrier_t *r, const uint8_t *hits);
bool srp_nrf_carrier_get(const uint8_t *in, size_t len, srp_nrf_carrier_t *r);
size_t srp_nrf_tx_put(uint8_t *out, size_t cap, const srp_nrf_tx_t *t);
bool srp_nrf_tx_get(const uint8_t *in, size_t len, srp_nrf_tx_t *t);

/* Range checks. Each returns NULL when the values are usable, or a short reason (at most 47
 * characters, so it fits the C5's error text). */
const char *srp_nrf_cfg_check(const srp_nrf_cfg_t *c);
const char *srp_nrf_scan_check(const srp_nrf_scan_t *s);
const char *srp_nrf_carrier_check(const srp_nrf_carrier_req_t *r);
const char *srp_nrf_txreq_check(const srp_nrf_tx_t *t);

/* True when the payload length is dynamic. */
static inline bool srp_nrf_dynamic(const srp_nrf_cfg_t *c)
{
    return c->payload_len == 0 || (c->flags & SRP_NRF_F_DYNPD);
}

/* --- The chip's registers (the C5 writes them) --- */

typedef struct {
    uint8_t config;                 /* CONFIG 0x00 */
    uint8_t en_aa;                  /* EN_AA 0x01 */
    uint8_t en_rxaddr;              /* EN_RXADDR 0x02 */
    uint8_t setup_aw;               /* SETUP_AW 0x03 */
    uint8_t setup_retr;             /* SETUP_RETR 0x04 */
    uint8_t rf_ch;                  /* RF_CH 0x05 */
    uint8_t rf_setup;               /* RF_SETUP 0x06 */
    uint8_t rx_pw_p0;               /* RX_PW_P0 0x11 */
    uint8_t rx_pw_p1;               /* RX_PW_P1 0x12 */
    uint8_t dynpd;                  /* DYNPD 0x1C */
    uint8_t feature;                /* FEATURE 0x1D */
    uint8_t addr_len;               /* bytes of each address below that the chip uses */
    uint8_t tx_addr[5];             /* TX_ADDR 0x10 */
    uint8_t rx_addr_p0[5];          /* RX_ADDR_P0 0x0A: the same as TX_ADDR, for the acknowledgement */
    uint8_t rx_addr_p1[5];          /* RX_ADDR_P1 0x0B */
} srp_nrf_regs_t;

/* CONFIG bits */
#define SRP_NRF_CONFIG_EN_CRC  0x08u
#define SRP_NRF_CONFIG_CRCO    0x04u
#define SRP_NRF_CONFIG_PWR_UP  0x02u
#define SRP_NRF_CONFIG_PRIM_RX 0x01u

/* Build the register image for a configuration, for receive (rx) or transmit. CONFIG has PWR_UP
 * set and masks none of the IRQ bits (the line is not wired). FEATURE always has EN_DYN_ACK, so
 * a transmit without acknowledgement works. Returns NULL, or the reason the configuration is
 * unusable. */
const char *srp_nrf_build(const srp_nrf_cfg_t *c, bool rx, srp_nrf_regs_t *out);

/* --- Transmit rules ---
 *
 * US/Canada (FCC Part 15.247 digital modulation, ISED RSS-247): 1 Mbit/s on channel 4 to 76 or
 * 2 Mbit/s on channel 6 to 70, at the chip's lowest setting (-18 dBm); 250 kbit/s does not
 * transmit. Licensed Laboratory: any channel 0 to 125, any rate, any power. Any other region:
 * refused. There is no timing rule. The Radio region task may tighten these.
 *
 * Power: -18 dBm is still about +14 dBm out of the E01's PA. That is well under 15.247's 1 W but
 * far over 15.249's 50 mV/m at 3 m (about -1.2 dBm EIRP), so the signal must count as digital
 * modulation, which needs a 6 dB bandwidth of at least 500 kHz: 1 and 2 Mbit/s GFSK give that,
 * 250 kbit/s may not.
 *
 * Channels: 2483.5 to 2500 MHz is a restricted band (15.205/15.209: 54 dBuV/m average at 3 m,
 * about -41 dBm EIRP), so emissions there must be about 55 dB under a +14 dBm carrier. The chip's
 * own adjacent-channel figures are -20 dBc at 2 MHz and -40 dBc at 4 MHz for 1 Mbit/s (4 and
 * 8 MHz at 2 Mbit/s), before the PA adds regrowth; reaching -55 dBc takes about 5.5 MHz at
 * 1 Mbit/s and 11 MHz at 2 Mbit/s, which gives channel 76 (2476 MHz, 7.5 MHz from the edge) and
 * channel 70 (2470 MHz, 13.5 MHz). At the bottom, 15.247(d) wants emissions below 2400 MHz 20 dB
 * under the in-band level, which channel 2 at 1 Mbit/s just meets with no margin: channel 4 at
 * 1 Mbit/s and 6 at 2 Mbit/s keep two of the chip's adjacent-channel steps. A bench band-edge
 * measurement can widen these. The module has no FCC ID of its own. */
#define SRP_NRF_USCA_1M_LO_CH   4u
#define SRP_NRF_USCA_1M_HI_CH   76u
#define SRP_NRF_USCA_2M_LO_CH   6u
#define SRP_NRF_USCA_2M_HI_CH   70u
#define SRP_NRF_USCA_MAX_DBM    (-18)

/* --- ESB link (SRP_T_NRF_LINK) ---
 *
 * The C5 runs the chip as an Enhanced ShockBurst primary transmitter that keeps a link to one
 * device, the way a Bitcraze Crazyradio talks to a Crazyflie: it sends the packets the Tab5
 * queues and, while none wait, a short poll packet; each acknowledgement's payload (the
 * device's data) comes back in SRP_T_NRF_LINK events. It polls again at once after an
 * acknowledgement that carried data or after sending a queued packet (more is likely to
 * follow), else every idle_ms.
 *
 * The link uses the CONFIG's channel, rate, power, address, CRC, retries and retry_us, and
 * always runs with auto-acknowledge, dynamic payload length and acknowledgement payloads on
 * pipe 0 (srp_nrf_build_link). The wait for an acknowledgement must leave room for a 32-byte
 * payload: retry_us >= 500 at 1 and 2 Mbit/s, >= 1500 at 250 kbit/s. The transmit rules
 * apply (srp_nrf_tx_check). A queued packet whose acknowledgement does not come after the
 * chip's retries is sent again, unchanged (same packet ID, so the device drops a copy it
 * already has), up to `resend` more times, then counted lost. A lost poll is just counted.
 *
 *   request: u8 op, then
 *     SRP_NRF_LINK_STOP   nothing. reply empty. (SRP_T_NRF_STOP, a CONFIG or another job also
 *                         end the link.)
 *     SRP_NRF_LINK_START  srp_nrf_link_t. reply empty; SRP_ERR_DENIED when the region does not
 *                         allow the CONFIG, SRP_ERR_BAD_PAYLOAD for bad values.
 *     SRP_NRF_LINK_SEND   u8 len (1..32), then the packet. reply u8: free queue slots after it.
 *                         SRP_ERR_BUSY when the queue is full, SRP_ERR_MODE when no link runs.
 *   event: SRP_NRF_LINK_EV_HDR bytes (srp_nrf_link_ev_t), then n records of u8 flags, u8 len
 *          (1..32), len bytes: the acknowledgement payloads, oldest first. An event goes out
 *          when payloads have waited 2 ms, when the next would not fit, every 100 ms with the
 *          counters alone, and once when the link ends (SRP_NRF_LINKE_STOPPED). */
enum { SRP_NRF_LINK_STOP = 0, SRP_NRF_LINK_START = 1, SRP_NRF_LINK_SEND = 2 };

typedef struct {
    uint16_t idle_ms;               /* poll gap while nothing waits and the last ack was empty, 0..1000 */
    uint8_t resend;                 /* more attempts for a queued packet after the chip's retries, 0..15 */
    uint8_t poll_len;               /* 1..4 */
    uint8_t poll[4];                /* the poll packet (a Crazyflie: 0xFF, the CRTP null packet) */
} srp_nrf_link_t;
#define SRP_NRF_LINK_LEN 8u
#define SRP_NRF_LINK_QUEUE 16u      /* uplink packets the C5 holds */

#define SRP_NRF_LINK_EV_HDR 16u
#define SRP_NRF_LINKE_STOPPED 0x01u /* the link ended: this is its last event */
#define SRP_NRF_LINKR_POLL 0x01u    /* the record answered a poll (else a queued packet) */
typedef struct {
    uint32_t t_ms;                  /* C5 time */
    uint16_t sent;                  /* packets sent since the previous event, polls included */
    uint16_t acked;                 /* of those, acknowledged */
    uint16_t retries;               /* retransmits (the chip's ARC_CNT, summed) */
    uint16_t lost;                  /* given up: polls after the chip's retries, queued packets after resends */
    uint8_t queue_free;             /* free uplink slots now */
    uint8_t n;                      /* records */
    uint8_t flags;                  /* SRP_NRF_LINKE_* */
    const uint8_t *recs;            /* _get: the records; _put: ignored */
    size_t recs_len;
} srp_nrf_link_ev_t;
typedef struct {
    uint8_t flags;                  /* SRP_NRF_LINKR_* */
    uint8_t len;                    /* 1..32 */
    const uint8_t *data;
} srp_nrf_link_rec_t;

size_t srp_nrf_link_put(uint8_t *out, size_t cap, const srp_nrf_link_t *l);
bool srp_nrf_link_get(const uint8_t *in, size_t len, srp_nrf_link_t *l);
/* NULL when usable, else the reason. */
const char *srp_nrf_link_check(const srp_nrf_link_t *l);
/* The event header (the records follow it in out; the caller writes them, see
 * srp_nrf_link_rec_put). _get checks that the n records fill the rest exactly. */
size_t srp_nrf_link_ev_put(uint8_t *out, size_t cap, const srp_nrf_link_ev_t *ev);
bool srp_nrf_link_ev_get(const uint8_t *in, size_t len, srp_nrf_link_ev_t *ev);
/* Append one record at out + *off; false (nothing written) when it does not fit in cap. */
bool srp_nrf_link_rec_put(uint8_t *out, size_t cap, size_t *off, const srp_nrf_link_rec_t *r);
/* Iterate: size_t off = 0; srp_nrf_link_rec_t r; while (srp_nrf_link_rec_next(&ev, &off, &r)) { ... } */
bool srp_nrf_link_rec_next(const srp_nrf_link_ev_t *ev, size_t *off, srp_nrf_link_rec_t *r);
/* The register image of the link for this configuration: auto-acknowledge, dynamic payload
 * length and acknowledgement payloads on pipe 0, transmit mode. NULL, or why it is unusable
 * (including a retry wait too short for a 32-byte acknowledgement payload). */
const char *srp_nrf_build_link(const srp_nrf_cfg_t *c, srp_nrf_regs_t *out);

/* Can this configuration transmit in this region? NULL when it may, else the reason. */
const char *srp_nrf_tx_check(uint8_t region, const srp_nrf_cfg_t *c);
/* Can this configuration receive in this region? Receiving with SRP_NRF_F_AUTOACK sends
 * acknowledgements, so it must pass the transmit rules; without it, only the configuration check
 * applies. NULL when it may, else the reason. */
const char *srp_nrf_rx_check(uint8_t region, const srp_nrf_cfg_t *c);
/* Does a job of this type, with the configuration it was checked with, transmit? Then it was
 * checked under one region and must end when the region changes: transmit, carrier and link
 * jobs, and a packets job with SRP_NRF_F_AUTOACK (it acknowledges each packet; see
 * srp_nrf_rx_check). A packets job without it only listens and may run on. */
bool srp_nrf_job_gated(uint8_t type, const srp_nrf_cfg_t *c);

#ifdef __cplusplus
}
#endif
