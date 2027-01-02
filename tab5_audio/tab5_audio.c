/*
 * Tab5 audio, after M5Stack's BSP (M5Tab5-UserDemo, m5stack_tab5.c, MIT): I2S port 1 as master
 * in full duplex on MCLK 30, BCLK 27, WS 29, DOUT 26 (to the ES8388), DIN 28 (from the ES7210);
 * output in standard (Philips) stereo, input in TDM with four slots. esp_codec_dev configures
 * both codecs over I2C and sets the I2S clocks when a direction is opened; samples are read and
 * written on the I2S channels directly, so that callers get their timeouts.
 *
 * Output only (audio_init_output(), audio_tone()) makes the transmit channel and the ES8388 alone: no receive
 * channel, so no DMA brings the microphones' samples in, and the ES7210 is not set up. Going from one to the other
 * deletes the channels and the codec objects and makes them anew, so that a start with the microphones is the same
 * whether there was sound before or not.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "board.h"
#include "tab5_audio.h"
#include "tone.h"

static const char *TAG = "audio";

#define AUD_I2S_PORT    I2S_NUM_1
#define AUD_MCLK        30
#define AUD_BCLK        27
#define AUD_WS          29
#define AUD_DOUT        26
#define AUD_DIN         28
#define AUD_DMA_DESC    6       /* DMA buffers per direction */
#define AUD_DMA_FRAMES  480     /* frames per buffer */

#define TONE_LEAD_MS    40      /* silence before a tone, while the speaker amplifier comes up */
#define TONE_CHUNK      240     /* frames per audio_write() (960 bytes of the caller's stack) */
#define TONE_WRITE_MS   200
#define TONE_RATE       48000   /* what audio_tone() starts the output at */

static i2s_chan_handle_t s_tx, s_rx;
static const audio_codec_data_if_t *s_data_if;
static const audio_codec_ctrl_if_t *s_out_ctrl, *s_in_ctrl;
static const audio_codec_gpio_if_t *s_gpio;
static const audio_codec_if_t *s_out_if, *s_in_if;
static esp_codec_dev_handle_t s_out, s_in;
/* One lock per direction, so that a write waiting for room in the DMA queue never holds up the
 * capture side; a rate change takes both. */
static SemaphoreHandle_t s_tx_lock, s_rx_lock;
static SemaphoreHandle_t s_tone_lock;       /* one audio_tone() at a time */
/* The codec objects, for the calls that take neither of the above (volume, microphone gain), so that they do not wait
 * behind a write or a read. Taken last. */
static SemaphoreHandle_t s_dev_lock;
static uint32_t s_rate;
static int s_volume;
static float s_gain = 24.0f;
static bool s_speaker, s_open, s_handler;
static volatile bool s_leaving;     /* the restart has stopped the sound for good */
static volatile bool s_ready;       /* false: nothing below touches the channels or the codecs */
static bool s_full;                 /* the channels and codecs there are include the microphones' */
static volatile bool s_switching;   /* they are being replaced */

static const i2s_std_gpio_config_t *std_gpio(void)
{
    static const i2s_std_gpio_config_t g = {
        .mclk = AUD_MCLK, .bclk = AUD_BCLK, .ws = AUD_WS, .dout = AUD_DOUT, .din = AUD_DIN,
    };
    return &g;
}

