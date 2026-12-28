#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_idf_version.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lcd_touch_st7123.h"
#include "driver/ppa.h"
#include "esp_ldo_regulator.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "board.h"
#include "board_priv.h"
#include "touch_io.h"

static const char *TAG = "display";

#define PIN_BACKLIGHT   22
#define PIN_TOUCH_INT   23
#define ADDR_GT911      0x14
#define ADDR_ST712X     0x55

static board_panel_t s_kind;
static esp_lcd_panel_handle_t s_panel;
static int s_dma_core = -1;          /* board_display_dma_core() */
static esp_lcd_panel_io_handle_t s_dbi;
static uint16_t *s_fbs[BOARD_FB_COUNT];
static int s_front;                     /* last buffer handed to the panel */
static int s_back;                      /* buffer being drawn */
static SemaphoreHandle_t s_frame_done;
static volatile uint32_t s_frames;      /* frame boundaries so far */
static uint32_t s_free_after[BOARD_FB_COUNT];   /* buffer i is off screen once s_frames > this */
static ppa_client_handle_t s_ppa;       /* rotates rendered areas into the frame buffer */
static bool on_put_done(ppa_client_handle_t client, ppa_event_data_t *event, void *user);
static esp_lcd_touch_handle_t s_touch;
static bool s_backlight_ready;

board_panel_t board_panel(void) { return s_kind; }
uint16_t *board_framebuffer(void) { return s_fbs[s_front]; }
uint16_t *board_framebuffer_back(void) { return s_fbs[s_back]; }
int board_framebuffer_back_index(void) { return s_back; }
int board_display_dma_core(void) { return s_dma_core; }
bool board_display_ready(void) { return s_panel && s_frame_done; }

const char *board_panel_name(void)
{
    switch (s_kind) {
    case BOARD_PANEL_ILI9881C: return "ILI9881C + GT911";
    case BOARD_PANEL_ST7123: return "ST7123";
    case BOARD_PANEL_ST7121: return "ST7121";
    default: return "none";
    }
}

/* ------------------------------------------------------------ backlight */

esp_err_t board_backlight(int percent)
{
    if (!s_backlight_ready) {
        /* Timer 1: timer 0 is what the camera clock uses in other Tab5 apps. */
        ledc_timer_config_t t = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .duty_resolution = LEDC_TIMER_12_BIT,
            .timer_num = LEDC_TIMER_1,
            .freq_hz = 5000,
            .clk_cfg = LEDC_AUTO_CLK,
        };
        ESP_RETURN_ON_ERROR(ledc_timer_config(&t), TAG, "ledc timer");
        ledc_channel_config_t c = {
            .gpio_num = PIN_BACKLIGHT,
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = LEDC_CHANNEL_1,
            .timer_sel = LEDC_TIMER_1,
            .duty = 0,
        };
        ESP_RETURN_ON_ERROR(ledc_channel_config(&c), TAG, "ledc channel");
        s_backlight_ready = true;
    }
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 4095 * percent / 100), TAG, "duty");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

/* ------------------------------------------------------------ detection */

/*
 * The fitted panel is identified through its touch controller: GT911 answers
 * at 0x14 on the first hardware revision; the ST712x panels answer at 0x55 and
 * report 1 (ST7121) or 3 (ST7123) in touch register 0. A controller that is
 * still busy after a crash may not answer at once, so retry and re-reset
 * before giving up - guessing wrong here means driving the wrong DSI timing.
 */
static bool s_st712x_seen;      /* 0x55 answered at least once: an ST712x panel is fitted */

static board_panel_t detect_once(void)
{
    if (i2c_master_probe(board_i2c(), ADDR_GT911, 50) == ESP_OK) {
        return BOARD_PANEL_ILI9881C;
    }
    if (i2c_master_probe(board_i2c(), ADDR_ST712X, 50) == ESP_OK) {
        /* It is one of the two ST712x panels. Which one is only known from the version
         * register: a read that fails (a controller still busy after a crash) is "ask
         * again", not "ST7123" - the two panels need different timing and init tables. */
        s_st712x_seen = true;
        i2c_master_dev_handle_t dev;
        uint8_t reg[2] = {0, 0}, ver = 0;
        board_panel_t kind = BOARD_PANEL_NONE;
        if (board_i2c_add(ADDR_ST712X, 100000, &dev) == ESP_OK) {
            if (i2c_master_transmit_receive(dev, reg, 2, &ver, 1, 100) == ESP_OK) {
                kind = ver == 1 ? BOARD_PANEL_ST7121 : ver == 3 ? BOARD_PANEL_ST7123 : BOARD_PANEL_NONE;
                ESP_LOGI(TAG, "ST712x touch firmware %u", ver);
            }
            i2c_master_bus_rm_device(dev);
        }
        return kind;
    }
    return BOARD_PANEL_NONE;
}

