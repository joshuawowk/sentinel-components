/* microSD on SDMMC slot 0. Mount point /sdcard. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"
#include "esp_rom_sys.h"
#include "freertos/task.h"
#include "board.h"
#include "sd_bus.h"
#include "sd_format.h"
#include "sd_wake.h"
#include "sd_wraps.h"

static const char *TAG = "sd";

#define PIN_CLK 43
#define PIN_CMD 44
#define PIN_D0  39
#define PIN_D1  40
#define PIN_D2  41
#define PIN_D3  42

static sdmmc_card_t *s_card;
static bool s_spi;
static int s_max_files = 6;
static sd_pwr_ctrl_handle_t s_pwr;
static bool s_lent;             /* handed over whole (board_sd_lend): no mounting until restart */

bool board_sd_mounted(void) { return s_card != NULL && !s_lent; }
bool board_sd_is_spi(void) { return board_sd_mounted() && s_spi; }

void board_sd_set_max_files(int n)
{
    s_max_files = n < 1 ? 1 : n;
}

static bool s_io_psram;     /* test hook: as if internal RAM had no block left */

void board_io_force_psram(bool on)
{
    s_io_psram = on;
}

void *board_io_buffer(size_t size)
{
    void *p = s_io_psram ? NULL : heap_caps_aligned_alloc(64, size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!p) {
        /* Internal RAM in pieces after a long run (TLS, Wi-Fi, the UI): PSRAM works too, a
         * sector at a time for the card. Slower, but an install must not fail for this. */
        p = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);
        if (p) {
            ESP_LOGW("board", "no %u-byte DMA block in internal RAM: I/O through PSRAM, more slowly", (unsigned)size);
        }
    }
    return p;
}

uint64_t board_sd_size_bytes(void)
{
    return s_card ? (uint64_t)s_card->csd.capacity * s_card->csd.sector_size : 0;
}

static esp_err_t mount_spi(const esp_vfs_fat_sdmmc_mount_config_t *mc)
{
    /* A failed SD-mode attempt leaves the pins on the SDMMC function. */
    const int pins[] = {PIN_CLK, PIN_CMD, PIN_D0, PIN_D1, PIN_D2, PIN_D3};
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        gpio_reset_pin(pins[i]);
    }
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    host.pwr_ctrl_handle = s_pwr;
    host.do_transaction = sd_card_do_spi;
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_CMD,
        .miso_io_num = PIN_D0,
        .sclk_io_num = PIN_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    esp_err_t err = spi_bus_initialize(SPI3_HOST, &bus, SDSPI_DEFAULT_DMA);
    if (err != ESP_OK) {
        return err;
    }
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.gpio_cs = PIN_D3;
    dev.host_id = SPI3_HOST;
    err = esp_vfs_fat_sdspi_mount(BOARD_SD_MOUNT, &host, &dev, mc, &s_card);
    if (err != ESP_OK) {
        s_card = NULL;
        spi_bus_free(SPI3_HOST);
        return err;
    }
    s_spi = true;
    return ESP_OK;
}

static void wake_clk(int v) { gpio_set_level(PIN_CLK, v); }
static void wake_mosi(int v) { gpio_set_level(PIN_CMD, v); }
static void wake_cs(int v) { gpio_set_level(PIN_D3, v); }
static int wake_miso(void) { return gpio_get_level(PIN_D0); }

static void wake_wait(int us)
{
    if (us >= 1000) {
        vTaskDelay(pdMS_TO_TICKS(us / 1000) + 1);
    } else {
        esp_rom_delay_us(us);
    }
}

/* The card does not answer over SPI either. An app may have left it in the middle of a write: see sd_wake.c. */
static bool wake_card(void)
{
    gpio_reset_pin(PIN_D0);                 /* input with a pull-up */
    gpio_input_enable(PIN_D0);
    const int out[] = {PIN_D3, PIN_CMD, PIN_CLK};       /* CS first and high */
    for (size_t i = 0; i < sizeof(out) / sizeof(out[0]); i++) {
        gpio_reset_pin(out[i]);
        gpio_set_level(out[i], out[i] != PIN_CLK);
        gpio_set_direction(out[i], GPIO_MODE_OUTPUT);
    }
    static const sd_wake_pins_t pins = {wake_clk, wake_mosi, wake_cs, wake_miso, wake_wait};
    sd_wake_t w = sd_wake(&pins);
    if (w == SD_WAKE_ENDED) {
        ESP_LOGW(TAG, "the card was left in the middle of a write: ended it");
    }
    return w != SD_WAKE_SILENT;
}

