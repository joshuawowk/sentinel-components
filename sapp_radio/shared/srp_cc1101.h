/*
 * Sentinel radio protocol: the CC1101 sub-GHz module on the C5 (types 0x50-0x57).
 *
 * The full set carries an Ebyte E07-433M20S: a TI CC1101 with a PA and an LNA, rated 425 to
 * 450.5 MHz (the chip tunes 300-348, 387-464 and 779-928 MHz; receive outside the module's rating
 * works with less sensitivity). The C5 drives it over SPI (firmware/c5_radio/main/mod_cc1101.c).
 * SRP_CAP_CC1101 in the hello says the chip answered its probe.
 *
 * One job runs at a time: a sweep, packet receive, pulse capture, an RSSI stream or a transmit.
 * Starting a job stops the one before. Every job sends its data as events of its own type.
 *
 * Payloads, little-endian; dBm values are signed 16-bit in half-dB steps (dbm_x2).
 *
 *   SRP_T_CC_INFO    request empty. reply srp_cc_info_t.
 *   SRP_T_CC_CONFIG  request srp_cc_cfg_t. reply srp_cc_cfg_t with the values the chip will
 *                    really use (frequency, rate, deviation and filter are rounded to its steps).
 *                    Applies to the packet and pulse jobs and to transmit; stops the current job.
 *   SRP_T_CC_SWEEP   request srp_cc_sweep_t. reply empty. events: srp_cc_row_t, one or more per
 *                    sweep (each carries up to SRP_CC_ROW_MAX points).
 *   SRP_T_CC_PACKETS request u8 on. reply empty. events: srp_cc_packet_t, one per packet.
 *   SRP_T_CC_PULSES  request srp_cc_pulses_req_t. reply empty. events: srp_cc_pulses_t, one per
 *                    burst of on-off keying (the chip's demodulated output, timed by the C5).
 *   SRP_T_CC_RSSI    request srp_cc_rssi_req_t. reply empty. events: srp_cc_rssi_t, a batch of
 *                    readings at one frequency.
 *   SRP_T_CC_TX      request srp_cc_tx_t. reply empty once the transmit is checked and queued;
 *                    SRP_ERR_DENIED (with the reason) when the region does not allow it.
 *                    event: srp_cc_txdone_t when it has been sent.
 *   SRP_T_CC_STOP    request empty. reply empty. Stops the current job; the chip goes idle.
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
    SRP_T_CC_INFO    = 0x50,
    SRP_T_CC_CONFIG  = 0x51,
    SRP_T_CC_SWEEP   = 0x52,
    SRP_T_CC_PACKETS = 0x53,
    SRP_T_CC_PULSES  = 0x54,
    SRP_T_CC_RSSI    = 0x55,
    SRP_T_CC_TX      = 0x56,
    SRP_T_CC_STOP    = 0x57,
};

#define SRP_CC_XOSC_HZ  26000000u   /* the E07's crystal */

/* Modulation (the chip's MOD_FORMAT values). */
typedef enum {
    SRP_CC_2FSK = 0,
    SRP_CC_GFSK = 1,
    SRP_CC_OOK  = 3,                /* ASK/OOK */
    SRP_CC_4FSK = 4,
    SRP_CC_MSK  = 7,
} srp_cc_mod_t;

/* Sync word detection (the chip's SYNC_MODE values). */
typedef enum {
    SRP_CC_SYNC_NONE    = 0,        /* no preamble/sync: receive everything (needs carrier sense) */
    SRP_CC_SYNC_15_16   = 1,
    SRP_CC_SYNC_16_16   = 2,
    SRP_CC_SYNC_30_32   = 3,        /* the 16-bit word twice */
    SRP_CC_SYNC_CS      = 4,        /* no sync word, carrier sense above threshold */
    SRP_CC_SYNC_15_16CS = 5,
    SRP_CC_SYNC_16_16CS = 6,
    SRP_CC_SYNC_30_32CS = 7,
} srp_cc_sync_t;