static board_panel_t detect(void)
{
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 8; i++) {
            board_panel_t k = detect_once();
            if (k != BOARD_PANEL_NONE) {
                return k;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        ESP_LOGW(TAG, "%s, resetting panel", s_st712x_seen ? "the ST712x version did not read" : "no touch controller answered");
        board_reset_panel();
    }
    if (s_st712x_seen) {
        /* It answered at its address every time but never gave a version: the ST7123 is the
         * panel current units ship with. */
        ESP_LOGW(TAG, "ST712x version unknown after every retry; assuming ST7123");
        return BOARD_PANEL_ST7123;
    }
    return BOARD_PANEL_NONE;
}

/* ---------------------------------------------------------------- panel */

static esp_err_t send_table(const uint8_t *t, int gap_ms)
{
    while (!(t[0] == 0xFF && t[1] == 0xFF)) {
        uint8_t cmd = t[0], delay = t[1], len = t[2];
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_dbi, cmd, len ? t + 3 : NULL, len), TAG, "cmd %02x", cmd);
        int ms = delay * 10 > gap_ms ? delay * 10 : gap_ms;
        if (ms) {
            vTaskDelay(pdMS_TO_TICKS(ms));
        }
        t += 3 + len;
    }
    return ESP_OK;
}

static esp_err_t cmd0(uint8_t cmd, int delay_ms)
{
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_dbi, cmd, NULL, 0), TAG, "cmd %02x", cmd);
    if (delay_ms) {
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
    return ESP_OK;
}

static bool IRAM_ATTR on_refresh_done(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata, void *ctx)
{
    (void)panel;
    (void)edata;
    (void)ctx;
    /* The driver has just pointed the DMA at the buffer of the next frame. */
    s_frames++;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_frame_done, &woken);
    return woken == pdTRUE;
}

