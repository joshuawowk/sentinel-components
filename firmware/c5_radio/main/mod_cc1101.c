/*
 * CC1101 sub-GHz module (Ebyte E07-433M20S) on the C5's module SPI bus: message types
 * SRP_T_CC_* (sapp_radio/shared/srp_cc1101.h).
 *
 * Handlers run on the link task and only check, store and hand over: a job (sweep, packets,
 * pulses, RSSI stream, transmit) runs on this module's own task and sends its data with
 * svc_event(). A new job, a configuration or SRP_T_CC_STOP ends the running one.
 *
 * Wiring on today's board: CS and GDO0 only (GDO2 is not wired), so the packet job polls the
 * FIFO and watches GDO0 for the end of a packet, and the pulse job times GDO0's demodulated
 * on-off signal with the RMT receiver. The E07's TX_EN and RX_EN are driven when their pins are
 * set (Kconfig).
 */
#include "sdkconfig.h"
#if CONFIG_C5R_MOD_CC1101
#include <string.h>
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modes.h"
#include "spibus.h"
#include "srp_cc1101.h"

static const char *TAG = "cc1101";

#define PIN_CS   CONFIG_C5R_CC1101_CS_GPIO
#define PIN_GDO0 CONFIG_C5R_CC1101_GDO0_GPIO
#define PIN_MISO CONFIG_C5R_SPI_MISO_GPIO
#define PIN_TXEN CONFIG_C5R_CC1101_TXEN_GPIO
#define PIN_RXEN CONFIG_C5R_CC1101_RXEN_GPIO

/* E07-433M20S rating */
#define RATED_LO_HZ 425000000u
#define RATED_HI_HZ 450500000u

/* registers, strobes and status (datasheet tables 42-45) */
#define R_IOCFG0   0x02
#define R_PKTCTRL0 0x08
#define R_FREQ2    0x0D
#define R_MDMCFG4  0x10
#define R_PATABLE  0x3E
#define R_FIFO     0x3F
#define S_SRES  0x30
#define S_SCAL  0x33
#define S_SRX   0x34
#define S_STX   0x35
#define S_SIDLE 0x36
#define S_SFRX  0x3A
#define S_SFTX  0x3B
#define ST_PARTNUM   0x30
#define ST_VERSION   0x31
#define ST_LQI       0x33
#define ST_RSSI      0x34
#define ST_MARCSTATE 0x35
#define ST_TXBYTES   0x3A
#define ST_RXBYTES   0x3B
#define RD    0x80
#define BURST 0x40
#define MARC_IDLE 0x01

static spi_device_handle_t s_dev;
static SemaphoreHandle_t s_spi;         /* the chip, between this task and the handlers */
static uint8_t s_part, s_ver;
static bool s_found;                    /* the probe found the chip */

/* ---------- SPI ---------- */

static bool select_chip(void)
{
    spi_device_acquire_bus(s_dev, portMAX_DELAY);
    gpio_set_level(PIN_CS, 0);
    /* CHIP_RDYn: MISO goes low once the crystal runs */
    for (int i = 0; i < 200; i++) {
        if (!gpio_get_level(PIN_MISO)) {
            return true;
        }
        esp_rom_delay_us(1);
    }
    return false;
}

static void release_chip(void)
{
    gpio_set_level(PIN_CS, 1);
    spi_device_release_bus(s_dev);
}

static esp_err_t xfer(const uint8_t *tx, uint8_t *rx, size_t n)
{
    spi_transaction_t t = {.length = n * 8, .tx_buffer = tx, .rx_buffer = rx};
    return spi_device_polling_transmit(s_dev, &t);
}

/* One command of up to 66 bytes (header + FIFO/PATABLE burst). rx may be NULL. */
static bool cmd(const uint8_t *tx, uint8_t *rx, size_t n)
{
    uint8_t dummy[66];
    if (n > sizeof(dummy)) {
        return false;
    }
    bool ok = select_chip();
    if (ok) {
        ok = xfer(tx, rx ? rx : dummy, n) == ESP_OK;
    }
    release_chip();
    return ok;
}

static void strobe(uint8_t s)
{
    cmd(&s, NULL, 1);
}

static uint8_t read_status(uint8_t reg)
{
    uint8_t tx[2] = {(uint8_t)(reg | RD | BURST), 0}, rx[2] = {0};
    cmd(tx, rx, 2);
    return rx[1];
}

