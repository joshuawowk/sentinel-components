/*
 * audio_stop() (tab5_audio.c, included) while other tasks read and write (issue 185), over fakes of FreeRTOS, I2S and
 * the codecs. Another task's turn is a hook: it runs wherever audio_stop() could be interrupted. i2s_channel_disable()
 * is as in ESP-IDF: it hangs when a read or a write is on the channel, or comes to it before it is done.
 */
#include <stdlib.h>
#include "t.h"
#include "../../tab5_audio/tab5_audio.c"

const int fake_if;
int fake_deleted;
static int s_chans, s_devs;             /* channels and codec devices that exist */
static uint32_t s_now;
static int s_delays, s_io, s_closed, s_open_calls;
static bool s_amp;
static void (*s_other)(void);           /* the other task, whenever it gets to run */
static size_t s_frames, s_loud_end;     /* frames written, and the frame after the last one that was not silence */
static bool s_loud_right, s_loud_amp_off;
static void (*s_on_write)(void);
static uint32_t s_under_way;            /* the time at which the read under way gives its lock back; 0: none */
static SemaphoreHandle_t s_busy_lock;

static void others_run(void)
{
    void (*f)(void) = s_other;
    s_other = NULL;                     /* not from within itself */
    if (f) {
        f();
    }
    s_other = f;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return calloc(1, sizeof(*(SemaphoreHandle_t)0)); }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    if (s->held && s == s_busy_lock && s_under_way && (wait == portMAX_DELAY || s_now + wait >= s_under_way)) {
        s_now = s_under_way;            /* it ends in time */
        s_under_way = 0;
        s->held = 0;
    }
    if (s->held) {
        if (wait == portMAX_DELAY) {
            printf("FAIL: waits forever\n");
            exit(1);
        }
        s_now += wait;
        return pdFALSE;
    }
    return s->held = 1;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { CHECK(s->held); s->held = 0; return pdTRUE; }
void vTaskDelay(TickType_t t) { s_now += t; s_delays++; }
TickType_t xTaskGetTickCount(void) { return s_now; }

esp_err_t i2s_new_channel(const i2s_chan_config_t *c, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx)
{
    (void)c;
    *tx = calloc(1, sizeof(**tx));
    s_chans++;
    if (rx) {
        *rx = calloc(1, sizeof(**rx));
        s_chans++;
    }
    return ESP_OK;
}
esp_err_t i2s_del_channel(i2s_chan_handle_t c)
{
    CHECK(!c->on);                      /* the driver refuses a running one */
    free(c);
    s_chans--;
    return ESP_OK;
}
esp_err_t i2s_channel_enable(i2s_chan_handle_t c) { c->on = true; return ESP_OK; }
esp_err_t i2s_channel_disable(i2s_chan_handle_t c)
{
    c->on = false;
    int io = s_io;
    others_run();
    if (s_io != io) {
        printf("FAIL: a read takes the channel's semaphore again and again\n");
        exit(1);
    }
    return ESP_OK;
}
esp_err_t i2s_channel_read(i2s_chan_handle_t c, void *b, size_t n, size_t *done, uint32_t ms)
{
    (void)b; (void)ms;
    s_io++;
    *done = c->on ? n : 0;
    return c->on ? ESP_OK : ESP_ERR_INVALID_STATE;
}
esp_err_t i2s_channel_write(i2s_chan_handle_t c, const void *b, size_t n, size_t *done, uint32_t ms)
{
    const int16_t *lr = b;
    for (size_t i = 0; i < n / 4; i++, s_frames++) {
        if (lr[2 * i] || lr[2 * i + 1]) {
            s_loud_end = s_frames + 1;
            s_loud_right |= lr[2 * i + 1] != 0;
            s_loud_amp_off |= !s_amp;
        }
    }
    if (s_on_write) {
        s_on_write();
    }
    return i2s_channel_read(c, (void *)b, n, done, ms);
}
static bool s_no_codec;
esp_codec_dev_handle_t esp_codec_dev_new(const esp_codec_dev_cfg_t *c)
{
    (void)c;
    if (s_no_codec) {
        return NULL;
    }
    s_devs++;
    return calloc(1, sizeof(*(esp_codec_dev_handle_t)0));
}
void esp_codec_dev_delete(esp_codec_dev_handle_t d) { CHECK(!d->open); free(d); s_devs--; }
int esp_codec_dev_open(esp_codec_dev_handle_t d, const esp_codec_dev_sample_info_t *i)
{
    (void)i;
    s_open_calls++;
    d->open = s_tx->on = true;
    if (s_rx) {
        s_rx->on = true;
    }
    others_run();
    return ESP_CODEC_DEV_OK;
}
int esp_codec_dev_close(esp_codec_dev_handle_t d)
{
    d->open = false;
    s_closed++;
    return i2s_channel_disable(d == s_out ? s_tx : s_rx);
}
void *board_i2c(void) { return &s_now; }
esp_err_t board_set_speaker_amp(bool on) { s_amp = on; others_run(); return ESP_OK; }
int board_hp_detect_raw(void) { return 0; }
static void (*s_at_restart)(void);
static bool s_handler_first;
esp_err_t board_on_restart(void (*fn)(void)) { s_at_restart = fn; s_handler_first = !s_tx; return ESP_OK; }