static esp_err_t i2s_start(uint32_t rate, bool full)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(AUD_I2S_PORT, I2S_ROLE_MASTER);
    cc.auto_clear = true;       /* an underrun plays silence, not the last buffer again */
    cc.dma_desc_num = AUD_DMA_DESC;
    cc.dma_frame_num = AUD_DMA_FRAMES;
    s_full = full;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&cc, &s_tx, full ? &s_rx : NULL), TAG, "i2s channels");

    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = *std_gpio(),
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &sc), TAG, "i2s tx");

    if (full) {
        i2s_tdm_config_t tc = {
            .clk_cfg = {
                .sample_rate_hz = rate,
                .clk_src = I2S_CLK_SRC_DEFAULT,
                .mclk_multiple = I2S_MCLK_MULTIPLE_256,
                .bclk_div = 8,
            },
            .slot_cfg = {
                .data_bit_width = I2S_DATA_BIT_WIDTH_16BIT,
                .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
                .slot_mode = I2S_SLOT_MODE_STEREO,
                .slot_mask = I2S_TDM_SLOT0 | I2S_TDM_SLOT1 | I2S_TDM_SLOT2 | I2S_TDM_SLOT3,
                .ws_width = I2S_TDM_AUTO_WS_WIDTH,
                .ws_pol = false,
                .bit_shift = true,
                .left_align = false,
                .big_endian = false,
                .bit_order_lsb = false,
                .skip_mask = false,
                .total_slot = I2S_TDM_AUTO_SLOT_NUM,
            },
            .gpio_cfg = {
                .mclk = AUD_MCLK, .bclk = AUD_BCLK, .ws = AUD_WS, .dout = AUD_DOUT, .din = AUD_DIN,
            },
        };
        ESP_RETURN_ON_ERROR(i2s_channel_init_tdm_mode(s_rx, &tc), TAG, "i2s rx");
    }
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "tx enable");
    if (full) {
        ESP_RETURN_ON_ERROR(i2s_channel_enable(s_rx), TAG, "rx enable");
    }
    return ESP_OK;
}

static esp_err_t codecs_new(void)
{
    audio_codec_i2s_cfg_t ic = {.port = AUD_I2S_PORT, .rx_handle = s_rx, .tx_handle = s_tx};
    s_data_if = audio_codec_new_i2s_data(&ic);
    ESP_RETURN_ON_FALSE(s_data_if, ESP_FAIL, TAG, "i2s data interface");

    audio_codec_i2c_cfg_t out_i2c = {.port = 0, .addr = ES8388_CODEC_DEFAULT_ADDR, .bus_handle = board_i2c()};
    s_out_ctrl = audio_codec_new_i2c_ctrl(&out_i2c);
    ESP_RETURN_ON_FALSE(s_out_ctrl, ESP_FAIL, TAG, "ES8388 control");
    s_gpio = audio_codec_new_gpio();
    es8388_codec_cfg_t ec = {
        .ctrl_if = s_out_ctrl,
        .gpio_if = s_gpio,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .master_mode = false,
        .pa_pin = -1,                   /* the amplifier is E1.P1, switched by audio_speaker() */
        .hw_gain = {.pa_voltage = 5.0, .codec_dac_voltage = 3.3},
    };
    s_out_if = es8388_codec_new(&ec);
    ESP_RETURN_ON_FALSE(s_out_if, ESP_ERR_NOT_FOUND, TAG, "ES8388 did not answer");
    esp_codec_dev_cfg_t oc = {.dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = s_out_if, .data_if = s_data_if};
    s_out = esp_codec_dev_new(&oc);
    ESP_RETURN_ON_FALSE(s_out, ESP_FAIL, TAG, "output device");

    if (!s_full) {
        return ESP_OK;
    }

    audio_codec_i2c_cfg_t in_i2c = {.port = 0, .addr = ES7210_CODEC_DEFAULT_ADDR, .bus_handle = board_i2c()};
    s_in_ctrl = audio_codec_new_i2c_ctrl(&in_i2c);
    ESP_RETURN_ON_FALSE(s_in_ctrl, ESP_FAIL, TAG, "ES7210 control");
    es7210_codec_cfg_t mc = {
        .ctrl_if = s_in_ctrl,
        .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2 | ES7210_SEL_MIC3 | ES7210_SEL_MIC4,
    };
    s_in_if = es7210_codec_new(&mc);
    ESP_RETURN_ON_FALSE(s_in_if, ESP_ERR_NOT_FOUND, TAG, "ES7210 did not answer");
    esp_codec_dev_cfg_t icfg = {.dev_type = ESP_CODEC_DEV_TYPE_IN, .codec_if = s_in_if, .data_if = s_data_if};
    s_in = esp_codec_dev_new(&icfg);
    ESP_RETURN_ON_FALSE(s_in, ESP_FAIL, TAG, "input device");
    return ESP_OK;
}

