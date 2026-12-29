/*
 * C5 radio service: the link to the Tab5 and the chip under the service core (svc.c).
 *
 * One task owns the link: it reads bytes into the service core, which answers each request.
 * The log stays off the link (sdkconfig.defaults puts it on the C5's USB port).
 */
#include <string.h>
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modes.h"
#include "nvs_flash.h"
#include "soc/uart_pins.h"
#include "svc.h"

static const char *TAG = "c5r";

static svc_t s_svc;
static SemaphoreHandle_t s_tx_lock;

#define READ_SLICE_MS 20

#if CONFIG_C5R_LINK_UART
#define PORT ((uart_port_t)CONFIG_C5R_UART_NUM)
#define RTSCTS_WIRED (CONFIG_C5R_UART_RTS_GPIO >= 0 && CONFIG_C5R_UART_CTS_GPIO >= 0)

/* A pin set to -1 is the UART's default pin. UART0's (TX GPIO11, RX GPIO12) are connected here,
 * not left as they are: with the console on USB-Serial-JTAG (sdkconfig.defaults) the bootloader
 * releases them (bootloader_console.c, release_default_console_io), so UART_PIN_NO_CHANGE would
 * leave the link cut off from its pins. UART1 has no default pin. */
static int pin(int gpio, int uart0_default)
{
    if (gpio >= 0) {
        return gpio;
    }
    return PORT == UART_NUM_0 && uart0_default >= 0 ? uart0_default : UART_PIN_NO_CHANGE;
}

static void link_init(void)
{
    const uart_config_t cfg = {
        .baud_rate = SRP_BOOT_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(PORT, 8192, 8192, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(PORT, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(PORT, pin(CONFIG_C5R_UART_TX_GPIO, U0TXD_GPIO_NUM),
                                 pin(CONFIG_C5R_UART_RX_GPIO, U0RXD_GPIO_NUM), pin(CONFIG_C5R_UART_RTS_GPIO, -1),
                                 pin(CONFIG_C5R_UART_CTS_GPIO, -1)));
    ESP_LOGI(TAG, "link: UART%d at %u bit/s", CONFIG_C5R_UART_NUM, (unsigned)SRP_BOOT_BAUD);
}

static int link_write(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    return uart_write_bytes(PORT, data, len) == (int)len ? (int)len : -1;
}

static int link_read(uint8_t *buf, size_t cap)
{
    size_t avail = 0;
    uart_get_buffered_data_len(PORT, &avail);
    if (avail == 0) {
        /* wait for the first byte only, then take whatever else has arrived */
        int n = uart_read_bytes(PORT, buf, 1, pdMS_TO_TICKS(READ_SLICE_MS));
        if (n <= 0) {
            return n;
        }
        uart_get_buffered_data_len(PORT, &avail);
        size_t more = avail < cap - 1 ? avail : cap - 1;
        int m = more ? uart_read_bytes(PORT, buf + 1, more, 0) : 0;
        return 1 + (m > 0 ? m : 0);
    }
    return uart_read_bytes(PORT, buf, avail < cap ? avail : cap, 0);
}

static void link_set_baud(void *ctx, uint32_t baud, bool rtscts)
{
    (void)ctx;
    uart_wait_tx_done(PORT, pdMS_TO_TICKS(200));
    uart_set_baudrate(PORT, baud);
    uart_set_hw_flow_ctrl(PORT, (rtscts && RTSCTS_WIRED) ? UART_HW_FLOWCTRL_CTS_RTS : UART_HW_FLOWCTRL_DISABLE, 96);
    ESP_LOGI(TAG, "link: %u bit/s%s", (unsigned)baud, (rtscts && RTSCTS_WIRED) ? ", RTS/CTS" : "");
}

static void link_flush(void)
{
    uart_wait_tx_done(PORT, pdMS_TO_TICKS(200));
}

#define LINK_SET_BAUD link_set_baud
#define LINK_MAX_BAUD CONFIG_C5R_MAX_BAUD

#else /* CONFIG_C5R_LINK_USJ */

static void link_init(void)
{
    usb_serial_jtag_driver_config_t cfg = {.rx_buffer_size = 4096, .tx_buffer_size = 4096};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    ESP_LOGI(TAG, "link: USB-Serial-JTAG (bench)");
}

static int link_write(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    size_t done = 0;
    while (done < len) {
        int n = usb_serial_jtag_write_bytes(data + done, len - done, pdMS_TO_TICKS(100));
        if (n <= 0) {
            return -1;      /* nobody is reading on the PC */
        }
        done += (size_t)n;
    }
    return (int)len;
}

static int link_read(uint8_t *buf, size_t cap)
{
    return usb_serial_jtag_read_bytes(buf, cap, pdMS_TO_TICKS(READ_SLICE_MS));
}

static void link_flush(void)
{
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(200));
}

#define LINK_SET_BAUD NULL
#define LINK_MAX_BAUD SRP_BOOT_BAUD

#endif

static void pf_reboot(void *ctx)
{
    (void)ctx;
    link_flush();
    esp_restart();
}

static uint32_t pf_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)(esp_timer_get_time() / 1000);
}