esp_err_t board_display_init(void)
{
    if (s_panel) {
        return ESP_OK;
    }
    gpio_reset_pin(PIN_TOUCH_INT);
    board_backlight(0);
    board_reset_panel();
    s_kind = detect();
    if (s_kind == BOARD_PANEL_NONE) {
        ESP_LOGE(TAG, "panel not identified");
        return ESP_ERR_NOT_FOUND;
    }
    bool ili = s_kind == BOARD_PANEL_ILI9881C;
    ESP_LOGI(TAG, "panel: %s", board_panel_name());

    /* The DSI PHY is powered from the P4's internal LDO channel 3. */
    esp_ldo_channel_handle_t ldo;
    esp_ldo_channel_config_t ldo_cfg = {.chan_id = 3, .voltage_mv = 2500};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &ldo), TAG, "dsi phy ldo");

    esp_lcd_dsi_bus_handle_t bus;
    esp_lcd_dsi_bus_config_t bus_cfg = {
        .bus_id = 0,
        .num_data_lanes = 2,
        .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
        .lane_bit_rate_mbps = ili ? 730 : 965,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &bus), TAG, "dsi bus");

    esp_lcd_dbi_io_config_t dbi_cfg = {.virtual_channel = 0, .lcd_cmd_bits = 8, .lcd_param_bits = 8};
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(bus, &dbi_cfg, &s_dbi), TAG, "dbi io");

    esp_lcd_dpi_panel_config_t dpi = {
        .virtual_channel = 0,
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = ili ? 60 : 70,
#if ESP_IDF_VERSION_MAJOR >= 6
        .in_color_format = LCD_COLOR_FMT_RGB565,
#else
        .pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565,
#endif
        .num_fbs = BOARD_FB_COUNT,
        .video_timing = {
            .h_size = BOARD_LCD_W,
            .v_size = BOARD_LCD_H,
            .hsync_pulse_width = ili ? 40 : 2,
            .hsync_back_porch = ili ? 140 : 40,
            .hsync_front_porch = 40,
            .vsync_pulse_width = ili ? 4 : (s_kind == BOARD_PANEL_ST7121 ? 20 : 2),
            .vsync_back_porch = ili ? 20 : (s_kind == BOARD_PANEL_ST7121 ? 24 : 8),
            .vsync_front_porch = ili ? 20 : (s_kind == BOARD_PANEL_ST7121 ? 200 : 220),
        },
#if ESP_IDF_VERSION_MAJOR < 6
        .flags.use_dma2d = true,
#endif
    };
    if (s_kind == BOARD_PANEL_ST7121) {
        /* ESP-IDF 5.4.x runs the DPI from the real divider clock - the 240 MHz F240M source
         * over floor(240/70) = 3 is 80 MHz, not the requested 70 - and, unlike 6.1, does not
         * widen the DSI bridge's horizontal total to make up for the rounding. A line was then
         * 802 px / 80 MHz = 10.0 us, so the panel ran ~14% fast (~65 Hz) instead of the ~57 Hz
         * the M5GFX PR #202 porches intend. The ST7123 tolerates that; the first ST7121 unit did
         * not and the whole screen flickered to black irregularly (issue #78). Hold the intended
         * line period at the real clock by widening the bridge HFP, the compensation 6.1 applies
         * internally: want_htotal = round(htotal * real / want). Then request that real clock
         * (80 MHz) outright, so expected == real on every IDF: 5.4.x already used the real 80 for
         * the host ratio, so its registers are unchanged, and 5.5+/6.1 - which DO compensate the
         * bridge from expected vs real - then see no gap and add nothing (left at 70 they would
         * widen the already-widened 917 px line again, to ~50 Hz). Verified on the ST7121 unit:
         * steady with this, flicker without. ST7123 and ILI9881C are unchanged. */
        const int src_mhz = 240;   /* MIPI_DSI_DPI_CLK_SRC_DEFAULT = PLL_F240M on the ESP32-P4 */
        int want_mhz = dpi.dpi_clock_freq_mhz;                      /* 70, the panel's intended rate */
        int real_mhz = src_mhz / (src_mhz / want_mhz);              /* 240 / 3 = 80 */
        int htotal = dpi.video_timing.hsync_pulse_width + dpi.video_timing.hsync_back_porch +
                     dpi.video_timing.h_size + dpi.video_timing.hsync_front_porch;  /* 802 */
        int want_htotal = (htotal * real_mhz + want_mhz / 2) / want_mhz;            /* round(802*80/70) = 917 */
        dpi.video_timing.hsync_front_porch += want_htotal - htotal;                /* 40 + 115 = 155 */
        dpi.dpi_clock_freq_mhz = real_mhz;                         /* request the exact 80 MHz divider */
    }
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_dpi(bus, &dpi, &s_panel), TAG, "dpi panel");
    /* The panel's DW-GDMA channel has just allocated the DW-GDMA interrupt, on this core. */
    s_dma_core = xPortGetCoreID();