/* Open what there is at `rate`: input (4 channels) first, as M5Stack's BSP does. */
static esp_err_t codecs_open(uint32_t rate)
{
    esp_codec_dev_sample_info_t in = {.bits_per_sample = 16, .channel = AUDIO_IN_CHANNELS, .sample_rate = rate};
    esp_codec_dev_sample_info_t out = {.bits_per_sample = 16, .channel = 2, .sample_rate = rate};
    if (s_full && esp_codec_dev_open(s_in, &in) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "open input at %u Hz failed", (unsigned)rate);
        return ESP_FAIL;
    }
    if (esp_codec_dev_open(s_out, &out) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "open output at %u Hz failed", (unsigned)rate);
        if (s_full) {
            esp_codec_dev_close(s_in);
        }
        return ESP_FAIL;
    }
    /* The ES8388 keeps its registers across a software reset: start muted, so that nothing
     * left playing by the last image pops out before the app chooses a volume. */
    esp_codec_dev_set_out_mute(s_out, s_volume == 0);
    if (s_volume > 0) {
        esp_codec_dev_set_out_vol(s_out, s_volume);
    }
    if (s_full) {
        esp_codec_dev_set_in_gain(s_in, s_gain);
    }
    s_open = true;
    return ESP_OK;
}

static void codecs_close(void)
{
    if (s_open) {
        esp_codec_dev_set_out_mute(s_out, true);
        esp_codec_dev_close(s_out);
        if (s_full) {
            esp_codec_dev_close(s_in);
        }
        s_open = false;
    }
}

/* Delete the codec objects and the channels (both locks held, the codecs closed), so that they can be made anew with
 * or without the microphones. */
static void teardown(void)
{
    xSemaphoreTake(s_dev_lock, portMAX_DELAY);
#define DROP(p, del) do { if (p) { del(p); p = NULL; } } while (0)
    DROP(s_out, esp_codec_dev_delete);
    DROP(s_in, esp_codec_dev_delete);
    DROP(s_out_if, audio_codec_delete_codec_if);
    DROP(s_in_if, audio_codec_delete_codec_if);
    DROP(s_out_ctrl, audio_codec_delete_ctrl_if);
    DROP(s_in_ctrl, audio_codec_delete_ctrl_if);
    DROP(s_gpio, audio_codec_delete_gpio_if);
    DROP(s_data_if, audio_codec_delete_data_if);
#undef DROP
    xSemaphoreGive(s_dev_lock);
    /* A channel must be stopped to be deleted; on a stopped one the driver only says so. */
    if (s_tx) {
        i2s_channel_disable(s_tx);
        i2s_del_channel(s_tx);
        s_tx = NULL;
    }
    if (s_rx) {
        i2s_channel_disable(s_rx);
        i2s_del_channel(s_rx);
        s_rx = NULL;
    }
}

/* The restart's: nothing starts the channels again behind it, or their DMA would write into the next image. */
static void stop_for_restart(void)
{
    s_leaving = true;
    audio_stop();
}

static void locks_init(void)
{
    if (!s_tx_lock) {
        s_tx_lock = xSemaphoreCreateMutex();
        s_rx_lock = xSemaphoreCreateMutex();
        s_tone_lock = xSemaphoreCreateMutex();
        s_dev_lock = xSemaphoreCreateMutex();
    }
}

/* The tone's and both directions' locks, in this order. */
static void lock_all(void)
{
    xSemaphoreTake(s_tone_lock, portMAX_DELAY);
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    xSemaphoreTake(s_rx_lock, portMAX_DELAY);
}

static void unlock_all(void)
{
    xSemaphoreGive(s_rx_lock);
    xSemaphoreGive(s_tx_lock);
    xSemaphoreGive(s_tone_lock);
}