/* RXBYTES and TXBYTES can be read wrong while they change (errata): read until two agree. */
static uint8_t read_count(uint8_t reg)
{
    uint8_t a = read_status(reg), b;
    for (int i = 0; i < 4 && (b = read_status(reg)) != a; i++) {
        a = b;
    }
    return a;
}

static void write_burst(uint8_t reg, const uint8_t *v, size_t n)
{
    uint8_t tx[66];
    while (n) {
        size_t k = n > 64 ? 64 : n;
        tx[0] = (uint8_t)(reg | BURST);
        memcpy(tx + 1, v, k);
        cmd(tx, NULL, k + 1);
        v += k;
        n -= k;
        if (reg < 0x30) {
            reg = (uint8_t)(reg + k);
        }
    }
}

static void read_fifo(uint8_t *out, size_t n)
{
    uint8_t tx[65], rx[65];
    while (n) {
        size_t k = n > 64 ? 64 : n;
        memset(tx, 0, k + 1);
        tx[0] = R_FIFO | RD | BURST;
        cmd(tx, rx, k + 1);
        memcpy(out, rx + 1, k);
        out += k;
        n -= k;
    }
}

static void rf_switch(bool tx, bool rx)
{
    if (PIN_TXEN >= 0) {
        gpio_set_level(PIN_TXEN, tx);
    }
    if (PIN_RXEN >= 0) {
        gpio_set_level(PIN_RXEN, rx);
    }
}

static void go_idle(void)
{
    strobe(S_SIDLE);
    for (int i = 0; i < 100 && (read_status(ST_MARCSTATE) & 0x1F) != MARC_IDLE; i++) {
        esp_rom_delay_us(10);
    }
    strobe(S_SFRX);
    strobe(S_SFTX);
    rf_switch(false, false);
}

static void apply(const srp_cc_regs_t *r)
{
    write_burst(0x00, r->r, SRP_CC_NREGS);
    write_burst(R_PATABLE, r->patable, sizeof(r->patable));
}