typedef enum {
    SRP_CC_LEN_FIXED    = 0,        /* pkt_len bytes */
    SRP_CC_LEN_VARIABLE = 1,        /* first byte is the length, up to pkt_len */
} srp_cc_len_t;

#define SRP_CC_F_CRC        0x01u   /* the chip's CRC-16 on transmit, checked on receive */
#define SRP_CC_F_WHITEN     0x02u   /* data whitening */
#define SRP_CC_F_MANCHESTER 0x04u
#define SRP_CC_F_FEC        0x08u   /* forward error correction with interleaving (fixed length) */
#define SRP_CC_F_CRC_DROP   0x10u   /* drop packets whose CRC fails instead of reporting them */

#define SRP_CC_PKT_MAX      1024u   /* longest packet the C5 handles (the FIFO is refilled) */

typedef struct {
    uint32_t freq_hz;
    uint8_t mod;                    /* srp_cc_mod_t */
    uint32_t rate_bps;              /* symbol rate, about 25 to 500000 */
    uint32_t dev_hz;                /* FSK deviation, about 1600 to 380000 */
    uint32_t rxbw_hz;               /* receive filter, 58000 to 812000 */
    uint8_t sync_mode;              /* srp_cc_sync_t */
    uint16_t sync_word;             /* sent and matched most significant byte first */
    uint8_t len_mode;               /* srp_cc_len_t */
    uint16_t pkt_len;               /* fixed length, or the longest variable one; <= SRP_CC_PKT_MAX */
    uint8_t flags;                  /* SRP_CC_F_* */
    uint8_t preamble;               /* preamble bytes: 2, 3, 4, 6, 8, 12, 16 or 24 */
    int8_t tx_dbm;                  /* chip output: SRP_CC_TX_MIN, -30, -20, -15, -10, 0, 5, 7, 10 dBm */
} srp_cc_cfg_t;
#define SRP_CC_CFG_LEN 26u

typedef struct {
    uint8_t partnum;                /* 0x00 on a CC1101 */
    uint8_t version;                /* 0x14 (or 0x04, 0x17) */
    uint8_t job;                    /* the type of the running job (SRP_T_CC_*), 0 when idle */
    uint8_t marcstate;              /* the chip's state machine */
    uint32_t freq_hz;               /* configured frequency */
    uint32_t rated_lo_hz;           /* the module's rating: 425000000 for the E07-433M20S */
    uint32_t rated_hi_hz;           /* 450500000 */
    uint32_t packets;               /* since the C5 started */
    uint32_t bursts;
    uint32_t tx_count;
} srp_cc_info_t;
#define SRP_CC_INFO_LEN 28u

typedef struct {
    uint32_t start_hz;
    uint32_t step_hz;               /* >= 1000 */
    uint16_t count;                 /* points, 1 to SRP_CC_SWEEP_MAX */
    uint16_t dwell_us;              /* time on each point before the reading, 0: the C5 picks */
    uint32_t rxbw_hz;               /* receive filter during the sweep */
    uint16_t repeat;                /* sweeps to run; 0 until stopped */
} srp_cc_sweep_t;
#define SRP_CC_SWEEP_LEN 18u
#define SRP_CC_SWEEP_MAX 2000u

#define SRP_CC_ROW_HDR 16u
#define SRP_CC_ROW_MAX 1000u        /* points per event */
typedef struct {
    uint16_t sweep;                 /* sweep number, counting from 0 */
    uint32_t start_hz;              /* the sweep's start and step */
    uint32_t step_hz;
    uint16_t total;                 /* points in the whole sweep */
    uint16_t first;                 /* index of the first point here */
    uint16_t n;                     /* points here */
    const uint8_t *dbm_x2;          /* n signed 16-bit values; read with srp_cc_row_dbm_x2() */
} srp_cc_row_t;