/* Mount and unmount come from the UI, the console and the start-up code. */
static SemaphoreHandle_t s_sd_lock;
static StaticSemaphore_t s_sd_lock_buf;

static void sd_lock(void)
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&mux);
    if (!s_sd_lock) {
        s_sd_lock = xSemaphoreCreateMutexStatic(&s_sd_lock_buf);
    }
    portEXIT_CRITICAL(&mux);
    xSemaphoreTake(s_sd_lock, portMAX_DELAY);
}

static esp_err_t mount_locked(void);

esp_err_t board_sd_mount(void)
{
    sd_lock();
    esp_err_t err = mount_locked();
    xSemaphoreGive(s_sd_lock);
    return err;
}

static esp_err_t power_pads(void)
{
    if (s_pwr) {
        return ESP_OK;
    }
    /* LDO channel 4 feeds the SD I/O pads (not the card itself). */
    sd_pwr_ctrl_ldo_config_t ldo = {.ldo_chan_id = 4};
    return sd_pwr_ctrl_new_on_chip_ldo(&ldo, &s_pwr);
}

/* The card in SD mode: host and pins. The caller sets the speed and the width. */
static void sd_mode(sdmmc_host_t *host, sdmmc_slot_config_t *slot)
{
    *host = (sdmmc_host_t)SDMMC_HOST_DEFAULT();
    host->slot = SDMMC_HOST_SLOT_0;
    host->pwr_ctrl_handle = s_pwr;
    /* The SDMMC host is shared with the ESP32-C6 link on slot 1: a failed mount
     * must release only this slot, not tear the whole host down. */
    host->flags |= SDMMC_HOST_FLAG_DEINIT_ARG;
    host->deinit_p = sdmmc_host_deinit_slot;
    host->do_transaction = sd_card_do_sd;
    sd_card_finish_on_restart();
    *slot = (sdmmc_slot_config_t)SDMMC_SLOT_CONFIG_DEFAULT();
    slot->clk = PIN_CLK;
    slot->cmd = PIN_CMD;
    slot->d0 = PIN_D0;
    slot->d1 = PIN_D1;
    slot->d2 = PIN_D2;
    slot->d3 = PIN_D3;
    slot->flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
}

static const struct {
    int khz, width;
} s_tries[] = {{SDMMC_FREQ_HIGHSPEED, 4}, {SDMMC_FREQ_DEFAULT, 4}, {SDMMC_FREQ_DEFAULT, 1}};
#define TRIES (sizeof(s_tries) / sizeof(s_tries[0]))

static esp_err_t mount_locked(void)
{
    if (s_lent) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_card) {
        return ESP_OK;
    }
    esp_err_t err = power_pads();
    if (err != ESP_OK) {
        return err;
    }
    /* Never reformat someone's card behind their back. */
    esp_vfs_fat_sdmmc_mount_config_t mc = {
        .format_if_mount_failed = false,
        .max_files = s_max_files,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_host_t host;
    sdmmc_slot_config_t slot;
    sd_mode(&host, &slot);

    err = ESP_FAIL;
    for (size_t i = 0; i < TRIES; i++) {
        host.max_freq_khz = s_tries[i].khz;
        slot.width = (uint8_t)s_tries[i].width;
        err = esp_vfs_fat_sdmmc_mount(BOARD_SD_MOUNT, &host, &slot, &mc, &s_card);
        if (err == ESP_OK) {
            s_spi = false;
            ESP_LOGI(TAG, "mounted, %d kHz %d-bit", s_tries[i].khz, s_tries[i].width);
            return ESP_OK;
        }
        s_card = NULL;
        if (err == ESP_FAIL || err == ESP_ERR_TIMEOUT) {
            break;      /* bad filesystem, or no answer at all: slower clocks will not help */
        }
    }
    if (err == ESP_ERR_TIMEOUT) {
        /* A card another app left in SPI mode ignores SD-mode init until it
         * is power cycled, and there is no switch on its supply. Talk SPI to it. */
        err = mount_spi(&mc);
        if (err != ESP_OK && err != ESP_FAIL && err != ESP_ERR_NO_MEM && wake_card()) {
            err = mount_spi(&mc);
        }
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "mounted in SPI mode");
        }
    }
    return err;
}

