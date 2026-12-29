/*
 * nRF24 2.4 GHz module (Ebyte E01-2G4M27SX, an nRF24L01+ with a PA and an LNA) on the C5's module
 * SPI bus: message types SRP_T_NRF_* (sapp_radio/shared/srp_nrf24.h).
 *
 * Handlers run on the link task and only check, store and hand over: a job (scan, packets,
 * carrier watch, transmit, ESB link) runs on this module's own task and sends its data with
 * svc_event(). A new job, a configuration or SRP_T_NRF_STOP ends the running one. The ESB link's
 * uplink packets go through their own queue (s_linkq), so queueing one does not end the link.
 *
 * Wiring on today's board: CSN and CE only (IRQ is not wired), so every job polls the STATUS
 * and FIFO_STATUS registers. CE high also turns the module's LNA on. Each job starts by writing
 * the whole register image, because another module's probe may have written to the shared chip
 * select at boot.
 */
#include "sdkconfig.h"
#if CONFIG_C5R_MOD_NRF24
#include <string.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modes.h"
#include "spibus.h"
#include "srp_nrf24.h"

/* Today's board gives the CC1101 the same chip select; the carrier board gives each its own. */
#if CONFIG_C5R_MOD_CC1101 && CONFIG_C5R_CC1101_CS_GPIO == CONFIG_C5R_NRF24_CS_GPIO
#define SHARED_CS 1
/* mod_cc1101.c: true when the CC1101 answered on the chip select this module shares */
extern bool c5r_cc1101_found(void);
#else
#define SHARED_CS 0
#endif

static const char *TAG = "nrf24";

#define PIN_CSN CONFIG_C5R_NRF24_CS_GPIO
#define PIN_CE  CONFIG_C5R_NRF24_CE_GPIO

/* commands and registers (nRF24L01+ Product Specification v1.0, tables 8 and 28) */
#define C_R_REGISTER        0x00
#define C_W_REGISTER        0x20
#define C_R_RX_PL_WID       0x60
#define C_R_RX_PAYLOAD      0x61
#define C_W_TX_PAYLOAD      0xA0
#define C_W_TX_PAYLOAD_NOACK 0xB0
#define C_FLUSH_TX          0xE1
#define C_FLUSH_RX          0xE2
#define C_NOP               0xFF
#define R_CONFIG      0x00
#define R_EN_AA       0x01
#define R_EN_RXADDR   0x02
#define R_SETUP_AW    0x03
#define R_SETUP_RETR  0x04
#define R_RF_CH       0x05
#define R_RF_SETUP    0x06
#define R_STATUS      0x07
#define R_OBSERVE_TX  0x08
#define R_RPD         0x09
#define R_RX_ADDR_P0  0x0A
#define R_RX_ADDR_P1  0x0B
#define R_TX_ADDR     0x10
#define R_RX_PW_P0    0x11
#define R_RX_PW_P1    0x12
#define R_FIFO_STATUS 0x17
#define R_DYNPD       0x1C
#define R_FEATURE     0x1D
#define ST_RX_DR      0x40
#define ST_TX_DS      0x20
#define ST_MAX_RT     0x10
#define ST_CLEAR      0x70              /* write 1s to clear RX_DR, TX_DS and MAX_RT */
#define FIFO_RX_EMPTY 0x01
#define FIFO_TX_EMPTY 0x10
#define CONFIG_POWER_DOWN 0x08          /* the chip's reset value: CRC on, powered down */

#define POWER_UP_US 2000                /* power down to standby-I: 1.5 ms */
#define RX_SETTLE_US 150                /* standby-I to RX: 130 us */
#define RPD_MIN_US 170                  /* RPD is valid after this long in RX */
#define TX_WAIT_US 100000               /* longest wait for TX_DS or MAX_RT */
#define YIELD_US 3000                   /* busy work between two vTaskDelay(1) */
/* The ESB link's busy polling between two vTaskDelay(1): five ticks, so a yield (which can last
 * up to a tick: 10 ms at this image's CONFIG_FREERTOS_HZ of 100) costs at most a sixth of the time.
 * The link task (priority 10) preempts this task (5) whenever a frame comes in either way. */
#define LINK_YIELD_US (5 * portTICK_PERIOD_MS * 1000)
#define TICK_US (portTICK_PERIOD_MS * 1000)
/* Longest single block on the link queue, so a STOP or CONFIG waiting in the job queue is seen
 * within about this long even when idle_ms is large. At least one tick. */
#define LINK_WAIT_MAX_TICKS (pdMS_TO_TICKS(20) > 0 ? pdMS_TO_TICKS(20) : 1)
#define LINK_BATCH_US 2000              /* acknowledgement payloads wait this long for company */
#define LINK_STATS_US 100000            /* an event with the counters alone this often */

static spi_device_handle_t s_dev;
static SemaphoreHandle_t s_spi;         /* the chip, between this task and the handlers */
static uint8_t s_plus;                  /* the probe's register test passed */

/* ---------- SPI ---------- */

