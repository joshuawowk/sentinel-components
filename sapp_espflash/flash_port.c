/* The loader port over the USB serial adapter, see flash_port.h. */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "flash_port.h"
#include "resetseq.h"
#include "sapp_usbserial.h"

static const char *TAG = "esf";

static esp_loader_error_t port_init(esp_loader_port_t *port)
{
    (void)port;
    if (usbser_state() != USBSER_OPEN) {
        return ESP_LOADER_ERROR_FAIL;
    }
    usbser_flush();
    return ESP_LOADER_SUCCESS;
}

static void delay_ms(esp_loader_port_t *port, uint32_t ms)
{
    (void)port;
    vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1);
}

static void play(fl_port_t *p, rs_purpose_t purpose)
{
    int n;
    rs_kind_t kind = rs_pick(p->vid, p->pid, p->reset_mode);
    const rs_step_t *t = rs_table(kind, purpose, &n);
    usbser_flush();
    for (int i = 0; i < n; i++) {
        usbser_set_ctrl(t[i].dtr, t[i].rts);
        if (t[i].wait_ms) {
            vTaskDelay(pdMS_TO_TICKS(t[i].wait_ms));
        }
    }
    if (n == 0) {
        ESP_LOGI(TAG, "no reset lines (%s): the target is expected to be in its bootloader / is restarted by hand",
                 rs_kind_name(kind));
    }
}

static void enter_bootloader(esp_loader_port_t *port)
{
    play(container_of(port, fl_port_t, base), RS_ENTER_BOOTLOADER);
}

static void reset_target(esp_loader_port_t *port)
{
    play(container_of(port, fl_port_t, base), RS_HARD_RESET);
}

static void start_timer(esp_loader_port_t *port, uint32_t ms)
{
    fl_port_t *p = container_of(port, fl_port_t, base);
    if (ms < p->min_timeout_ms) {
        ms = p->min_timeout_ms;
    }
    p->t_end_us = esp_timer_get_time() + (int64_t)ms * 1000;
}

static uint32_t remaining_time(esp_loader_port_t *port)
{
    int64_t left = (container_of(port, fl_port_t, base)->t_end_us - esp_timer_get_time()) / 1000;
    return left > 0 ? (uint32_t)left : 0;
}

static void log_cb(esp_loader_port_t *port, esp_loader_log_level_t level, const char *fmt, va_list args)
{
    (void)port;
    char line[160];
    vsnprintf(line, sizeof(line), fmt, args);
    if (level <= ESP_LOADER_LOG_ERROR) {
        ESP_LOGE(TAG, "%s", line);
    } else if (level == ESP_LOADER_LOG_WARN) {
        ESP_LOGW(TAG, "%s", line);
    } else {
        ESP_LOGI(TAG, "%s", line);
    }
}

static esp_loader_error_t change_rate(esp_loader_port_t *port, uint32_t rate)
{
    (void)port;
    if (usbser_set_baud(rate) != ESP_OK) {
        return ESP_LOADER_ERROR_FAIL;
    }
    usbser_flush();
    return ESP_LOADER_SUCCESS;
}

static esp_loader_error_t port_write(esp_loader_port_t *port, const uint8_t *data, uint16_t size, uint32_t timeout)
{
    (void)port;
    esp_err_t e = usbser_send(data, size, timeout ? timeout : 1);
    if (e == ESP_OK) {
        return ESP_LOADER_SUCCESS;
    }
    return e == ESP_ERR_TIMEOUT ? ESP_LOADER_ERROR_TIMEOUT : ESP_LOADER_ERROR_FAIL;
}

static esp_loader_error_t port_read(esp_loader_port_t *port, uint8_t *data, uint16_t size, uint32_t timeout)
{
    (void)port;
    esp_err_t e = usbser_read(data, size, timeout);
    if (e == ESP_OK) {
        return ESP_LOADER_SUCCESS;
    }
    return e == ESP_ERR_TIMEOUT ? ESP_LOADER_ERROR_TIMEOUT : ESP_LOADER_ERROR_FAIL;
}

const esp_loader_port_ops_t fl_port_ops = {
    .init = port_init,
    .deinit = NULL,
    .enter_bootloader = enter_bootloader,
    .reset_target = reset_target,
    .start_timer = start_timer,
    .remaining_time = remaining_time,
    .delay_ms = delay_ms,
    .log = log_cb,
    .log_hex = NULL,
    .change_transmission_rate = change_rate,
    .write = port_write,
    .read = port_read,
};