static void unmount_locked(void)
{
    if (s_card && !s_lent) {
        esp_vfs_fat_sdcard_unmount(BOARD_SD_MOUNT, s_card);
        s_card = NULL;
        if (s_spi) {
            spi_bus_free(SPI3_HOST);
            s_spi = false;
        }
    }
}

void board_sd_unmount(void)
{
    sd_lock();
    unmount_locked();
    xSemaphoreGive(s_sd_lock);
}

/*
 * What esp_vfs_fat_sdcard_unmount() does, less the end: FAT leaves /sdcard and its drive
 * number, but the card stays powered, initialised and in its bus mode (SD or SPI), for a
 * USB host to use whole. Nothing here mounts it again: a second writer on the same FAT
 * would corrupt it. The restart that ends the loan is the way back.
 */
void *board_sd_lend(void)
{
    sd_lock();
    sdmmc_card_t *card = NULL;
    if (s_card && !s_lent) {
        BYTE pdrv = ff_diskio_get_pdrv_card(s_card);
        if (pdrv != 0xFF) {
            char drv[3] = {(char)('0' + pdrv), ':', 0};
            f_mount(NULL, drv, 0);
            ff_diskio_unregister(pdrv);
            esp_vfs_fat_unregister_path(BOARD_SD_MOUNT);
            s_lent = true;
            card = s_card;
            ESP_LOGI(TAG, "lent whole (FAT unmounted)");
        }
    }
    xSemaphoreGive(s_sd_lock);
    return card;
}

/* ------------------------------------------------------- formatting (sd_format.c) */

typedef struct {
    sdmmc_card_t card;
    void (*progress)(void *user, uint32_t done, uint32_t total);
    void *user;
} raw_t;

static void describe(const sdmmc_card_t *card, board_sd_found_t *f)
{
    f->bytes = (uint64_t)(uint32_t)card->csd.capacity * (uint32_t)card->csd.sector_size;
    f->serial = (uint32_t)card->cid.serial;
    f->maker = (uint32_t)card->cid.mfg_id << 16 | (uint16_t)card->cid.oem_id;
    f->made = (uint32_t)card->cid.revision << 16 | (uint16_t)card->cid.date;
    memcpy(f->name, card->cid.name, sizeof(f->name));
    f->name[sizeof(f->name) - 1] = 0;
}

static int raw_open(void *ctx, int speed, board_sd_found_t *f, uint32_t *sectors)
{
    raw_t *r = ctx;
    sdmmc_host_t host;
    sdmmc_slot_config_t slot;
    esp_err_t err = power_pads();
    if (err != ESP_OK) {
        return err;
    }
    sd_mode(&host, &slot);
    host.max_freq_khz = speed < 0 ? SDMMC_FREQ_PROBING : s_tries[speed].khz;    /* 400 kHz: what every card starts with */
    slot.width = speed < 0 ? 1 : (uint8_t)s_tries[speed].width;
    err = sdmmc_host_init();
    if (err == ESP_OK) {
        err = sdmmc_host_init_slot(host.slot, &slot);
        if (err == ESP_OK) {
            memset(&r->card, 0, sizeof(r->card));
            err = sdmmc_card_init(&host, &r->card);
        }
        if (err != ESP_OK) {
            sdmmc_host_deinit_slot(host.slot);
        }
    }
    if (err != ESP_OK) {
        return err == ESP_ERR_TIMEOUT ? SD_OPEN_SILENT : err;
    }
    describe(&r->card, f);
    const sdmmc_card_t *c = &r->card;
    *sectors = c->is_mem && !c->is_mmc && c->csd.sector_size == 512 && c->csd.capacity > 0 ? (uint32_t)c->csd.capacity : 0;
    return 0;
}