static esp_err_t xfer(const uint8_t *tx, uint8_t *rx, size_t n)
{
    spi_transaction_t t = {.length = n * 8, .tx_buffer = tx, .rx_buffer = rx};
    return spi_device_polling_transmit(s_dev, &t);
}

/* One command of up to 33 bytes (command + FIFO payload). rx may be NULL; rx[0] is STATUS. */
static bool cmd(const uint8_t *tx, uint8_t *rx, size_t n)
{
    uint8_t dummy[33];
    if (n > sizeof(dummy)) {
        return false;
    }
    spi_device_acquire_bus(s_dev, portMAX_DELAY);
    gpio_set_level(PIN_CSN, 0);
    esp_rom_delay_us(2);                /* CSN to first clock */
    bool ok = xfer(tx, rx ? rx : dummy, n) == ESP_OK;
    esp_rom_delay_us(2);                /* last clock to CSN */
    gpio_set_level(PIN_CSN, 1);
    spi_device_release_bus(s_dev);
    return ok;
}

/* A command without data; returns STATUS. */
static uint8_t cmd1(uint8_t c)
{
    uint8_t rx[1] = {0};
    cmd(&c, rx, 1);
    return rx[0];
}

static uint8_t status(void)
{
    return cmd1(C_NOP);
}

static uint8_t read_reg(uint8_t reg)
{
    uint8_t tx[2] = {(uint8_t)(C_R_REGISTER | reg), C_NOP}, rx[2] = {0};
    cmd(tx, rx, 2);
    return rx[1];
}

static void write_reg(uint8_t reg, uint8_t v)
{
    uint8_t tx[2] = {(uint8_t)(C_W_REGISTER | reg), v};
    cmd(tx, NULL, 2);
}

/* An address register: n bytes, least significant first. */
static void write_addr(uint8_t reg, const uint8_t *a, size_t n)
{
    uint8_t tx[6];
    tx[0] = (uint8_t)(C_W_REGISTER | reg);
    memcpy(tx + 1, a, n);
    cmd(tx, NULL, n + 1);
}

static void write_payload(uint8_t op, const uint8_t *data, size_t n)
{
    uint8_t tx[33];
    tx[0] = op;
    memcpy(tx + 1, data, n);
    cmd(tx, NULL, n + 1);
}

static void read_payload(uint8_t *out, size_t n)
{
    uint8_t tx[33], rx[33];
    tx[0] = C_R_RX_PAYLOAD;
    memset(tx + 1, C_NOP, n);
    cmd(tx, rx, n + 1);
    memcpy(out, rx + 1, n);
}

static void ce(int level)
{
    gpio_set_level(PIN_CE, level);
}

/* Power down, FIFOs empty, flags clear. */
static void go_idle(void)
{
    ce(0);
    write_reg(R_CONFIG, CONFIG_POWER_DOWN);
    cmd1(C_FLUSH_TX);
    cmd1(C_FLUSH_RX);
    write_reg(R_STATUS, ST_CLEAR);
}

/* The whole register image, CONFIG last because it powers the chip up. Registers 0x00-0x1D are
 * written only in power down or standby, so the caller has called go_idle(). */