static void set_freq(uint32_t hz)
{
    uint32_t w = srp_cc_freq_word(hz);
    uint8_t v[3] = {(uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w};
    write_burst(R_FREQ2, v, 3);
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ---------- jobs ---------- */

typedef struct {
    uint8_t type;                   /* SRP_T_CC_*; 0 or SRP_T_CC_STOP: idle */
    union {
        srp_cc_sweep_t sweep;
        srp_cc_pulses_req_t pulses;
        srp_cc_rssi_req_t rssi;
        struct {
            srp_cc_tx_t tx;
            uint8_t data[255];
            srp_cc_cfg_t cfg;       /* the configuration h_tx checked, not a newer CONFIG */
            uint8_t region;         /* the region h_tx checked it under */
        } tx;
    } u;
} job_t;

static svc_t *s_svc;
static QueueHandle_t s_jobs;            /* depth 1, overwritten: the newest request wins */
static volatile uint8_t s_running;      /* type of the job the task runs */
static srp_cc_cfg_t s_cfg;              /* last accepted configuration */
static srp_cc_regs_t s_regs;
static portMUX_TYPE s_cfg_mux = portMUX_INITIALIZER_UNLOCKED;
static srp_cc_duty_t s_duty;           /* under s_duty_lock: the link task and the job both write it */
static SemaphoreHandle_t s_duty_lock;
/* What one repeat costs beyond its time on air: SPI, plus up to one tick to see the chip go idle. */
#define TX_OVERHEAD_MS ((uint32_t)portTICK_PERIOD_MS + 1u)
static uint32_t s_packets, s_bursts, s_tx_count;
static uint8_t s_ev[SRP_MAX_PAYLOAD];   /* event payloads, built on the task */

/* True when a newer request is waiting: the running job ends. */
static bool superseded(void)
{
    return uxQueueMessagesWaiting(s_jobs) > 0;
}

static void take(void) { xSemaphoreTake(s_spi, portMAX_DELAY); }
static void give(void) { xSemaphoreGive(s_spi); }

static void current_cfg(srp_cc_cfg_t *c, srp_cc_regs_t *r, srp_cc_job_t job)
{
    portENTER_CRITICAL(&s_cfg_mux);
    *c = s_cfg;
    portEXIT_CRITICAL(&s_cfg_mux);
    srp_cc_build(c, job, r, NULL);      /* checked when it was accepted */
}

static void job_sweep(const srp_cc_sweep_t *sw)
{
    static int16_t pts[SRP_CC_ROW_MAX];
    srp_cc_cfg_t c;
    srp_cc_regs_t r;
    current_cfg(&c, &r, SRP_CC_JOB_RSSI);
    uint32_t bw;
    r.r[R_MDMCFG4] = (uint8_t)(srp_cc_rxbw_bits(sw->rxbw_hz ? sw->rxbw_hz : 58000, &bw) | (r.r[R_MDMCFG4] & 0x0F));
    r.r[0x18] = 0x18;       /* calibrate on every IDLE -> RX */
    take();
    go_idle();
    apply(&r);
    give();
    rf_switch(false, true);
    uint32_t dwell = sw->dwell_us ? sw->dwell_us : 1000;
    for (uint16_t n = 0; sw->repeat == 0 || n < sw->repeat; n++) {
        uint16_t first = 0, k = 0;
        for (uint16_t i = 0; i < sw->count; i++) {
            take();
            strobe(S_SIDLE);
            set_freq(sw->start_hz + (uint32_t)i * sw->step_hz);
            strobe(S_SRX);
            give();
            esp_rom_delay_us(dwell);
            take();
            pts[k++] = srp_cc_rssi_x2(read_status(ST_RSSI));
            give();
            if (k == SRP_CC_ROW_MAX || i + 1 == sw->count) {
                srp_cc_row_t row = {n, sw->start_hz, sw->step_hz, sw->count, first, k, NULL};
                size_t len = srp_cc_row_put(s_ev, sizeof(s_ev), &row, pts);
                svc_event(s_svc, SRP_T_CC_SWEEP, s_ev, len);
                first = (uint16_t)(first + k);
                k = 0;
            }
            if ((i & 31) == 31) {
                vTaskDelay(1);  /* let the idle task run */
            }
            if (superseded()) {
                goto out;
            }
        }
        vTaskDelay(1);
    }
out:
    take();
    go_idle();
    give();
}

static void job_rssi(const srp_cc_rssi_req_t *rq)
{
    static int16_t lv[SRP_CC_RSSI_MAX];
    srp_cc_cfg_t c;
    srp_cc_regs_t r;
    current_cfg(&c, &r, SRP_CC_JOB_RSSI);
    uint32_t freq = rq->freq_hz ? rq->freq_hz : c.freq_hz;
    if (rq->rxbw_hz) {
        uint32_t bw;
        r.r[R_MDMCFG4] = (uint8_t)(srp_cc_rxbw_bits(rq->rxbw_hz, &bw) | (r.r[R_MDMCFG4] & 0x0F));
    }
    take();
    go_idle();
    apply(&r);
    set_freq(freq);
    strobe(S_SRX);
    give();
    rf_switch(false, true);
    uint16_t every = rq->interval_ms ? rq->interval_ms : 20;
    uint16_t batch = rq->batch ? rq->batch : 1;
    int64_t next = esp_timer_get_time();
    while (!superseded()) {
        uint32_t t0 = now_ms();
        for (uint16_t i = 0; i < batch && !superseded(); i++) {
            take();
            lv[i] = srp_cc_rssi_x2(read_status(ST_RSSI));
            give();
            next += (int64_t)every * 1000;
            int64_t wait = next - esp_timer_get_time();
            if (wait > 0) {
                vTaskDelay(pdMS_TO_TICKS(wait / 1000) ? pdMS_TO_TICKS(wait / 1000) : 1);
            }
            if (i + 1 == batch) {
                srp_cc_rssi_t ev = {t0, freq, every, batch, NULL};
                size_t len = srp_cc_rssi_put(s_ev, sizeof(s_ev), &ev, lv);
                svc_event(s_svc, SRP_T_CC_RSSI, s_ev, len);
            }
        }
    }
    take();
    go_idle();
    give();
}

static void job_packets(void)
{
    static uint8_t pkt[SRP_CC_PKT_MAX + 2];
    srp_cc_cfg_t c;
    srp_cc_regs_t r;
    current_cfg(&c, &r, SRP_CC_JOB_PACKETS);
    bool longpkt = c.pkt_len > 255;     /* infinite length: read by count, no status bytes */
    take();
    go_idle();
    apply(&r);
    strobe(S_SRX);
    give();
    rf_switch(false, true);
    size_t got = 0, want = 0;
    bool in_packet = false;
    while (!superseded()) {
        take();
        uint8_t n = read_count(ST_RXBYTES);
        bool sync = gpio_get_level(PIN_GDO0);
        if (n & 0x80) {                 /* overflow: start again */
            strobe(S_SIDLE);
            strobe(S_SFRX);
            strobe(S_SRX);
            give();
            in_packet = false;
            got = 0;
            continue;
        }
        n &= 0x7F;
        if (!in_packet && (n > 0 || sync)) {
            in_packet = true;
            got = 0;
            want = 0;
        }
        if (in_packet && n > 0) {
            /* Leave one byte in the FIFO while the packet is still arriving (errata), except
             * for the last bytes of a long packet, which is read by count. */
            size_t k;
            if (longpkt) {
                size_t left = c.pkt_len - got;
                k = n >= left ? left : (n > 1 ? n - 1u : 0);
            } else {
                k = sync ? (n > 1 ? n - 1u : 0) : n;
            }
            if (got + k > sizeof(pkt)) {
                k = sizeof(pkt) - got;
            }
            read_fifo(pkt + got, k);
            got += k;
            if (want == 0 && got > 0) {
                if (longpkt) {
                    want = c.pkt_len;
                } else if (c.len_mode == SRP_CC_LEN_VARIABLE) {
                    want = 1u + pkt[0] + 2u;    /* length byte, data, RSSI and LQI */
                } else {
                    want = c.pkt_len + 2u;
                }
            }
        }
        bool done = in_packet && want && got >= want;
        int16_t rssi_now = longpkt && done ? srp_cc_rssi_x2(read_status(ST_RSSI)) : 0;
        if (done && longpkt) {
            strobe(S_SIDLE);
            strobe(S_SFRX);
            strobe(S_SRX);
        }
        give();
        if (done) {
            srp_cc_packet_t p = {.t_ms = now_ms()};
            if (longpkt) {
                p.rssi_x2 = rssi_now;
                p.lqi = 0x7F;
                p.crc_ok = 2;
                p.len = c.pkt_len;
                p.data = pkt;
            } else {
                size_t body = got - 2;
                const uint8_t *st = pkt + body;
                p.rssi_x2 = srp_cc_rssi_x2(st[0]);
                p.lqi = st[1] & 0x7F;
                p.crc_ok = (c.flags & SRP_CC_F_CRC) ? (st[1] >> 7) : 2;
                bool var = c.len_mode == SRP_CC_LEN_VARIABLE;
                p.len = (uint16_t)(var ? body - 1 : body);
                p.data = var ? pkt + 1 : pkt;
            }
            s_packets++;
            if (!(p.crc_ok == 0 && (c.flags & SRP_CC_F_CRC_DROP))) {
                size_t len = srp_cc_packet_put(s_ev, sizeof(s_ev), &p);
                svc_event(s_svc, SRP_T_CC_PACKETS, s_ev, len);
            }
            in_packet = false;
            got = 0;
            continue;
        }
        if (in_packet && !sync && n == 0 && got > 0 && !longpkt) {
            in_packet = false;          /* the chip dropped it (CRC autoflush, length error) */
            got = 0;
        }
        vTaskDelay(1);
    }
    take();
    go_idle();
    give();
}

/* --- pulses: the RMT receiver times GDO0 --- */

#define PULSE_SYMBOLS 512               /* 1024 durations per receive */
static rmt_symbol_word_t s_sym[PULSE_SYMBOLS];
static QueueHandle_t s_rmt_q;

static bool IRAM_ATTR on_rmt_done(rmt_channel_handle_t ch, const rmt_rx_done_event_data_t *ed, void *ctx)
{
    (void)ch;
    (void)ctx;
    BaseType_t woke = pdFALSE;
    size_t n = ed->num_symbols;
    xQueueSendFromISR(s_rmt_q, &n, &woke);
    return woke == pdTRUE;
}

static void job_pulses(const srp_cc_pulses_req_t *rq)
{
    static uint16_t us[SRP_CC_PULSES_MAX];
    srp_cc_cfg_t c;
    srp_cc_regs_t r;
    current_cfg(&c, &r, SRP_CC_JOB_PULSES);
    /* the pulse job always demodulates OOK, whatever the packet configuration says */
    c.mod = SRP_CC_OOK;
    if (rq->freq_hz) {
        c.freq_hz = rq->freq_hz;
    }
    if (rq->rxbw_hz) {
        c.rxbw_hz = rq->rxbw_hz;
    }
    c.rate_bps = 100000;                /* the demodulator's sampling, not a data rate */
    c.flags &= (uint8_t)~(SRP_CC_F_MANCHESTER | SRP_CC_F_FEC);
    if (srp_cc_build(&c, SRP_CC_JOB_PULSES, &r, NULL)) {
        return;
    }
    uint16_t min_us = rq->min_pulse_us ? rq->min_pulse_us : 30;
    uint32_t end_us = rq->end_gap_us ? rq->end_gap_us : 10000;
    if (end_us > 30000) {
        end_us = 30000;                 /* the RMT's idle limit at 1 MHz */
    }
    uint16_t min_pulses = rq->min_pulses ? rq->min_pulses : 16;

    rmt_channel_handle_t ch = NULL;
    const rmt_rx_channel_config_t rc = {
        .gpio_num = PIN_GDO0,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000,
        .mem_block_symbols = 48,
    };
    if (rmt_new_rx_channel(&rc, &ch) != ESP_OK) {
        ESP_LOGE(TAG, "RMT receiver unavailable");
        return;
    }
    const rmt_rx_event_callbacks_t cbs = {.on_recv_done = on_rmt_done};
    rmt_rx_register_event_callbacks(ch, &cbs, NULL);
    rmt_enable(ch);
    const rmt_receive_config_t rcv = {
        .signal_range_min_ns = 1000,            /* glitch filter; shorter pulses are dropped below */
        .signal_range_max_ns = end_us * 1000u,  /* a gap this long ends the burst */
    };

    take();
    go_idle();
    apply(&r);
    strobe(S_SRX);
    give();
    rf_switch(false, true);

    /* Squelch: track the level while waiting; a burst counts when the level rose above the
     * threshold while it lasted. Automatic threshold: the noise floor plus 8 dB. */
    int32_t floor_x2 = -200 * 16;               /* x16 for a slow average */
    int16_t peak = -300;
    uint32_t loud_ms = 0;
    xQueueReset(s_rmt_q);
    rmt_receive(ch, s_sym, sizeof(s_sym), &rcv);
    while (!superseded()) {
        take();
        int16_t lv = srp_cc_rssi_x2(read_status(ST_RSSI));
        give();
        int16_t squelch = rq->squelch_x2 ? rq->squelch_x2 : (int16_t)(floor_x2 / 16 + 16);
        if (lv > squelch) {
            loud_ms = now_ms();
            if (lv > peak) {
                peak = lv;
            }
        } else {
            floor_x2 += lv - floor_x2 / 16;
        }
        size_t nsym = 0;
        if (xQueueReceive(s_rmt_q, &nsym, pdMS_TO_TICKS(2)) != pdTRUE) {
            continue;
        }
        uint32_t t_end = now_ms();
        /* durations, carrier-on first */
        uint16_t n = 0;
        uint32_t total = 0;
        for (size_t i = 0; i < nsym && n + 2 <= SRP_CC_PULSES_MAX; i++) {
            const rmt_symbol_word_t *w = &s_sym[i];
            uint16_t d[2] = {(uint16_t)w->duration0, (uint16_t)w->duration1};
            uint8_t l[2] = {(uint8_t)w->level0, (uint8_t)w->level1};
            for (int j = 0; j < 2; j++) {
                if (d[j] == 0) {
                    continue;
                }
                total += d[j];
                if (n == 0 && !l[j]) {
                    continue;           /* leading gap */
                }
                bool want_on = (n % 2) == 0;
                if ((bool)l[j] == want_on) {
                    us[n++] = d[j];
                } else if (n) {
                    us[n - 1] = (uint16_t)(us[n - 1] + d[j] > 65535 ? 65535 : us[n - 1] + d[j]);
                }
            }
        }
        /* fold glitches into their neighbours */
        uint16_t m = 0;
        for (uint16_t i = 0; i < n; i++) {
            if (us[i] < min_us && m > 0 && i + 1 < n) {
                uint32_t merged = (uint32_t)us[m - 1] + us[i] + us[i + 1];
                us[m - 1] = (uint16_t)(merged > 65535 ? 65535 : merged);
                i++;
            } else {
                us[m++] = us[i];
            }
        }
        if (m % 2 == 0 && m > 0) {
            m--;                        /* end on a pulse: the closing gap is the end marker */
        }
        uint32_t t_start = t_end - (total / 1000u) - 1;
        bool loud = loud_ms && (int32_t)(loud_ms - t_start) >= 0;
        if (m >= min_pulses && loud) {
            s_bursts++;
            srp_cc_pulses_t ev = {t_start, c.freq_hz, peak, m, NULL};
            size_t len = srp_cc_pulses_put(s_ev, sizeof(s_ev), &ev, us);
            svc_event(s_svc, SRP_T_CC_PULSES, s_ev, len);
        }
        peak = -300;
        rmt_receive(ch, s_sym, sizeof(s_sym), &rcv);
    }
    rmt_disable(ch);
    rmt_del_channel(ch);
    gpio_reset_pin(PIN_GDO0);
    gpio_set_direction(PIN_GDO0, GPIO_MODE_INPUT);
    take();
    go_idle();
    give();
}

static void job_tx(const srp_cc_tx_t *t, const srp_cc_cfg_t *checked, uint8_t region)
{
    srp_cc_cfg_t c = *checked;
    srp_cc_regs_t r;
    srp_cc_build(&c, SRP_CC_JOB_PACKETS, &r, NULL);     /* checked when it was accepted */
    uint16_t times = t->repeat ? t->repeat : 1;
    uint32_t air1 = srp_cc_air_ms(&c, t->len);
    uint32_t t0 = now_ms(), t_on = 0, t_off = 0;
    uint16_t sent = 0;
    take();
    go_idle();
    apply(&r);
    give();
    rf_switch(true, false);
    /* The region the job was checked under must still hold: a change (a new app, the user)
     * ends it before the next packet. */
    for (uint16_t k = 0; k < times && !superseded() && s_svc->region == region; k++) {
        /* US/Canada: stop at 1 s whatever the plan said */
        if (region == SRP_REGION_US_CA && sent &&
            now_ms() - t_on + air1 + TX_OVERHEAD_MS > SRP_CC_USCA_MAX_MS) {
            break;
        }
        uint8_t buf[256];
        size_t n = 0;
        if (c.len_mode == SRP_CC_LEN_VARIABLE) {
            buf[n++] = (uint8_t)t->len;
        }
        memcpy(buf + n, t->data, t->len);
        n += t->len;
        take();
        strobe(S_SFTX);
        size_t first = n > 64 ? 64 : n;
        write_burst(R_FIFO, buf, first);
        strobe(S_STX);
        if (!sent) {
            t_on = now_ms();
        }
        size_t off = first;
        give();
        /* refill as the FIFO drains, then wait for the chip to go idle (TXOFF_MODE) */
        uint32_t limit = now_ms() + srp_cc_air_ms(&c, t->len) + 100;
        for (;;) {
            take();
            uint8_t inq = read_count(ST_TXBYTES) & 0x7F;
            if (off < n && inq < 32) {
                size_t k2 = n - off > (size_t)(60 - inq) ? (size_t)(60 - inq) : n - off;
                write_burst(R_FIFO, buf + off, k2);
                off += k2;
            }
            uint8_t st = read_status(ST_MARCSTATE) & 0x1F;
            give();
            if ((off >= n && st == MARC_IDLE) || (int32_t)(now_ms() - limit) > 0) {
                break;
            }
            vTaskDelay(1);
        }
        sent++;
        t_off = now_ms();
        if (k + 1 < times && t->gap_ms) {
            vTaskDelay(pdMS_TO_TICKS(t->gap_ms) ? pdMS_TO_TICKS(t->gap_ms) : 1);
        }
    }
    take();
    go_idle();
    give();
    if (sent) {
        /* the quiet time follows what happened when it ran later or longer than planned */
        xSemaphoreTake(s_duty_lock, portMAX_DELAY);
        srp_cc_duty_done(&s_duty, t_off, t_off - t_on);
        xSemaphoreGive(s_duty_lock);
    }
    s_tx_count += sent;
    srp_cc_txdone_t d = {sent, t->len, now_ms() - t0};
    size_t len = srp_cc_txdone_put(s_ev, sizeof(s_ev), &d);
    svc_event(s_svc, SRP_T_CC_TX, s_ev, len);
}

static void task(void *arg)
{
    (void)arg;
    static job_t j;
    for (;;) {
        s_running = 0;
        xQueueReceive(s_jobs, &j, portMAX_DELAY);
        s_running = j.type;
        switch (j.type) {
        case SRP_T_CC_SWEEP:   job_sweep(&j.u.sweep); break;
        case SRP_T_CC_RSSI:    job_rssi(&j.u.rssi); break;
        case SRP_T_CC_PACKETS: job_packets(); break;
        case SRP_T_CC_PULSES:  job_pulses(&j.u.pulses); break;
        case SRP_T_CC_TX:
            j.u.tx.tx.data = j.u.tx.data;
            job_tx(&j.u.tx.tx, &j.u.tx.cfg, j.u.tx.region);
            break;
        default:
            take();
            go_idle();
            give();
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
    srp_cc_info_t i = {
        .partnum = s_part,
        .version = s_ver,
        .job = s_running,
        .rated_lo_hz = RATED_LO_HZ,
        .rated_hi_hz = RATED_HI_HZ,
        .packets = s_packets,
        .bursts = s_bursts,
        .tx_count = s_tx_count,
    };
    portENTER_CRITICAL(&s_cfg_mux);
    i.freq_hz = s_cfg.freq_hz;
    portEXIT_CRITICAL(&s_cfg_mux);
    if (xSemaphoreTake(s_spi, pdMS_TO_TICKS(50)) == pdTRUE) {
        i.marcstate = read_status(ST_MARCSTATE) & 0x1F;
        xSemaphoreGive(s_spi);
    }
    *rsp_len = srp_cc_info_put(rsp, cap, &i);
    return SRP_OK;
}

static int h_config(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    srp_cc_cfg_t c, a;
    if (!srp_cc_cfg_get(req->payload, req->len, &c)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    srp_cc_regs_t r;
    const char *why = srp_cc_build(&c, SRP_CC_JOB_PACKETS, &r, &a);
    if (why) {
        svc_err_text(s, why);
        return SRP_ERR_BAD_PAYLOAD;
    }
    portENTER_CRITICAL(&s_cfg_mux);
    s_cfg = c;
    s_regs = r;
    portEXIT_CRITICAL(&s_cfg_mux);
    job_t stop = {.type = SRP_T_CC_STOP};
    post(&stop);
    *rsp_len = srp_cc_cfg_put(rsp, cap, &a);
    return SRP_OK;
}

static int h_sweep(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    job_t j = {.type = SRP_T_CC_SWEEP};
    if (!srp_cc_sweep_get(req->payload, req->len, &j.u.sweep)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    const srp_cc_sweep_t *w = &j.u.sweep;
    uint64_t last = (uint64_t)w->start_hz + (uint64_t)w->step_hz * (w->count ? w->count - 1u : 0);
    if (w->count == 0 || w->count > SRP_CC_SWEEP_MAX || w->step_hz < 1000 || !srp_cc_freq_ok(w->start_hz) ||
        last > UINT32_MAX || !srp_cc_freq_ok((uint32_t)last)) {
        svc_err_text(s, "sweep outside the chip's bands, or too many points");
        return SRP_ERR_BAD_PAYLOAD;
    }
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_packets(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)rsp;
    (void)cap;
    if (req->len < 1) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    job_t j = {.type = req->payload[0] ? SRP_T_CC_PACKETS : SRP_T_CC_STOP};
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_pulses(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    job_t j = {.type = SRP_T_CC_PULSES};
    if (!srp_cc_pulses_req_get(req->payload, req->len, &j.u.pulses)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    if (j.u.pulses.freq_hz && !srp_cc_freq_ok(j.u.pulses.freq_hz)) {
        svc_err_text(s, "frequency outside the chip's bands");
        return SRP_ERR_BAD_PAYLOAD;
    }
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_rssi(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    job_t j = {.type = SRP_T_CC_RSSI};
    if (!srp_cc_rssi_req_get(req->payload, req->len, &j.u.rssi)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    srp_cc_rssi_req_t *q = &j.u.rssi;
    if ((q->freq_hz && !srp_cc_freq_ok(q->freq_hz)) || q->interval_ms > 1000 || q->batch > SRP_CC_RSSI_MAX) {
        svc_err_text(s, "frequency, interval (1-1000 ms) or batch out of range");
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
    job_t j = {.type = SRP_T_CC_TX};
    srp_cc_tx_t *t = &j.u.tx.tx;
    if (!srp_cc_tx_get(req->payload, req->len, t)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    srp_cc_cfg_t c;
    portENTER_CRITICAL(&s_cfg_mux);
    c = s_cfg;
    portEXIT_CRITICAL(&s_cfg_mux);
    if (t->len == 0 || t->len > 255 || (c.len_mode == SRP_CC_LEN_FIXED && t->len != c.pkt_len) ||
        (c.len_mode == SRP_CC_LEN_VARIABLE && t->len > c.pkt_len)) {
        svc_err_text(s, "length does not fit the configuration (at most 255 bytes)");
        return SRP_ERR_BAD_PAYLOAD;
    }
    uint32_t dur = srp_cc_tx_ms(&c, t->len, t->repeat, t->gap_ms, TX_OVERHEAD_MS);
    char why[64];
    xSemaphoreTake(s_duty_lock, portMAX_DELAY);
    uint32_t now = now_ms();
    const char *no = srp_cc_tx_check(s->region, &c, dur, &s_duty, now, why, sizeof(why));
    if (!no) {
        srp_cc_duty_note(&s_duty, now + dur, dur);
    }
    xSemaphoreGive(s_duty_lock);
    if (no) {
        svc_err_text(s, no);
        return SRP_ERR_DENIED;
    }
    memcpy(j.u.tx.data, t->data, t->len);
    t->data = NULL;
    j.u.tx.cfg = c;
    j.u.tx.region = s->region;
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
    job_t j = {.type = SRP_T_CC_STOP};
    post(&j);
    *rsp_len = 0;
    return SRP_OK;
}

/* ---------- module ---------- */

static bool probe(void)
{
    if (c5r_spibus_add(CONFIG_C5R_CC1101_SPI_HZ, &s_dev) != ESP_OK) {
        return false;
    }
    gpio_reset_pin(PIN_CS);
    gpio_set_direction(PIN_CS, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_CS, 1);
    /* PARTNUM and VERSION only: the reads are no-ops to an nRF24 on the same chip select */
    s_part = read_status(ST_PARTNUM);
    s_ver = read_status(ST_VERSION);
    bool ok = s_part == 0x00 && (s_ver == 0x14 || s_ver == 0x04 || s_ver == 0x17);
    ESP_LOGI(TAG, "probe on CS %d: partnum 0x%02x version 0x%02x: %s", PIN_CS, s_part, s_ver,
             ok ? "CC1101" : "absent");
    s_found = ok;
    return ok;
}

/* For the nRF24 module (mod_nrf24.c), which shares this chip select: true when the probe found the CC1101. */
bool c5r_cc1101_found(void)
{
    return s_found;
}

static void init(svc_t *s)
{
    s_svc = s;
    s_spi = xSemaphoreCreateMutex();
    s_duty_lock = xSemaphoreCreateMutex();
    s_jobs = xQueueCreate(1, sizeof(job_t));
    s_rmt_q = xQueueCreate(4, sizeof(size_t));
    gpio_reset_pin(PIN_GDO0);
    gpio_set_direction(PIN_GDO0, GPIO_MODE_INPUT);
    if (PIN_TXEN >= 0) {
        gpio_reset_pin(PIN_TXEN);
        gpio_set_direction(PIN_TXEN, GPIO_MODE_OUTPUT);
    }
    if (PIN_RXEN >= 0) {
        gpio_reset_pin(PIN_RXEN);
        gpio_set_direction(PIN_RXEN, GPIO_MODE_OUTPUT);
    }
    rf_switch(false, false);
    strobe(S_SRES);
    vTaskDelay(pdMS_TO_TICKS(2));
    /* a usable default: 433.92 MHz OOK, 4.8 kBaud, the chip's minimum power */
    srp_cc_cfg_t c = {
        .freq_hz = 433920000, .mod = SRP_CC_OOK, .rate_bps = 4800, .dev_hz = 0, .rxbw_hz = 270000,
        .sync_mode = SRP_CC_SYNC_16_16, .sync_word = 0xD391, .len_mode = SRP_CC_LEN_VARIABLE,
        .pkt_len = 61, .flags = SRP_CC_F_CRC, .preamble = 4, .tx_dbm = SRP_CC_TX_MIN,
    };
    s_cfg = c;
    srp_cc_build(&s_cfg, SRP_CC_JOB_PACKETS, &s_regs, NULL);
    apply(&s_regs);
    strobe(S_SCAL);
    svc_register(s, SRP_T_CC_INFO, h_info);
    svc_register(s, SRP_T_CC_CONFIG, h_config);
    svc_register(s, SRP_T_CC_SWEEP, h_sweep);
    svc_register(s, SRP_T_CC_PACKETS, h_packets);
    svc_register(s, SRP_T_CC_PULSES, h_pulses);
    svc_register(s, SRP_T_CC_RSSI, h_rssi);
    svc_register(s, SRP_T_CC_TX, h_tx);
    svc_register(s, SRP_T_CC_STOP, h_stop);
    xTaskCreate(task, "cc1101", 4096, NULL, 5, NULL);
}

const c5r_module_t c5r_mod_cc1101 = {
    .name = "cc1101",
    .cap = SRP_CAP_CC1101,
    .probe = probe,
    .init = init,
};

#endif /* CONFIG_C5R_MOD_CC1101 */