static void raw_close(void *ctx)
{
    (void)ctx;
    sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0);
}

static int raw_read(void *ctx, uint32_t sector, void *buf, uint32_t n)
{
#ifdef BOARD_SD_FAULTS
    esp_err_t err;
    if (sd_fault_read && sd_fault_read(sector, &err)) {
        return err;
    }
#endif
    return sdmmc_read_sectors(&((raw_t *)ctx)->card, buf, sector, n);
}

static int raw_write(void *ctx, uint32_t sector, const void *buf, uint32_t n)
{
    return sdmmc_write_sectors(&((raw_t *)ctx)->card, buf, sector, n);
}

static void raw_progress(void *ctx, uint32_t done, uint32_t total)
{
    const raw_t *r = ctx;
    if (r->progress) {
        r->progress(r->user, done, total);
    }
}

static sd_card_t raw_card(raw_t *r)
{
    return (sd_card_t){raw_open, raw_close, {raw_read, raw_write, raw_progress, r}, TRIES};
}

/* A card put in since the mount has not got the address that this asks for, and one that was out has lost it: no answer. */
static bool still_there(void)
{
    return sdmmc_get_status(s_card) == ESP_OK;
}

static void look_locked(board_sd_found_t *out)
{
    memset(out, 0, sizeof(*out));       /* BOARD_SD_NONE */
    if (s_lent) {
        return;
    }
    if (s_card) {
        if (s_spi) {
            out->kind = BOARD_SD_SPI;
        } else if (still_there()) {
            describe(s_card, out);
            out->kind = BOARD_SD_FAT;
        }
        return;
    }
    raw_t r = {0};
    const sd_card_t c = raw_card(&r);
    uint8_t *buf = board_io_buffer(512);
    if (!buf) {
        out->kind = BOARD_SD_UNREADABLE;
    } else {
        sd_look(&c, buf, out);
    }
    free(buf);
    if (out->kind == BOARD_SD_FAT) {
        out->kind = BOARD_SD_OTHER;     /* and yet it is not mounted: a damaged one, its files may still be saved */
    }
    ESP_LOGI(TAG, "looked at the card: %d", out->kind);
}

void board_sd_look(board_sd_found_t *out)
{
    sd_lock();
    look_locked(out);
    xSemaphoreGive(s_sd_lock);
}

static esp_err_t format_locked(const board_sd_found_t *want, void (*progress)(void *user, uint32_t done, uint32_t total), void *user)
{
    sd_fat32_t plan;
    if (want->kind < BOARD_SD_FAT || s_lent || (s_card && s_spi)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (want->bytes / 512 > INT32_MAX || !sd_fat32_plan((uint32_t)(want->bytes / 512), &plan)) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_card && (want->kind != BOARD_SD_FAT || !still_there())) {
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t *buf = board_io_buffer(SD_FAT32_BUF * 512);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    unmount_locked();
    raw_t r = {.progress = progress, .user = user};
    const sd_card_t c = raw_card(&r);
    _Static_assert(SD_FORMATTED == ESP_OK && SD_FORMAT_CUT == ESP_FAIL && (int)SD_FORMAT_CHANGED == ESP_ERR_NOT_FOUND &&
                   (int)SD_FORMAT_UNREAD == ESP_ERR_INVALID_RESPONSE, "sd_format.h");
    const esp_err_t err = (esp_err_t)sd_format(&c, want, &plan, (uint32_t)time(NULL) ^ want->serial, buf);
    free(buf);
    return err;
}

esp_err_t board_sd_format(const board_sd_found_t *want, void (*progress)(void *user, uint32_t done, uint32_t total), void *user)
{
    sd_lock();
    const esp_err_t err = format_locked(want, progress, user);
    xSemaphoreGive(s_sd_lock);
    return err;
}