/* audio_init() in another task while audio_stop() closes the channels: it has to come to the lock and wait there. */
static bool s_init_waits;
static void inits(void)
{
    if (!s_ready && s_tx_lock->held) {
        s_init_waits = true;        /* xSemaphoreTake(portMAX_DELAY) on it: nothing goes on until the stop has given it back */
        return;
    }
    audio_init(48000);
}
static void leaves(void) { if (s_open_calls && s_tx_lock->held) { s_at_restart(); } }
static int16_t s_buf[64 * AUDIO_IN_CHANNELS];
static size_t s_got;
static void reads(void)
{
    s_got = audio_read(s_buf, 64, 20);
    s_got += audio_write(s_buf, 64, 20);
}

static void stops_mid_tone(void)
{
    if (s_loud_end) {
        s_on_write = NULL;
        audio_stop();
    }
}

static void tones(void)
{
    CHECK(audio_init(48000) == ESP_OK);
    CHECK(audio_tone(10, 100) == ESP_ERR_INVALID_ARG && audio_tone(24000, 100) == ESP_ERR_INVALID_ARG);
    CHECK(audio_tone(1000, 0) == ESP_ERR_INVALID_ARG && audio_tone(1000, AUDIO_TONE_MAX_MS + 1) == ESP_ERR_INVALID_ARG);

    /* The amplifier is on for every sample that is not silence and off afterwards; the DMA ring has no more of the
     * tone by then; the right channel stays silent. */
    s_frames = s_loud_end = 0;
    CHECK(!s_amp && audio_tone(1000, 100) == ESP_OK);
    CHECK(!s_amp && !audio_speaker_on() && !s_loud_amp_off && !s_loud_right);
    CHECK(s_loud_end > 0 && s_frames - s_loud_end >= (AUD_DMA_DESC + 1) * AUD_DMA_FRAMES);
    CHECK(s_frames == 48000 * TONE_LEAD_MS / 1000 + 4800 + (AUD_DMA_DESC + 1) * AUD_DMA_FRAMES);
    CHECK(!s_tone_lock->held && !s_tx_lock->held);

    /* A speaker the app had on stays on. */
    audio_speaker(true);
    CHECK(audio_tone(1000, 10) == ESP_OK && s_amp && audio_speaker_on());
    audio_speaker(false);

    /* audio_stop() in the middle of a tone: it ends, and the amplifier stays off. */
    s_frames = s_loud_end = 0;
    s_on_write = stops_mid_tone;
    CHECK(audio_tone(1000, 1000) == ESP_ERR_INVALID_STATE && !s_amp && !audio_ready() && s_frames < 48000);
    CHECK(!s_tone_lock->held && !s_tx_lock->held);
}