static void apply(const srp_nrf_regs_t *r)
{
    write_reg(R_EN_AA, r->en_aa);
    write_reg(R_EN_RXADDR, r->en_rxaddr);
    write_reg(R_SETUP_AW, r->setup_aw);
    write_reg(R_SETUP_RETR, r->setup_retr);
    write_reg(R_RF_CH, r->rf_ch);
    write_reg(R_RF_SETUP, r->rf_setup);
    write_addr(R_RX_ADDR_P0, r->rx_addr_p0, r->addr_len);
    write_addr(R_RX_ADDR_P1, r->rx_addr_p1, r->addr_len);
    write_addr(R_TX_ADDR, r->tx_addr, r->addr_len);
    write_reg(R_RX_PW_P0, r->rx_pw_p0);
    write_reg(R_RX_PW_P1, r->rx_pw_p1);
    write_reg(R_DYNPD, r->dynpd);
    write_reg(R_FEATURE, r->feature);
    write_reg(R_CONFIG, r->config);
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ---------- jobs ---------- */

typedef struct {
    uint8_t type;                   /* SRP_T_NRF_*; 0 or SRP_T_NRF_STOP: idle */
    srp_nrf_cfg_t cfg;              /* packets and transmit: the configuration the handler checked */
    uint8_t region;                 /* the region the handler checked it under */
    union {
        srp_nrf_scan_t scan;
        srp_nrf_carrier_req_t carrier;
        struct {
            srp_nrf_tx_t tx;
            uint8_t data[SRP_NRF_PAYLOAD_MAX];
        } tx;
        srp_nrf_link_t link;
    } u;
} job_t;

/* One uplink packet of the ESB link. */
typedef struct {
    uint8_t len;
    uint8_t data[SRP_NRF_PAYLOAD_MAX];
} link_pkt_t;

static svc_t *s_svc;
static QueueHandle_t s_jobs;            /* depth 1, overwritten: the newest request wins */
static volatile uint8_t s_running;      /* type of the job the task runs */
static srp_nrf_cfg_t s_cfg;             /* last accepted configuration */
static portMUX_TYPE s_cfg_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_packets, s_tx_ok, s_tx_fail;
static uint8_t s_ev[SRP_NRF_CARRIER_HDR + SRP_NRF_CARRIER_MAX];   /* event payloads, built on the task */
static int64_t s_yield_t0;              /* esp_timer time of the last yield */
static QueueHandle_t s_linkq;           /* ESB link uplink packets (SRP_NRF_LINK_QUEUE) */
static uint8_t s_link_ev[SRP_NRF_LINK_EV_HDR + 12 * (2 + SRP_NRF_PAYLOAD_MAX)];

/* True when a newer request is waiting: the running job ends. */
/* A transmitting job (transmit, carrier, link, packets with auto-acknowledge: srp_nrf_job_gated)
 * was checked under one region: it ends when the region changes, so a job accepted under
 * Licensed Laboratory never runs on under US/Canada. The region changes only in h_set_region,
 * which runs on the link task like every handler here, so a handler's check and its j.region
 * see the same region. */
static volatile bool s_job_gated;
static volatile uint8_t s_job_region;

/* True when a newer request is waiting, or the region changed under a transmitting job. */
static bool superseded(void)
{
    return uxQueueMessagesWaiting(s_jobs) > 0 || (s_job_gated && s_svc->region != s_job_region);
}

static void take(void) { xSemaphoreTake(s_spi, portMAX_DELAY); }
static void give(void) { xSemaphoreGive(s_spi); }

/* Let the idle task run after a few ms of busy work. */
static void yield_if_due(void)
{
    if (esp_timer_get_time() - s_yield_t0 >= YIELD_US) {
        vTaskDelay(1);
        s_yield_t0 = esp_timer_get_time();
    }
}

/* Busy wait, in pieces so that the task yields. */
static void spin_us(uint32_t us)
{
    while (us) {
        uint32_t k = us > 500 ? 500 : us;
        esp_rom_delay_us(k);
        us -= k;
        yield_if_due();
    }
}

/* Wait until t_us on the esp_timer clock, or until a newer request arrives. */
static void wait_until(int64_t t_us)
{
    while (!superseded()) {
        int64_t left = t_us - esp_timer_get_time();
        if (left <= 0) {
            return;
        }
        if (left >= 20000) {
            TickType_t ticks = pdMS_TO_TICKS((left - 15000) / 1000);
            vTaskDelay(ticks ? ticks : 1);
            s_yield_t0 = esp_timer_get_time();
        } else {
            esp_rom_delay_us(left > 500 ? 500 : (uint32_t)left);
            yield_if_due();
        }
    }
}

static void current_cfg(srp_nrf_cfg_t *c, srp_nrf_regs_t *r, bool rx)
{
    portENTER_CRITICAL(&s_cfg_mux);
    *c = s_cfg;
    portEXIT_CRITICAL(&s_cfg_mux);
    srp_nrf_build(c, rx, r);            /* checked when it was accepted */
}

/* Write the register image and, for receive, switch the receiver on. */
static void begin(const srp_nrf_regs_t *r, bool rx)
{
    s_yield_t0 = esp_timer_get_time();
    take();
    go_idle();
    apply(r);
    give();
    spin_us(POWER_UP_US);
    if (rx) {
        ce(1);
        spin_us(RX_SETTLE_US);
    }
}

static void finish(void)
{
    take();
    go_idle();
    give();
}

static void job_scan(const srp_nrf_scan_t *sc)
{
    static uint8_t hits[SRP_NRF_CHANNELS];
    srp_nrf_cfg_t c;
    srp_nrf_regs_t r;
    current_cfg(&c, &r, true);
    r.en_aa = 0;                        /* listen only: never acknowledge a packet mid-sweep */
    begin(&r, true);
    uint8_t n = (uint8_t)(sc->last - sc->first + 1);
    uint32_t dwell = sc->dwell_us ? sc->dwell_us : 200;
    if (dwell < RPD_MIN_US) {
        dwell = RPD_MIN_US;
    }
    for (uint16_t sweep = 0; sc->repeat == 0 || sweep < sc->repeat; sweep++) {
        memset(hits, 0, n);
        for (uint16_t pass = 0; pass < sc->samples; pass++) {
            for (uint8_t i = 0; i < n; i++) {
                take();
                ce(0);                  /* the chip takes register writes in standby only */
                write_reg(R_RF_CH, (uint8_t)(sc->first + i));
                ce(1);
                give();
                spin_us(dwell);
                take();
                hits[i] = (uint8_t)(hits[i] + (read_reg(R_RPD) & 1));
                give();
                if (superseded()) {
                    goto out;
                }
            }
        }
        srp_nrf_row_t row = {sweep, sc->first, n, sc->samples, NULL};
        size_t len = srp_nrf_row_put(s_ev, sizeof(s_ev), &row, hits);
        svc_event(s_svc, SRP_T_NRF_SCAN, s_ev, len);
        vTaskDelay(1);
    }
out:
    finish();
}

static void job_packets(const srp_nrf_cfg_t *checked)
{
    srp_nrf_cfg_t c = *checked;         /* what h_packets checked, not a newer CONFIG */
    srp_nrf_regs_t r;
    srp_nrf_build(&c, true, &r);
    bool dyn = srp_nrf_dynamic(&c);
    begin(&r, true);
    while (!superseded()) {
        /* the FIFO holds three packets; read a few, then let the other tasks run */
        for (int k = 0; k < 8; k++) {
            uint8_t buf[SRP_NRF_PAYLOAD_MAX];
            uint8_t pipe = 0, rpd = 0, len = 0;
            bool have = false, empty = false;
            take();
            if (read_reg(R_FIFO_STATUS) & FIFO_RX_EMPTY) {
                write_reg(R_STATUS, ST_RX_DR);
                empty = true;
            } else {
                uint8_t tx[2] = {dyn ? C_R_RX_PL_WID : C_NOP, C_NOP}, rx[2] = {0};
                cmd(tx, rx, 2);                 /* rx[0] is STATUS: the pipe of the packet at the head */
                pipe = (rx[0] >> 1) & 7;
                len = dyn ? rx[1] : c.payload_len;
                if (len == 0 || len > SRP_NRF_PAYLOAD_MAX) {
                    cmd1(C_FLUSH_RX);           /* a width the chip must not give: drop the FIFO */
                } else {
                    rpd = read_reg(R_RPD) & 1;
                    read_payload(buf, len);
                    have = true;
                }
            }
            give();
            if (have) {
                srp_nrf_packet_t p = {now_ms(), pipe, rpd, len, buf};
                s_packets++;
                size_t n = srp_nrf_packet_put(s_ev, sizeof(s_ev), &p);
                svc_event(s_svc, SRP_T_NRF_PACKETS, s_ev, n);
            }
            if (empty) {
                break;
            }
        }
        vTaskDelay(1);
    }
    finish();
}

static void job_carrier(const srp_nrf_carrier_req_t *rq)
{
    static uint8_t hits[SRP_NRF_CARRIER_MAX];
    srp_nrf_cfg_t c;
    srp_nrf_regs_t r;
    current_cfg(&c, &r, true);
    r.rf_ch = rq->channel;
    r.en_aa = 0;                        /* listen only: never acknowledge on the watched channel */
    begin(&r, true);
    int64_t every = (int64_t)rq->interval_ms * 1000;
    int64_t next = esp_timer_get_time();
    while (!superseded()) {
        uint32_t t0 = now_ms();
        uint16_t i;
        for (i = 0; i < rq->batch && !superseded(); i++) {
            uint8_t h = 0;
            for (uint16_t s = 0; s < rq->samples && !superseded(); s++) {
                take();
                h = (uint8_t)(h + (read_reg(R_RPD) & 1));
                give();
                wait_until(next + (int64_t)(s + 1) * every / rq->samples);
                yield_if_due();
            }
            hits[i] = h;
            next += every;
            if (esp_timer_get_time() - next > 50000) {
                next = esp_timer_get_time();    /* running behind: do not try to catch up */
            }
        }
        if (i == rq->batch && !superseded()) {
            srp_nrf_carrier_t ev = {t0, rq->channel, rq->samples, rq->batch, NULL};
            size_t len = srp_nrf_carrier_put(s_ev, sizeof(s_ev), &ev, hits);
            svc_event(s_svc, SRP_T_NRF_CARRIER, s_ev, len);
        }
    }
    finish();
}

static void job_tx(const srp_nrf_tx_t *t, const srp_nrf_cfg_t *checked)
{
    srp_nrf_cfg_t c = *checked;         /* what h_tx checked, not a newer CONFIG */
    srp_nrf_regs_t r;
    srp_nrf_build(&c, false, &r);
    bool noack = (t->flags & SRP_NRF_TXF_NOACK) != 0;
    bool want_ack = (c.flags & SRP_NRF_F_AUTOACK) && !noack;
    uint16_t times = t->repeat ? t->repeat : 1;
    srp_nrf_txdone_t d = {0, 0, 0, 0};
    begin(&r, false);
    for (uint16_t k = 0; k < times && !superseded(); k++) {
        int64_t t0 = esp_timer_get_time();
        take();
        cmd1(C_FLUSH_TX);
        write_reg(R_STATUS, ST_CLEAR);
        write_payload(noack ? C_W_TX_PAYLOAD_NOACK : C_W_TX_PAYLOAD, t->data, t->len);
        give();
        ce(1);                          /* a pulse of at least 10 us starts the transmit */
        esp_rom_delay_us(15);
        ce(0);
        uint8_t st;
        for (;;) {
            take();
            st = status();
            give();
            if ((st & (ST_TX_DS | ST_MAX_RT)) || esp_timer_get_time() - t0 > TX_WAIT_US) {
                break;
            }
            spin_us(40);
        }
        bool ok = (st & ST_TX_DS) && !(st & ST_MAX_RT);
        take();
        uint8_t obs = read_reg(R_OBSERVE_TX);   /* ARC_CNT: retransmits of this packet */
        write_reg(R_STATUS, ST_CLEAR);
        if (!ok) {
            cmd1(C_FLUSH_TX);           /* MAX_RT leaves the payload in the FIFO */
        }
        give();
        uint32_t rt = (uint32_t)d.retries + (obs & 0x0F);
        d.retries = rt > 0xFFFF ? 0xFFFF : (uint16_t)rt;
        d.sent++;
        if (ok) {
            s_tx_ok++;
            if (want_ack) {
                d.acked++;
            }
        } else {
            s_tx_fail++;
            d.lost++;
        }
        if (k + 1 < times && t->gap_ms) {
            wait_until(esp_timer_get_time() + (int64_t)t->gap_ms * 1000);
        }
    }
    finish();
    size_t len = srp_nrf_txdone_put(s_ev, sizeof(s_ev), &d);
    svc_event(s_svc, SRP_T_NRF_TX, s_ev, len);
}

/* One ESB transaction in transmit mode: the payload goes out (the chip retransmits up to the
 * configured retries), then the acknowledgement and its payload, if any, are read. After MAX_RT
 * the payload stays in the TX FIFO; clearing the flag and pulsing CE again sends it once more
 * with the same packet ID, so a receiver that already has it drops the copy. Returns true when
 * acknowledged; *ack_len is the acknowledgement payload's length (0: none). *arc adds the
 * retransmits. */
static bool link_xfer(const uint8_t *data, uint8_t len, uint8_t resend, uint8_t *ack, uint8_t *ack_len, uint32_t *arc)
{
    *ack_len = 0;
    take();
    cmd1(C_FLUSH_TX);
    write_reg(R_STATUS, ST_CLEAR);
    write_payload(C_W_TX_PAYLOAD, data, len);
    give();
    for (uint8_t attempt = 0;; attempt++) {
        int64_t t0 = esp_timer_get_time();
        ce(1);                          /* a pulse of at least 10 us starts the transmit */
        esp_rom_delay_us(15);
        ce(0);
        uint8_t st;
        for (;;) {
            take();
            st = status();
            give();
            if ((st & (ST_TX_DS | ST_MAX_RT)) || esp_timer_get_time() - t0 > TX_WAIT_US) {
                break;
            }
            esp_rom_delay_us(40);
        }
        take();
        *arc += read_reg(R_OBSERVE_TX) & 0x0F;
        if ((st & ST_TX_DS) && !(st & ST_MAX_RT)) {
            /* An acknowledgement with a payload also sets RX_DR; the payload is in the RX FIFO. */
            if (!(read_reg(R_FIFO_STATUS) & FIFO_RX_EMPTY)) {
                uint8_t tx[2] = {C_R_RX_PL_WID, C_NOP}, rx[2] = {0};
                cmd(tx, rx, 2);
                uint8_t w = rx[1];
                if (w == 0 || w > SRP_NRF_PAYLOAD_MAX) {
                    cmd1(C_FLUSH_RX);   /* a width the chip must not give: drop the FIFO */
                } else {
                    read_payload(ack, w);
                    *ack_len = w;
                }
                if (!(read_reg(R_FIFO_STATUS) & FIFO_RX_EMPTY)) {
                    cmd1(C_FLUSH_RX);   /* never more than one per transmit; drop leftovers */
                }
            }
            write_reg(R_STATUS, ST_CLEAR);
            give();
            return true;
        }
        write_reg(R_STATUS, ST_CLEAR);
        if (attempt >= resend || !(st & ST_MAX_RT)) {
            cmd1(C_FLUSH_TX);           /* given up (or the chip did not answer at all) */
            give();
            return false;
        }
        give();
        yield_if_due();
    }
}

static void link_emit(srp_nrf_link_ev_t *ev, size_t recs_len)
{
    ev->t_ms = now_ms();
    ev->queue_free = (uint8_t)uxQueueSpacesAvailable(s_linkq);
    srp_nrf_link_ev_put(s_link_ev, sizeof(s_link_ev), ev);
    svc_event(s_svc, SRP_T_NRF_LINK, s_link_ev, SRP_NRF_LINK_EV_HDR + recs_len);
    memset(ev, 0, sizeof(*ev));
}

static void job_link(const srp_nrf_link_t *l, const srp_nrf_cfg_t *checked)
{
    srp_nrf_cfg_t c = *checked;         /* what h_link checked, not a newer CONFIG */
    srp_nrf_regs_t r;
    if (srp_nrf_build_link(&c, &r)) {
        return;                         /* h_link refused it already */
    }
    begin(&r, false);
    take();
    cmd1(C_FLUSH_RX);
    give();
    srp_nrf_link_ev_t ev;
    memset(&ev, 0, sizeof(ev));
    size_t recs = 0;                    /* bytes of records in s_link_ev */
    int64_t batch_t0 = 0;               /* when the oldest record in the batch arrived */
    int64_t stats_t0 = esp_timer_get_time();
    int64_t busy_t0 = esp_timer_get_time();
    bool fast = true;                   /* poll again at once */
    while (!superseded()) {
        link_pkt_t p;
        bool queued = false;
        if (fast) {
            queued = xQueueReceive(s_linkq, &p, 0) == pdTRUE;
        } else {
            /* Wait for a queued packet or the poll time, whichever comes first. A wait of at least
             * a tick and a millisecond blocks on the queue (a packet wakes it at once, and the idle
             * task runs); a shorter one spins, because the tick is too coarse for it. */
            int64_t until = esp_timer_get_time() + (int64_t)l->idle_ms * 1000;
            while (!superseded()) {
                int64_t left = until - esp_timer_get_time();
                if (left >= TICK_US + 1000) {
                    TickType_t ticks = (TickType_t)((left - 1000) / TICK_US);
                    if (ticks > LINK_WAIT_MAX_TICKS) {
                        ticks = LINK_WAIT_MAX_TICKS;
                    }
                    if (xQueueReceive(s_linkq, &p, ticks) == pdTRUE) {
                        queued = true;
                        break;
                    }
                    busy_t0 = esp_timer_get_time();
                    continue;
                }
                if (xQueueReceive(s_linkq, &p, 0) == pdTRUE) {
                    queued = true;
                    break;
                }
                if (left <= 0) {
                    break;
                }
                esp_rom_delay_us(left > 100 ? 100 : (uint32_t)left);
            }
            if (superseded()) {
                break;
            }
        }
        uint8_t ack[SRP_NRF_PAYLOAD_MAX], ack_len = 0;
        uint32_t arc = 0;
        bool ok = queued ? link_xfer(p.data, p.len, l->resend, ack, &ack_len, &arc)
                         : link_xfer(l->poll, l->poll_len, 0, ack, &ack_len, &arc);
        ev.sent = ev.sent < 0xFFFF ? ev.sent + 1 : ev.sent;
        uint32_t rt = (uint32_t)ev.retries + arc;
        ev.retries = rt > 0xFFFF ? 0xFFFF : (uint16_t)rt;
        if (ok) {
            s_tx_ok++;
            ev.acked = ev.acked < 0xFFFF ? ev.acked + 1 : ev.acked;
        } else {
            s_tx_fail++;
            ev.lost = ev.lost < 0xFFFF ? ev.lost + 1 : ev.lost;
        }
        if (ack_len) {
            s_packets++;
            srp_nrf_link_rec_t rec = {queued ? 0 : SRP_NRF_LINKR_POLL, ack_len, ack};
            size_t room = sizeof(s_link_ev) - SRP_NRF_LINK_EV_HDR;
            if (!srp_nrf_link_rec_put(s_link_ev + SRP_NRF_LINK_EV_HDR, room, &recs, &rec)) {
                link_emit(&ev, recs);   /* full: send the batch, start a new one */
                recs = 0;
                srp_nrf_link_rec_put(s_link_ev + SRP_NRF_LINK_EV_HDR, room, &recs, &rec);
            }
            if (ev.n == 0) {
                batch_t0 = esp_timer_get_time();
            }
            ev.n++;
        }
        /* More data is likely right after a payload or a queued packet (its answer). */
        fast = ack_len > 0 || queued;
        int64_t now = esp_timer_get_time();
        if ((ev.n && now - batch_t0 >= LINK_BATCH_US) || now - stats_t0 >= LINK_STATS_US ||
            sizeof(s_link_ev) - SRP_NRF_LINK_EV_HDR - recs < 2u + SRP_NRF_PAYLOAD_MAX) {
            link_emit(&ev, recs);
            recs = 0;
            stats_t0 = now;
        }
        if (now - busy_t0 >= LINK_YIELD_US) {
            vTaskDelay(1);
            busy_t0 = esp_timer_get_time();
        }
    }
    finish();
    xQueueReset(s_linkq);               /* packets for this link go with it */
    ev.flags = SRP_NRF_LINKE_STOPPED;
    link_emit(&ev, recs);
}

static void task(void *arg)
{
    (void)arg;
    static job_t j;
    for (;;) {
        s_running = 0;
        xQueueReceive(s_jobs, &j, portMAX_DELAY);
        s_running = j.type;
        s_job_region = j.region;
        s_job_gated = srp_nrf_job_gated(j.type, &j.cfg);
        switch (j.type) {
        case SRP_T_NRF_SCAN:    job_scan(&j.u.scan); break;
        case SRP_T_NRF_PACKETS: job_packets(&j.cfg); break;
        case SRP_T_NRF_CARRIER: job_carrier(&j.u.carrier); break;
        case SRP_T_NRF_TX:
            j.u.tx.tx.data = j.u.tx.data;
            job_tx(&j.u.tx.tx, &j.cfg);
            break;
        case SRP_T_NRF_LINK:
            job_link(&j.u.link, &j.cfg);
            break;
        default:
            finish();
            break;
        }
    }
}

static void post(const job_t *j)
{
    xQueueOverwrite(s_jobs, j);
}

/* ---------- handlers (link task) ---------- */

static int h_info(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)req;
    srp_nrf_info_t i = {
        .plus = s_plus,
        .job = s_running,
        .packets = s_packets,
        .tx_ok = s_tx_ok,
        .tx_fail = s_tx_fail,
    };
    if (xSemaphoreTake(s_spi, pdMS_TO_TICKS(50)) == pdTRUE) {
        i.status = status();
        i.rf_ch = read_reg(R_RF_CH);
        i.rf_setup = read_reg(R_RF_SETUP);
        i.config = read_reg(R_CONFIG);
        xSemaphoreGive(s_spi);
    }
    *rsp_len = srp_nrf_info_put(rsp, cap, &i);
    return SRP_OK;
}