#define SRP_CC_PACKET_HDR 10u
typedef struct {
    uint32_t t_ms;                  /* C5 time at the end of the packet */
    int16_t rssi_x2;
    uint8_t lqi;                    /* link quality indicator, lower is better */
    uint8_t crc_ok;                 /* 1 good, 0 bad, 2 not checked */
    uint16_t len;
    const uint8_t *data;
} srp_cc_packet_t;

typedef struct {
    uint32_t freq_hz;               /* 0: keep the configured frequency */
    uint32_t rxbw_hz;               /* 0: keep the configured filter */
    int16_t squelch_x2;             /* bursts start only above this level (half dB); 0: the C5 picks */
    uint16_t min_pulse_us;          /* shorter pulses or gaps are glitches; 0: 30 us */
    uint16_t end_gap_us;            /* a gap this long ends the burst; 0: 10000 us */
    uint16_t min_pulses;            /* shorter bursts are dropped; 0: 16 */
} srp_cc_pulses_req_t;
#define SRP_CC_PULSES_REQ_LEN 16u

#define SRP_CC_PULSES_HDR 12u
#define SRP_CC_PULSES_MAX 1000u
typedef struct {
    uint32_t t_ms;                  /* C5 time at the start of the burst */
    uint32_t freq_hz;
    int16_t rssi_x2;                /* level during the burst */
    uint16_t n;                     /* durations: pulse (carrier on) first, then gap, pulse, ... */
    const uint8_t *us;              /* n unsigned 16-bit microsecond values; srp_cc_pulse_us() */
} srp_cc_pulses_t;

typedef struct {
    uint32_t freq_hz;               /* 0: the configured frequency */
    uint32_t rxbw_hz;               /* 0: the configured filter */
    uint16_t interval_ms;           /* time between readings, 1 to 1000 */
    uint16_t batch;                 /* readings per event, 1 to SRP_CC_RSSI_MAX */
} srp_cc_rssi_req_t;
#define SRP_CC_RSSI_REQ_LEN 12u

#define SRP_CC_RSSI_HDR 12u
#define SRP_CC_RSSI_MAX 500u
typedef struct {
    uint32_t t_ms;                  /* C5 time of the first reading */
    uint32_t freq_hz;
    uint16_t interval_ms;
    uint16_t n;
    const uint8_t *dbm_x2;
} srp_cc_rssi_t;

#define SRP_CC_TX_HDR 6u
typedef struct {
    uint16_t repeat;                /* times to send; 0 and 1 both send once */
    uint16_t gap_ms;                /* between repeats */
    uint16_t len;                   /* <= SRP_CC_PKT_MAX; with variable length, without the length byte */
    const uint8_t *data;
} srp_cc_tx_t;

typedef struct {
    uint16_t sent;
    uint16_t len;
    uint32_t air_ms;                /* time on air of all repeats */
} srp_cc_txdone_t;
#define SRP_CC_TXDONE_LEN 8u

size_t srp_cc_cfg_put(uint8_t *out, size_t cap, const srp_cc_cfg_t *c);
bool srp_cc_cfg_get(const uint8_t *in, size_t len, srp_cc_cfg_t *c);
size_t srp_cc_info_put(uint8_t *out, size_t cap, const srp_cc_info_t *i);
bool srp_cc_info_get(const uint8_t *in, size_t len, srp_cc_info_t *i);
size_t srp_cc_sweep_put(uint8_t *out, size_t cap, const srp_cc_sweep_t *s);
bool srp_cc_sweep_get(const uint8_t *in, size_t len, srp_cc_sweep_t *s);
size_t srp_cc_pulses_req_put(uint8_t *out, size_t cap, const srp_cc_pulses_req_t *r);
bool srp_cc_pulses_req_get(const uint8_t *in, size_t len, srp_cc_pulses_req_t *r);
size_t srp_cc_rssi_req_put(uint8_t *out, size_t cap, const srp_cc_rssi_req_t *r);
bool srp_cc_rssi_req_get(const uint8_t *in, size_t len, srp_cc_rssi_req_t *r);
size_t srp_cc_txdone_put(uint8_t *out, size_t cap, const srp_cc_txdone_t *d);
bool srp_cc_txdone_get(const uint8_t *in, size_t len, srp_cc_txdone_t *d);