#if ESP_IDF_VERSION_MAJOR >= 6
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_enable_dma2d(s_panel), TAG, "dpi dma2d");
#endif

    uint8_t id[3] = {0};
    if (esp_lcd_panel_io_rx_param(s_dbi, 0x04, id, 3) == ESP_OK) {
        ESP_LOGI(TAG, "LCD ID %02X %02X %02X", id[0], id[1], id[2]);
    }

    switch (s_kind) {
    case BOARD_PANEL_ST7123:
        ESP_RETURN_ON_ERROR(send_table(panel_init_st7123, 0), TAG, "init");
        break;
    case BOARD_PANEL_ST7121:
        vTaskDelay(pdMS_TO_TICKS(120));
        ESP_RETURN_ON_ERROR(send_table(panel_init_st7121, 5), TAG, "init");
        break;
    default: {
        /* What esp_lcd_ili9881c does around the vendor table: page 0, sleep out,
         * MADCTL, 16-bit pixels, the table, display on. */
        const uint8_t page0[] = {0x98, 0x81, 0x00};
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_dbi, 0xFF, page0, 3), TAG, "page0");
        ESP_RETURN_ON_ERROR(cmd0(0x11, 120), TAG, "slpout");
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_dbi, 0x36, (uint8_t[]){0x00}, 1), TAG, "madctl");
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_dbi, 0x3A, (uint8_t[]){0x55}, 1), TAG, "colmod");
        ESP_RETURN_ON_ERROR(send_table(panel_init_ili9881c, 0), TAG, "init");
        ESP_RETURN_ON_ERROR(cmd0(0x29, 0), TAG, "dispon");
        break;
    }
    }

    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "dpi start");
    /* Three buffers: one on screen, one handed over for the next frame, one to draw
     * into. With two, drawing had to wait for the frame boundary after every swap. */
    void *fb[3] = {NULL, NULL, NULL};
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(s_panel, BOARD_FB_COUNT, &fb[0], &fb[1], &fb[2]), TAG,
                        "frame buffers");
    for (int i = 0; i < BOARD_FB_COUNT; i++) {
        s_fbs[i] = fb[i];
        memset(fb[i], 0, BOARD_LCD_W * BOARD_LCD_H * 2);
        esp_cache_msync(fb[i], BOARD_LCD_W * BOARD_LCD_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
        s_free_after[i] = (uint32_t)-1;     /* never shown: free now */
    }
    s_front = 0;                            /* the driver starts on the first */
    s_back = 1;
    /* The pixel-processing accelerator rotates by DMA, far faster than the CPU can
     * through the cache; without it board_framebuffer_put() declines and the caller
     * rotates in software. */
    ppa_client_config_t ppa_cfg = {.oper_type = PPA_OPERATION_SRM};
    ppa_event_callbacks_t ppa_cbs = {.on_trans_done = on_put_done};
    if (ppa_register_client(&ppa_cfg, &s_ppa) != ESP_OK || ppa_client_register_event_callbacks(s_ppa, &ppa_cbs) != ESP_OK) {
        ESP_LOGW(TAG, "PPA unavailable, rotating in software");
        s_ppa = NULL;
    }
    s_frame_done = xSemaphoreCreateBinary();
    esp_lcd_dpi_panel_event_callbacks_t cbs = {.on_refresh_done = on_refresh_done};
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_register_event_callbacks(s_panel, &cbs, NULL), TAG, "callbacks");
    return ESP_OK;
}