#if CONFIG_C5R_MODE_FPV
extern uint16_t c5r_fpv_queue_kb(void);     /* mode_fpv.c: 0 unless the FPV mode is running */
#endif

static void pf_status(void *ctx, srp_status_t *st)
{
    (void)ctx;
    st->uptime_ms = pf_now(NULL);
    st->free_heap = (uint32_t)esp_get_free_heap_size();
    st->min_free_heap = (uint32_t)esp_get_minimum_free_heap_size();
    st->reset_reason = (uint8_t)esp_reset_reason();
#if CONFIG_C5R_MODE_FPV
    st->fpv_queue_kb = c5r_fpv_queue_kb();
#endif
}

static void pf_lock(void *ctx)
{
    (void)ctx;
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
}

static void pf_unlock(void *ctx)
{
    (void)ctx;
    xSemaphoreGive(s_tx_lock);
}

static int pf_set_mode(void *ctx, uint8_t mode)
{
    (void)ctx;
    return c5r_set_mode(&s_svc, mode);
}

static void link_task(void *arg)
{
    (void)arg;
    static uint8_t buf[1024];
    for (;;) {
        int n = link_read(buf, sizeof(buf));
        if (n > 0) {
            svc_input(&s_svc, buf, (size_t)n);
        }
        svc_tick(&s_svc);
    }
}

/* NVS keeps the PHY calibration and Wi-Fi's settings for the radio modes. Without it they still
 * run (the PHY calibrates fully each time), so a failure is logged, not fatal. */
static void nvs_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS: %s, erasing it", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS: %s", esp_err_to_name(err));
    }
}

void app_main(void)
{
    nvs_start();
    s_tx_lock = xSemaphoreCreateMutex();
    svc_platform_t pf = {
        .write = link_write,
        .set_baud = LINK_SET_BAUD,
        .reboot = pf_reboot,
        .now_ms = pf_now,
        .status = pf_status,
        .set_mode = pf_set_mode,
        .lock = pf_lock,
        .unlock = pf_unlock,
        .max_baud = LINK_MAX_BAUD,
    };
    /* Not esp_efuse_mac_get_default(): on the C5 (802.15.4) it writes an 8-byte EUI-64. */
    esp_read_mac(pf.mac, ESP_MAC_BASE);
    strncpy(pf.fw_version, esp_app_get_description()->version, sizeof(pf.fw_version) - 1);
    svc_init(&s_svc, &pf);
    s_svc.pf.caps = c5r_modes_init(&s_svc);     /* probes the SPI modules */
    link_init();
    ESP_LOGI(TAG, "Sentinel C5 radio service %s, protocol %u.%u, MAC " MACSTR ", caps 0x%08x", pf.fw_version,
             SRP_PROTO_MAJOR, SRP_PROTO_MINOR, MAC2STR(pf.mac), (unsigned)s_svc.pf.caps);
    svc_announce(&s_svc);
    xTaskCreate(link_task, "c5r_link", 6144, NULL, 10, NULL);
}