/* Events with a variable part: _put writes the header and copies the values; _get points into in. */
size_t srp_cc_row_put(uint8_t *out, size_t cap, const srp_cc_row_t *r, const int16_t *dbm_x2);
bool srp_cc_row_get(const uint8_t *in, size_t len, srp_cc_row_t *r);
static inline int16_t srp_cc_row_dbm_x2(const srp_cc_row_t *r, uint16_t i)
{
    return (int16_t)(r->dbm_x2[2 * i] | (r->dbm_x2[2 * i + 1] << 8));
}
size_t srp_cc_packet_put(uint8_t *out, size_t cap, const srp_cc_packet_t *p);
bool srp_cc_packet_get(const uint8_t *in, size_t len, srp_cc_packet_t *p);
size_t srp_cc_pulses_put(uint8_t *out, size_t cap, const srp_cc_pulses_t *p, const uint16_t *us);
bool srp_cc_pulses_get(const uint8_t *in, size_t len, srp_cc_pulses_t *p);
static inline uint16_t srp_cc_pulse_us(const srp_cc_pulses_t *p, uint16_t i)
{
    return (uint16_t)(p->us[2 * i] | (p->us[2 * i + 1] << 8));
}
size_t srp_cc_rssi_put(uint8_t *out, size_t cap, const srp_cc_rssi_t *r, const int16_t *dbm_x2);
bool srp_cc_rssi_get(const uint8_t *in, size_t len, srp_cc_rssi_t *r);
static inline int16_t srp_cc_rssi_dbm_x2(const srp_cc_rssi_t *r, uint16_t i)
{
    return (int16_t)(r->dbm_x2[2 * i] | (r->dbm_x2[2 * i + 1] << 8));
}
size_t srp_cc_tx_put(uint8_t *out, size_t cap, const srp_cc_tx_t *t);
bool srp_cc_tx_get(const uint8_t *in, size_t len, srp_cc_tx_t *t);

/* Check a configuration's ranges (frequency inside the chip's bands, rate, filter, lengths).
 * Returns NULL when it is usable, or a short reason. */
const char *srp_cc_cfg_check(const srp_cc_cfg_t *c);
/* True when f is inside one of the chip's bands (300-348, 387-464, 779-928 MHz). */
bool srp_cc_freq_ok(uint32_t freq_hz);
const char *srp_cc_mod_str(uint8_t mod);

/* --- The chip's registers (the C5 writes them; the Tab5 may preview the rounding) --- */

#define SRP_CC_NREGS 0x2Fu          /* configuration registers 0x00-0x2E */
typedef struct {
    uint8_t r[SRP_CC_NREGS];
    uint8_t patable[8];
} srp_cc_regs_t;

/* Pin use for srp_cc_build(): which GDO0 function the job needs. */
typedef enum {
    SRP_CC_JOB_PACKETS = 0,         /* GDO0 high from sync word to end of packet */
    SRP_CC_JOB_PULSES  = 1,         /* asynchronous serial: GDO0 is the demodulated on-off signal */
    SRP_CC_JOB_RSSI    = 2,         /* GDO0 unused */
} srp_cc_job_t;

/* Build the register image for a configuration. *actual (may be NULL) gets the values the chip
 * will really use. Returns NULL, or the reason the configuration is unusable. */
const char *srp_cc_build(const srp_cc_cfg_t *c, srp_cc_job_t job, srp_cc_regs_t *out, srp_cc_cfg_t *actual);