/* The output alone, and the way to both and back. */
static void output_only(void)
{
    s_leaving = false;
    audio_stop();
    audio_set_volume(30);

    /* A tone when nothing is started: no receive channel, one codec, the volume as set, the speaker off after it. */
    s_frames = s_loud_end = 0;
    CHECK(audio_tone(1000, 10) == ESP_OK);
    CHECK(s_chans == 1 && s_devs == 1 && !s_rx && !s_in && audio_volume() == 30 && !s_amp && s_loud_end > 0);
    CHECK(audio_output_ready() && !audio_ready() && audio_rate() == 48000);
    s_delays = s_io = 0;
    CHECK(audio_read(s_buf, 64, 20) == 0 && s_delays == 1 && s_io == 0);
    CHECK(audio_write(s_buf, 64, 20) == 64 && audio_set_mic_gain(30) == ESP_OK && audio_init_output(48000) == ESP_OK);

    /* A speaker the app has on stays on through the tone's own start, with the amplifier off while it starts. */
    audio_stop();
    CHECK(audio_speaker(true) == ESP_OK && audio_tone(1000, 10) == ESP_OK && s_amp && audio_speaker_on());
    CHECK(audio_speaker(false) == ESP_OK && audio_set_volume(40) == ESP_OK && !s_dev_lock->held);

    /* audio_stop() and the restart's handler know this state. */
    audio_stop();
    CHECK(!s_tx->on && !audio_output_ready() && !s_tx_lock->held && !s_rx_lock->held);

    /* audio_init() brings the microphones: everything made anew, nothing left over, muted as always. */
    CHECK(audio_init_output(48000) == ESP_OK && audio_volume() == 0 && s_chans == 1);
    int deleted = fake_deleted;
    CHECK(audio_init(48000) == ESP_OK && audio_ready() && s_chans == 2 && s_devs == 2 && s_rx->on && s_tx->on);
    CHECK(fake_deleted == deleted + 4 && audio_read(s_buf, 64, 20) == 64);
    CHECK(!s_tone_lock->held && !s_tx_lock->held && !s_rx_lock->held && !s_dev_lock->held && !s_switching);
    CHECK(audio_set_volume(20) == ESP_OK && audio_set_mic_gain(30) == ESP_OK && !s_dev_lock->held);
    /* The output alone does not take the microphones away from who has them. */
    CHECK(audio_init_output(48000) == ESP_OK && audio_tone(1000, 10) == ESP_OK && audio_ready() && s_chans == 2);

    /* After a stop, a tone starts without them again and their channel is gone. */
    audio_stop();
    CHECK(audio_tone(1000, 10) == ESP_OK && s_chans == 1 && s_devs == 1 && !audio_ready());
    for (int i = 0; i < 5; i++) {
        CHECK(audio_init(48000) == ESP_OK);
        audio_stop();
        CHECK(audio_tone(1000, 10) == ESP_OK);
    }
    CHECK(s_chans == 1 && s_devs == 1);

    /* A restart while the microphones are being added: the start stops what it made. */
    s_other = leaves;
    CHECK(audio_init(48000) == ESP_ERR_INVALID_STATE && !audio_output_ready() && !s_tx->on && !s_rx->on);
    s_other = NULL;
    CHECK(audio_tone(1000, 10) == ESP_ERR_INVALID_STATE && !s_amp && !s_tone_lock->held);
    CHECK(audio_init_output(48000) == ESP_ERR_INVALID_STATE);

    /* The first sound of an app that only plays tones registers the restart's handler before the DMA. */
    s_leaving = false;
    audio_stop();
    teardown();
    s_handler = false;
    s_at_restart = NULL;
    s_handler_first = false;
    CHECK(audio_tone(1000, 10) == ESP_OK && s_at_restart && s_handler_first);
    s_at_restart();
    CHECK(!audio_output_ready() && !s_tx->on);
}