static int h_config(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    srp_nrf_cfg_t c;
    if (!srp_nrf_cfg_get(req->payload, req->len, &c)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    srp_nrf_regs_t r;
    const char *why = srp_nrf_build(&c, true, &r);
    if (why) {
        svc_err_text(s, why);
        return SRP_ERR_BAD_PAYLOAD;
    }
    portENTER_CRITICAL(&s_cfg_mux);
    s_cfg = c;
    portEXIT_CRITICAL(&s_cfg_mux);
    job_t stop = {.type = SRP_T_NRF_STOP};
    post(&stop);
    *rsp_len = srp_nrf_cfg_put(rsp, cap, &c);
    return SRP_OK;
}

static int h_scan(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    job_t j = {.type = SRP_T_NRF_SCAN};
    if (!srp_nrf_scan_get(req->payload, req->len, &j.u.scan)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    const char *why = srp_nrf_scan_check(&j.u.scan);
    if (why) {
        svc_err_text(s, why);
        return SRP_ERR_BAD_PAYLOAD;
    }
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_packets(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    if (req->len < 1) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    job_t j = {.type = req->payload[0] ? SRP_T_NRF_PACKETS : SRP_T_NRF_STOP};
    if (j.type == SRP_T_NRF_PACKETS) {
        portENTER_CRITICAL(&s_cfg_mux);
        j.cfg = s_cfg;
        j.region = s->region;
        portEXIT_CRITICAL(&s_cfg_mux);
        /* auto-acknowledge answers each packet: the transmit rules apply */
        const char *no = srp_nrf_rx_check(s->region, &j.cfg);
        if (no) {
            svc_err_text(s, no);
            return SRP_ERR_DENIED;
        }
    }
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_carrier(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    job_t j = {.type = SRP_T_NRF_CARRIER};
    j.region = s->region;
    if (!srp_nrf_carrier_req_get(req->payload, req->len, &j.u.carrier)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    const char *why = srp_nrf_carrier_check(&j.u.carrier);
    if (why) {
        svc_err_text(s, why);
        return SRP_ERR_BAD_PAYLOAD;
    }
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_tx(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    job_t j = {.type = SRP_T_NRF_TX};
    srp_nrf_tx_t *t = &j.u.tx.tx;
    if (!srp_nrf_tx_get(req->payload, req->len, t)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    const char *why = srp_nrf_txreq_check(t);
    if (why) {
        svc_err_text(s, why);
        return SRP_ERR_BAD_PAYLOAD;
    }
    portENTER_CRITICAL(&s_cfg_mux);
    j.cfg = s_cfg;
    j.region = s->region;
    portEXIT_CRITICAL(&s_cfg_mux);
    const char *no = srp_nrf_tx_check(s->region, &j.cfg);
    if (no) {
        svc_err_text(s, no);
        return SRP_ERR_DENIED;
    }
    memcpy(j.u.tx.data, t->data, t->len);
    t->data = NULL;
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_stop(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)req;
    (void)rsp;
    (void)cap;
    job_t j = {.type = SRP_T_NRF_STOP};
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_link(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    *rsp_len = 0;
    if (req->len < 1) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    switch (req->payload[0]) {
    case SRP_NRF_LINK_STOP: {
        /* Ends a running link or one about to start; another job keeps running. */
        job_t next;
        bool starting = xQueuePeek(s_jobs, &next, 0) == pdTRUE && next.type == SRP_T_NRF_LINK;
        if (s_running == SRP_T_NRF_LINK || starting) {
            job_t j = {.type = SRP_T_NRF_STOP};
            post(&j);
        }
        return SRP_OK;
    }
    case SRP_NRF_LINK_START: {
        job_t j = {.type = SRP_T_NRF_LINK};
        if (!srp_nrf_link_get(req->payload + 1, req->len - 1, &j.u.link)) {
            return SRP_ERR_BAD_PAYLOAD;
        }
        const char *why = srp_nrf_link_check(&j.u.link);
        portENTER_CRITICAL(&s_cfg_mux);
        j.cfg = s_cfg;
        j.region = s->region;
        portEXIT_CRITICAL(&s_cfg_mux);
        srp_nrf_regs_t r;
        if (!why) {
            why = srp_nrf_build_link(&j.cfg, &r);
        }
        if (why) {
            svc_err_text(s, why);
            return SRP_ERR_BAD_PAYLOAD;
        }
        const char *no = srp_nrf_tx_check(s->region, &j.cfg);
        if (no) {
            svc_err_text(s, no);
            return SRP_ERR_DENIED;
        }
        xQueueReset(s_linkq);
        post(&j);
        return SRP_OK;
    }
    case SRP_NRF_LINK_SEND: {
        if (req->len < 2 || req->payload[1] < 1 || req->payload[1] > SRP_NRF_PAYLOAD_MAX ||
            req->len < 2u + req->payload[1]) {
            return SRP_ERR_BAD_PAYLOAD;
        }
        /* A start still waiting in s_jobs counts as running: its packets may queue already. */
        job_t next;
        bool starting = xQueuePeek(s_jobs, &next, 0) == pdTRUE && next.type == SRP_T_NRF_LINK;
        if (s_running != SRP_T_NRF_LINK && !starting) {
            return SRP_ERR_MODE;
        }
        link_pkt_t p = {.len = req->payload[1]};
        memcpy(p.data, req->payload + 2, p.len);
        if (xQueueSend(s_linkq, &p, 0) != pdTRUE) {
            return SRP_ERR_BUSY;
        }
        if (cap >= 1) {
            rsp[0] = (uint8_t)uxQueueSpacesAvailable(s_linkq);
            *rsp_len = 1;
        }
        return SRP_OK;
    }
    default:
        return SRP_ERR_BAD_PAYLOAD;
    }
}

/* ---------- module ---------- */

static bool probe(void)
{
#if SHARED_CS
    /* The CC1101 answered on this chip select: the register writes below must not reach it. */
    if (c5r_cc1101_found()) {
        ESP_LOGI(TAG, "probe on CSN %d skipped: the CC1101 answered there", PIN_CSN);
        return false;
    }
#endif
    if (c5r_spibus_add(CONFIG_C5R_NRF24_SPI_HZ, &s_dev) != ESP_OK) {
        return false;
    }
    gpio_reset_pin(PIN_CSN);
    gpio_set_direction(PIN_CSN, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_CSN, 1);
    gpio_reset_pin(PIN_CE);
    gpio_set_direction(PIN_CE, GPIO_MODE_OUTPUT);
    ce(0);
    /* Two registers written and read back; the last write is RF_CH's reset value and SETUP_AW
     * keeps its reset value too, so the chip is left as it was. STATUS bit 7 is always 0. */
    write_reg(R_SETUP_AW, 0x03);
    uint8_t aw = read_reg(R_SETUP_AW);
    write_reg(R_RF_CH, 0x4C);
    uint8_t ch1 = read_reg(R_RF_CH);
    write_reg(R_RF_CH, 0x02);
    uint8_t ch2 = read_reg(R_RF_CH);
    uint8_t st = status();
    bool ok = aw == 0x03 && ch1 == 0x4C && ch2 == 0x02 && !(st & 0x80);
    ESP_LOGI(TAG, "probe on CSN %d: SETUP_AW 0x%02x, RF_CH 0x%02x and 0x%02x, STATUS 0x%02x: %s", PIN_CSN, aw, ch1,
             ch2, st, ok ? "nRF24L01+" : "absent");
    s_plus = ok ? 1 : 0;
    return ok;
}

static void init(svc_t *s)
{
    s_svc = s;
    s_spi = xSemaphoreCreateMutex();
    s_jobs = xQueueCreate(1, sizeof(job_t));
    s_linkq = xQueueCreate(SRP_NRF_LINK_QUEUE, sizeof(link_pkt_t));
    /* a usable default: channel 76, 2 Mbit/s, no acknowledgement, 32-byte payloads, the lowest power */
    srp_nrf_cfg_t c = {
        .channel = 76, .rate = SRP_NRF_2M, .tx_dbm = -18, .addr_width = 5,
        .addr = {0xE7, 0xE7, 0xE7, 0xE7, 0xE7}, .crc = 2, .payload_len = 32, .flags = 0,
        .retries = 3, .retry_us = 1000, .addr1 = {0xC2, 0xC2, 0xC2, 0xC2, 0xC2},
    };
    s_cfg = c;
    finish();                           /* power down, FIFOs empty */
    svc_register(s, SRP_T_NRF_INFO, h_info);
    svc_register(s, SRP_T_NRF_CONFIG, h_config);
    svc_register(s, SRP_T_NRF_SCAN, h_scan);
    svc_register(s, SRP_T_NRF_PACKETS, h_packets);
    svc_register(s, SRP_T_NRF_CARRIER, h_carrier);
    svc_register(s, SRP_T_NRF_TX, h_tx);
    svc_register(s, SRP_T_NRF_STOP, h_stop);
    svc_register(s, SRP_T_NRF_LINK, h_link);
    xTaskCreate(task, "nrf24", 4096, NULL, 5, NULL);
}

const c5r_module_t c5r_mod_nrf24 = {
    .name = "nrf24",
    .cap = SRP_CAP_NRF24,
    .probe = probe,
    .init = init,
};

#endif /* CONFIG_C5R_MOD_NRF24 */