/* Single fields, for sweeps and the RSSI stream. */
uint32_t srp_cc_freq_word(uint32_t freq_hz);            /* FREQ2:FREQ1:FREQ0 */
uint32_t srp_cc_freq_hz(uint32_t word);
/* MDMCFG4 high nibble (CHANBW_E, CHANBW_M) for the narrowest filter at least rxbw_hz wide. */
uint8_t srp_cc_rxbw_bits(uint32_t rxbw_hz, uint32_t *actual_hz);
/* The RSSI status register to dBm in half-dB steps. */
static inline int16_t srp_cc_rssi_x2(uint8_t raw)
{
    return (int16_t)((int8_t)raw - 2 * 74);             /* the datasheet's offset at 433 MHz */
}
/* Time on air of one packet of len data bytes, in ms (rounded up). */
uint32_t srp_cc_air_ms(const srp_cc_cfg_t *c, uint16_t len);
/* Planned length of one transmission (srp_cc_tx_t: repeat 0 sends once), repeats and gaps
 * included, in ms: each repeat's time on air plus overhead_ms, the sender's time to load the FIFO
 * and see the chip go idle. */
uint32_t srp_cc_tx_ms(const srp_cc_cfg_t *c, uint16_t len, uint16_t repeat, uint16_t gap_ms,
                      uint32_t overhead_ms);

/* --- Transmit rules ---
 *
 * US/Canada (FCC Part 15.231(e), ISED RSS-210 Annex A): 433.05 to 434.79 MHz only, at the
 * chip's minimum output (tx_dbm SRP_CC_TX_MIN: PATABLE 0x00, and 0x00/0x00 for OOK); one
 * transmission, repeats and gaps included, lasts at most 1 s and is followed by at least 30 times
 * its length of silence, and never less than 10 s. A request may plan at most 900 ms, which leaves
 * 100 ms for timing the plan does not see; the sender also stops at 1 s whatever the plan, and
 * notes the later end and the longer length of the plan and of what happened. Licensed
 * Laboratory: any frequency in the chip's bands, any power, no timing rule. The Radio region task
 * may tighten these.
 *
 * Why the minimum: 15.231(e) limits the average field strength over 260-470 MHz to 1,500 to
 * 5,000 uV/m at 3 m, so at 433.92 MHz 1500 + (433.92 - 260) * (5000 - 1500) / (470 - 260) =
 * 4399 uV/m, about 4.4 mV/m. EIRP = (E * d)^2 / 30 = (0.004399 * 3)^2 / 30 = 5.8 uW, about
 * -22.4 dBm. FSK has a constant envelope, so it gets no duty-cycle averaging, and the chip's
 * -30 dBm setting through the E07-433M20S's PA (about -20 dBm) plus any antenna gain is already
 * over that. PATABLE 0x00 is below every setting the datasheet lists. A bench measurement can
 * raise this limit later. */
#define SRP_CC_TX_MIN       (-128)                  /* tx_dbm for the chip's minimum output */
#define SRP_CC_USCA_LO_HZ   433050000u
#define SRP_CC_USCA_HI_HZ   434790000u
#define SRP_CC_USCA_TX_DBM  SRP_CC_TX_MIN           /* the only power allowed in US/Canada */
#define SRP_CC_USCA_MAX_MS  1000u                   /* one transmission at most: the rule */
#define SRP_CC_USCA_PLAN_MS 900u                    /* a request's planned length at most */

typedef struct {
    bool any;                       /* a transmission has happened */
    uint32_t last_end_ms;
    uint32_t last_len_ms;
} srp_cc_duty_t;

/* Can this configuration send a transmission of dur_ms in this region now? NULL when it may,
 * else the reason (static text, or why[] when the reason has numbers). */
const char *srp_cc_tx_check(uint8_t region, const srp_cc_cfg_t *c, uint32_t dur_ms,
                            const srp_cc_duty_t *d, uint32_t now_ms, char *why, size_t why_cap);
/* Note an accepted transmission's planned end and length. */
void srp_cc_duty_note(srp_cc_duty_t *d, uint32_t end_ms, uint32_t dur_ms);
/* Note what a transmission did: keeps the later end and the longer length of this and what was
 * noted (wrap-safe), so the quiet time never shrinks. */
void srp_cc_duty_done(srp_cc_duty_t *d, uint32_t end_ms, uint32_t dur_ms);

#ifdef __cplusplus
}
#endif