void board_framebuffer_commit(int y0, int y1)
{
    if (!s_fbs[0]) {
        return;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (y1 > BOARD_LCD_H) {
        y1 = BOARD_LCD_H;
    }
    if (y1 <= y0) {
        return;
    }
    esp_cache_msync(board_framebuffer_back() + (size_t)y0 * BOARD_LCD_W, (size_t)(y1 - y0) * BOARD_LCD_W * 2,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

static void (*s_put_done)(void *arg);
static void *s_put_arg;

static bool on_put_done(ppa_client_handle_t client, ppa_event_data_t *event, void *user)
{
    (void)client;
    (void)event;
    if (user && s_put_done) {
        s_put_done(s_put_arg);
    }
    return false;
}

/*
 * Hardware bug DIG-734 (esp-idf#19023): the accelerator cuts a block into units of
 * 64 output columns by one macro block (16 rows before chip revision 3, 32 after) of
 * input, counted on the block as the engine reads it (width and height swapped for
 * 90/270 degrees). When there is more than one unit and the leftover unit is about
 * the size of the 2D-DMA FIFO (1536 bits) or smaller, the DMA never sees the end of
 * the transfer: no completion interrupt, ever. ESP-IDF 5.4 has no workaround (later
 * versions set a bypass bit for leftovers strictly below the FIFO), and a 1184x6
 * strip with exactly 1536 bits left over stalled on this unit at 270 degrees. Blocks
 * within twice the FIFO are therefore left to the CPU. For a scrolling list that
 * is the thin last strip of the scrolled area.
 */
static bool ppa_geometry_safe(int w, int h, int quarter_turns)
{
    int bw = (quarter_turns & 1) ? h : w;           /* the block as the engine reads it */
    int bh = (quarter_turns & 1) ? w : h;
    int w_left = bw % 64 ? bw % 64 : 64;
    for (int mb = 16; mb <= 32; mb *= 2) {
        int h_left = bh % mb ? bh % mb : mb;
        if ((bw > 64 || bh > mb) && w_left * h_left * 16 <= 2 * 1536) {
            return false;
        }
    }
    return true;
}

bool board_framebuffer_put(const uint16_t *src, int w, int h, int quarter_turns, int x, int y,
                           void (*done)(void *arg), void *arg)
{
    return board_framebuffer_put_part(src, w, 0, 0, w, h, quarter_turns, x, y, done, arg);
}

bool board_framebuffer_put_part(const uint16_t *src, int src_w, int sx, int sy, int w, int h, int quarter_turns,
                                int x, int y, void (*done)(void *arg), void *arg)
{
    /* Small blocks (labels, icons) gain nothing from the accelerator, and keeping
     * them away means it only ever sees the band shapes a scrolling list produces. */
    if (!s_ppa || !s_fbs[0] || w * h < 4096 || !ppa_geometry_safe(w, h, quarter_turns)) {
        return false;
    }
    /* The driver writes the source out of the cache and invalidates the target
     * rows before the transfer, so the back buffer must hold no unwritten CPU
     * data there: every CPU write to it is followed by board_framebuffer_commit(). */
    s_put_done = done;
    s_put_arg = arg;
    ppa_srm_oper_config_t op = {
        .in = {.buffer = src, .pic_w = (uint32_t)src_w, .pic_h = (uint32_t)(sy + h), .block_w = (uint32_t)w,
               .block_h = (uint32_t)h, .block_offset_x = (uint32_t)sx, .block_offset_y = (uint32_t)sy,
               .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .out = {.buffer = board_framebuffer_back(), .buffer_size = BOARD_LCD_W * BOARD_LCD_H * 2,
                .pic_w = BOARD_LCD_W, .pic_h = BOARD_LCD_H, .block_offset_x = (uint32_t)x,
                .block_offset_y = (uint32_t)y, .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .rotation_angle = (ppa_srm_rotation_angle_t)(quarter_turns & 3),     /* both count counter-clockwise */
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .mode = done ? PPA_TRANS_MODE_NON_BLOCKING : PPA_TRANS_MODE_BLOCKING,
        .user_data = done ? (void *)1 : NULL,
    };
    return ppa_do_scale_rotate_mirror(s_ppa, &op) == ESP_OK;
}

void board_framebuffer_invalidate_front(void)
{
    /* The front buffer holds no unwritten CPU data (every CPU write to a buffer is
     * committed while it is the back one), so dropping its cache lines loses nothing. */
    if (s_fbs[0]) {
        esp_cache_msync(s_fbs[s_front], BOARD_LCD_W * BOARD_LCD_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    }
}

void board_framebuffer_swap(void)
{
    if (!s_fbs[0]) {
        return;
    }
    /* Handing the driver a pointer inside a frame buffer makes that buffer the one
     * the next frame is scanned from. The old front stays on the wire until the
     * frame in progress ends, so it is free once the boundary count passes the
     * value read after the switch. A boundary that raced the switch only makes
     * that one frame later, never earlier. */
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, BOARD_LCD_W, 1, s_fbs[s_back]);
    s_free_after[s_front] = s_frames;
    s_front = s_back;
    s_back = (s_back + 1) % BOARD_FB_COUNT;
}

void board_framebuffer_wait(void)
{
    while ((int32_t)(s_frames - s_free_after[s_back]) <= 0) {
        if (xSemaphoreTake(s_frame_done, pdMS_TO_TICKS(100)) != pdTRUE) {
            ESP_LOGW(TAG, "no frame boundary for 100 ms");
            break;
        }
    }
}

/* Debug aid (console `dsipat`): drive the DSI host's built-in test pattern instead of the
 * frame buffer. The pattern is generated in the DSI host from the configured video timing, so
 * it bypasses the frame buffers, PPA and the whole draw path: if it is steady the fault is on
 * the frame-buffer side, if it flickers it is the DSI link, timing or panel. This is what
 * localised issue #78 below the frame buffer. type 0 restores normal output; 1 = vertical
 * bars, 2 = horizontal bars, 3 = BER. Harmless when unused. */
esp_err_t board_display_test_pattern(int type)
{
    if (!s_panel) {
        return ESP_ERR_INVALID_STATE;
    }
    if (type < 0 || type > 3) {     /* 0 none, 1 vbar, 2 hbar, 3 BER - cast to the enum otherwise */
        return ESP_ERR_INVALID_ARG;
    }
    return esp_lcd_dpi_panel_set_pattern(s_panel, (mipi_dsi_pattern_type_t)type);
}

/* ---------------------------------------------------------------- touch */

/*
 * How long a touch transfer may take. ESP-IDF 6.1 has a field for it, and 0 there means "wait forever": a bus that
 * hangs then stopped the UI task for good, with the screen lock held. ESP-IDF 5.4 has no such field and always waits.
 */
static void touch_io_timeout(esp_lcd_panel_io_i2c_config_t *cfg)
{
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
    cfg->transaction_timeout_ms = TOUCH_XFER_MS;
#else
    (void)cfg;
#endif
}

esp_err_t board_touch_init(void)
{
    if (s_touch) {
        return ESP_OK;
    }
    esp_lcd_panel_io_handle_t io;
    esp_lcd_touch_config_t cfg = {
        .x_max = BOARD_LCD_W,
        .y_max = BOARD_LCD_H,
        .rst_gpio_num = -1,
        .int_gpio_num = -1,     /* polled: an edge lost during a crash leaves INT stuck low */
    };
    if (s_kind == BOARD_PANEL_ILI9881C) {
        esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
        io_cfg.dev_addr = ADDR_GT911;
        io_cfg.scl_speed_hz = 400000;
        touch_io_timeout(&io_cfg);
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(board_i2c(), &io_cfg, &io), TAG, "touch io");
        static esp_lcd_touch_io_gt911_config_t gt = {.dev_addr = ADDR_GT911};
        cfg.driver_data = &gt;
        ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_gt911(io, &cfg, &s_touch), TAG, "gt911");
    } else {
        esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_ST7123_CONFIG();
        io_cfg.scl_speed_hz = 400000;
        touch_io_timeout(&io_cfg);
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(board_i2c(), &io_cfg, &io), TAG, "touch io");
        touch_io_guard_st712x(io);
        ESP_RETURN_ON_ERROR(esp_lcd_touch_new_i2c_st7123(io, &cfg, &s_touch), TAG, "st7123 touch");
    }
    return ESP_OK;
}

/*
 * One read of the controller; a failed one counts as "no contact". A controller that does not answer is then tried
 * once a second, so the UI task does not spend its time waiting. The drivers log three lines for each failed read:
 * from the third in a row they are quiet, until one works.
 */
static bool touch_read_data(void)
{
    static touch_health_t health;
    if (!touch_health_due(&health, pdTICKS_TO_MS(xTaskGetTickCount()))) {
        return false;
    }
    bool ok = esp_lcd_touch_read_data(s_touch) == ESP_OK;
    touch_change_t change = touch_health_result(&health, ok, pdTICKS_TO_MS(xTaskGetTickCount()));
    if (change != TOUCH_SAME) {
        static const char *const tags[] = {"GT911", "ST7123", "lcd_panel.io.i2c"};      /* only touch uses the last one */
        static esp_log_level_t was[3];
        for (int i = 0; i < 3; i++) {
            if (change == TOUCH_LOST) {
                was[i] = esp_log_level_get(tags[i]);
            }
            esp_log_level_set(tags[i], change == TOUCH_LOST ? ESP_LOG_NONE : was[i]);
        }
        if (change == TOUCH_LOST) {
            ESP_LOGE(TAG, "the touch controller does not answer; trying once a second");
        } else {
            ESP_LOGW(TAG, "the touch controller answers again");
        }
    }
    return ok;
}

int board_touch_points(board_touch_pt_t *pts, int max)
{
    if (!s_touch || max < 1 || !touch_read_data()) {
        return 0;
    }
    esp_lcd_touch_point_data_t pt[BOARD_TOUCH_MAX];
    uint8_t n = 0;
    if (esp_lcd_touch_get_data(s_touch, pt, &n, max < BOARD_TOUCH_MAX ? (uint8_t)max : BOARD_TOUCH_MAX) != ESP_OK) {
        return 0;
    }
    if (n > BOARD_TOUCH_MAX || n > max) {
        n = (uint8_t)(max < BOARD_TOUCH_MAX ? max : BOARD_TOUCH_MAX);
    }
    for (int i = 0; i < n; i++) {
        pts[i] = (board_touch_pt_t){.x = pt[i].x, .y = pt[i].y, .id = pt[i].track_id};
    }
    return n;
}

bool board_touch_read(uint16_t *x, uint16_t *y)
{
    board_touch_pt_t p;
    if (board_touch_points(&p, 1) < 1) {
        return false;
    }
    *x = p.x;
    *y = p.y;
    return true;
}