/* The channels and codecs for `full`, opened at `rate`. */
static esp_err_t make(uint32_t rate, bool full)
{
    if (s_tx && s_full != full) {
        codecs_close();
        teardown();
    }
    if (!s_tx) {
        ESP_RETURN_ON_ERROR(i2s_start(rate, full), TAG, "i2s");
    }
    if (!s_out) {
        ESP_RETURN_ON_ERROR(codecs_new(), TAG, "codecs");
    }
    return codecs_open(rate);
}

/* Both locks held: no audio_stop() is under way. With `keep` (audio_tone() starting by itself) the volume and the
 * speaker stay as the app has set them; else the sound starts muted with the speaker off. Either way the amplifier is
 * off while the codecs are set up. */
static esp_err_t start_locked(uint32_t sample_rate, bool full, bool keep)
{
    ESP_RETURN_ON_FALSE(!s_leaving, ESP_ERR_INVALID_STATE, TAG, "the app is leaving");
    if (!s_handler) {               /* before the first DMA: an exit while this runs, or after it failed, stops it too */
        board_on_restart(stop_for_restart);
        s_handler = true;
    }
    bool speaker = keep && s_speaker;
    board_set_speaker_amp(false);
    s_speaker = false;
    if (!keep) {
        s_volume = 0;
    }
    s_switching = true;
    s_ready = false;                /* from output only to both: nothing reads or writes meanwhile (the locks) */
    esp_err_t err = make(sample_rate, full);
    s_switching = false;
    if (err != ESP_OK) {
        return err;
    }
    s_rate = sample_rate;
    if (s_leaving) {                /* the restart did not wait for this start: stop here what it could not */
        codecs_close();
        i2s_channel_disable(s_tx);
        if (s_rx) {
            i2s_channel_disable(s_rx);
        }
        return ESP_ERR_INVALID_STATE;
    }
    s_ready = true;
    if (speaker) {
        audio_speaker(true);
    }
    ESP_LOGI(TAG, "%s at %u Hz", full ? "ES8388 + ES7210" : "ES8388, output only,", (unsigned)sample_rate);
    return ESP_OK;
}

static esp_err_t start(uint32_t sample_rate, bool full)
{
    if (s_ready && (s_full || !full)) {         /* what is asked for is there: never drop the microphones */
        return sample_rate == s_rate ? ESP_OK : audio_set_rate(sample_rate);
    }
    ESP_RETURN_ON_FALSE(sample_rate >= 8000 && sample_rate <= 48000, ESP_ERR_INVALID_ARG, TAG, "rate");
    ESP_RETURN_ON_FALSE(board_i2c(), ESP_ERR_INVALID_STATE, TAG, "board_init() first");
    locks_init();
    lock_all();                                 /* a tone under way ends first */
    bool other = s_ready && (s_full || !full);  /* another task's start was faster */
    esp_err_t err = other ? ESP_OK : start_locked(sample_rate, full, false);
    unlock_all();
    return other ? audio_set_rate(sample_rate) : err;
}

esp_err_t audio_init(uint32_t sample_rate) { return start(sample_rate, true); }
esp_err_t audio_init_output(uint32_t sample_rate) { return start(sample_rate, false); }

bool audio_ready(void) { return s_ready && s_full; }
bool audio_output_ready(void) { return s_ready; }
uint32_t audio_rate(void) { return s_rate; }

esp_err_t audio_set_rate(uint32_t sample_rate)
{
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "audio_init() first");
    ESP_RETURN_ON_FALSE(sample_rate >= 8000 && sample_rate <= 48000, ESP_ERR_INVALID_ARG, TAG, "rate");
    if (sample_rate == s_rate) {
        return ESP_OK;
    }
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    xSemaphoreTake(s_rx_lock, portMAX_DELAY);
    if (!s_ready) {                 /* audio_stop() came first */
        xSemaphoreGive(s_rx_lock);
        xSemaphoreGive(s_tx_lock);
        return ESP_ERR_INVALID_STATE;
    }
    codecs_close();
    esp_err_t err = codecs_open(sample_rate);
    if (err == ESP_OK) {
        s_rate = sample_rate;
    } else if (codecs_open(s_rate) != ESP_OK) {
        s_ready = false;
    }
    xSemaphoreGive(s_rx_lock);
    xSemaphoreGive(s_tx_lock);
    return err;
}