int main(void)
{
    CHECK(audio_read(s_buf, 64, 20) == 0 && s_delays == 1);         /* before audio_init(): a pause, no channel */
    /* The restart's handler is there before the channels, also when the start fails after them. */
    s_no_codec = true;
    CHECK(audio_init(48000) != ESP_OK && s_handler_first && s_at_restart && s_tx && s_tx->on && !audio_ready());
    audio_stop();
    CHECK(!s_tx->on && !s_rx->on && !s_tx_lock->held && !s_rx_lock->held && !s_closed);
    s_no_codec = false;
    CHECK(audio_init(48000) == ESP_OK);
    s_delays = s_io = 0;
    CHECK(audio_read(s_buf, 64, 20) == 64 && audio_write(s_buf, 64, 20) == 64 && s_io == 2 && !s_delays);
    CHECK(audio_read(NULL, 64, 20) == 0 && audio_read(s_buf, 0, 20) == 0 && !s_delays);

    /* A task that reads and writes without a pause gets to run at every point of the way out. */
    audio_speaker(true);
    s_other = reads;
    s_io = 0;
    audio_stop();
    CHECK(s_io == 0 && s_got == 0 && s_delays > 0 && s_closed == 2);
    CHECK(!s_amp && !audio_speaker_on() && !audio_ready() && !s_tx->on && !s_rx->on);
    CHECK(!s_tx_lock->held && !s_rx_lock->held);
    s_other = NULL;
    audio_stop();                                                   /* a second one closes nothing twice */
    CHECK(s_closed == 2);

    /* It starts again. */
    CHECK(audio_init(48000) == ESP_OK && audio_read(s_buf, 64, 20) == 64);

    /* A read under way is waited for. */
    s_rx_lock->held = 1;
    s_busy_lock = s_rx_lock;
    uint32_t t0 = s_now;
    s_under_way = s_now + 100;
    audio_stop();
    CHECK(s_now - t0 == 100 && !s_rx_lock->held && s_closed == 4);

    /* One that does not end is not, nor is its lock given back for it; both directions share the limit. */
    CHECK(audio_init(48000) == ESP_OK);
    s_rx_lock->held = s_tx_lock->held = 1;
    s_under_way = 0;
    t0 = s_now;
    audio_stop();
    CHECK(s_now - t0 == STOP_WAIT_MS && s_rx_lock->held && s_tx_lock->held && s_closed == 6 && !audio_ready());
    s_rx_lock->held = s_tx_lock->held = 0;

    /* A change of rate that waited for the locks meanwhile opens nothing again. */
    int opened = s_open_calls;
    CHECK(audio_set_rate(44100) == ESP_ERR_INVALID_STATE && s_open_calls == opened);

    /* An audio_init() during the stop does not open the codecs under it. */
    CHECK(audio_init(48000) == ESP_OK);
    s_other = inits;
    audio_stop();
    s_other = NULL;
    CHECK(s_init_waits && !s_tx->on && !s_rx->on);

    /* A restart that gives up on an audio_init() under way: that one stops the channels itself. */
    s_other = leaves;
    CHECK(audio_init(48000) == ESP_ERR_INVALID_STATE && s_leaving && !audio_ready() && !s_tx->on && !s_rx->on && !s_open);
    s_other = NULL;
    s_leaving = false;

    /* After the restart's stop nothing starts again. */
    CHECK(audio_init(48000) == ESP_OK);
    s_at_restart();
    opened = s_open_calls;
    CHECK(!audio_ready() && audio_init(48000) == ESP_ERR_INVALID_STATE && s_open_calls == opened && !s_tx->on && !s_tx_lock->held);
    s_leaving = false;
    tones();
    output_only();
    return DONE();
}