/* Nothing to read from or write to: a task that calls again and again must not keep its core busy with it. */
static size_t not_ready(void)
{
    vTaskDelay(1);
    return 0;
}

size_t audio_write(const int16_t *lr, size_t frames, uint32_t timeout_ms)
{
    if (!lr || !frames) {
        return 0;
    }
    if (!s_ready) {
        return not_ready();
    }
    size_t done = 0;
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    if (s_ready) {
        i2s_channel_write(s_tx, lr, frames * 2 * sizeof(int16_t), &done, timeout_ms);
    }
    xSemaphoreGive(s_tx_lock);
    return done / (2 * sizeof(int16_t));
}

esp_err_t audio_tone(uint32_t hz, uint32_t ms)
{
    uint32_t rate = s_ready ? s_rate : TONE_RATE;
    ESP_RETURN_ON_FALSE(hz >= AUDIO_TONE_MIN_HZ && hz < rate / 2 && ms >= 1 && ms <= AUDIO_TONE_MAX_MS,
                        ESP_ERR_INVALID_ARG, TAG, "tone");
    ESP_RETURN_ON_FALSE(board_i2c(), ESP_ERR_INVALID_STATE, TAG, "board_init() first");
    locks_init();
    xSemaphoreTake(s_tone_lock, portMAX_DELAY);
    if (!s_ready) {                 /* nobody has started the sound: the output alone, as the app has set it */
        xSemaphoreTake(s_tx_lock, portMAX_DELAY);
        xSemaphoreTake(s_rx_lock, portMAX_DELAY);
        esp_err_t e = s_ready ? ESP_OK : start_locked(TONE_RATE, false, true);
        xSemaphoreGive(s_rx_lock);
        xSemaphoreGive(s_tx_lock);
        if (e != ESP_OK) {
            xSemaphoreGive(s_tone_lock);
            return e;
        }
    }
    rate = s_rate;
    if (hz >= rate / 2) {           /* another start at a lower rate came first */
        xSemaphoreGive(s_tone_lock);
        return ESP_ERR_INVALID_ARG;
    }
    size_t lead = rate * TONE_LEAD_MS / 1000;
    size_t len = (size_t)((uint64_t)rate * ms / 1000);
    /* i2s_channel_write() returns with up to the whole DMA ring still to play: one buffer more of silence than the
     * ring holds, and the last of the tone has left before the amplifier goes off. */
    size_t tail = (AUD_DMA_DESC + 1) * AUD_DMA_FRAMES;
    size_t total = lead + len + tail;
    bool was_on = s_speaker;
    esp_err_t err = was_on ? ESP_OK : audio_speaker(true);
    if (!s_ready) {                 /* audio_stop() came between: it has switched the amplifier off, or is about to */
        err = ESP_ERR_INVALID_STATE;
    }
    int16_t buf[TONE_CHUNK * 2];
    for (size_t pos = 0, n; err == ESP_OK && pos < total; pos += n) {
        n = total - pos < TONE_CHUNK ? total - pos : TONE_CHUNK;
        tone_fill(buf, n, (int64_t)pos - (int64_t)lead, len, hz, rate);
        if (audio_write(buf, n, TONE_WRITE_MS) != n) {
            err = s_ready ? ESP_ERR_TIMEOUT : ESP_ERR_INVALID_STATE;
        }
    }
    if (!was_on) {                  /* only ever off here: after audio_stop() nothing switches it on */
        audio_speaker(false);
    }
    xSemaphoreGive(s_tone_lock);
    return err;
}

esp_err_t audio_set_volume(int percent)
{
    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    s_volume = percent;
    if (!s_ready) {
        return ESP_OK;
    }
    int r = ESP_CODEC_DEV_OK;
    xSemaphoreTake(s_dev_lock, portMAX_DELAY);
    if (s_ready) {                  /* else the start under way applies s_volume */
        r = esp_codec_dev_set_out_mute(s_out, percent == 0);
        if (percent > 0) {
            r |= esp_codec_dev_set_out_vol(s_out, percent);
        }
    }
    xSemaphoreGive(s_dev_lock);
    return r == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL;
}

int audio_volume(void) { return s_volume; }

esp_err_t audio_speaker(bool on)
{
    esp_err_t err = board_set_speaker_amp(on);
    if (err == ESP_OK) {
        s_speaker = on;
    }
    return err;
}

bool audio_speaker_on(void) { return s_speaker; }

int audio_hp_detect_raw(void) { return board_hp_detect_raw(); }

bool audio_headphones(void) { return board_hp_detect_raw() == 1; }

size_t audio_read(int16_t *frames, size_t count, uint32_t timeout_ms)
{
    if (!frames || !count) {
        return 0;
    }
    if (!s_ready || !s_full) {
        return not_ready();
    }
    size_t done = 0;
    xSemaphoreTake(s_rx_lock, portMAX_DELAY);
    if (s_ready && s_full) {
        i2s_channel_read(s_rx, frames, count * AUDIO_IN_CHANNELS * sizeof(int16_t), &done, timeout_ms);
    }
    xSemaphoreGive(s_rx_lock);
    return done / (AUDIO_IN_CHANNELS * sizeof(int16_t));
}

esp_err_t audio_set_mic_gain(float db)
{
    db = db < 0 ? 0 : db > 37.5f ? 37.5f : db;
    s_gain = db;
    if (!s_ready || !s_full) {
        return ESP_OK;
    }
    int r = ESP_CODEC_DEV_OK;
    xSemaphoreTake(s_dev_lock, portMAX_DELAY);
    if (s_ready && s_full) {
        r = esp_codec_dev_set_in_gain(s_in, db);
    }
    xSemaphoreGive(s_dev_lock);
    return r == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL;
}

float audio_mic_gain(void) { return s_gain; }

/* How long audio_stop() waits in all for a read and a write under way. */
#define STOP_WAIT_MS 300

void audio_stop(void)
{
    if (!s_tx && !s_switching) {
        return;
    }
    /* First: from here on audio_read() and audio_write() leave the channels alone. i2s_channel_disable() makes a read
     * fail at once and then waits, without a limit, for the semaphore each read takes: a loop around audio_read() in a
     * task of a higher priority took it again every time, and the app never left (issue 185). */
    s_ready = false;
    board_set_speaker_amp(false);
    s_speaker = false;
    /* Then the calls under way: they end within their own timeouts. One that takes longer is not waited for. */
    TickType_t t0 = xTaskGetTickCount();
    bool tx = xSemaphoreTake(s_tx_lock, pdMS_TO_TICKS(STOP_WAIT_MS)) == pdTRUE;
    TickType_t gone = xTaskGetTickCount() - t0, all = pdMS_TO_TICKS(STOP_WAIT_MS);
    bool rx = xSemaphoreTake(s_rx_lock, gone < all ? all - gone : 0) == pdTRUE;
    if (!tx || !rx) {
        ESP_LOGW(TAG, "a %s is still under way; stopping anyway", tx ? "read" : "write");
    }
    s_ready = false;                /* once more: an audio_init() under way has ended meanwhile */
    /* A start that did not end in time may be replacing the channels: they are its to touch. It stops them itself
     * when the app is leaving. */
    if (!s_switching || (tx && rx)) {
        codecs_close();
        /* esp_codec_dev_close() leaves the channels enabled; stop their DMA. */
        if (s_tx) {
            i2s_channel_disable(s_tx);
        }
        if (s_rx) {
            i2s_channel_disable(s_rx);
        }
    }
    if (rx) {
        xSemaphoreGive(s_rx_lock);
    }
    if (tx) {
        xSemaphoreGive(s_tx_lock);
    }
}
