/*
 * Thread host example: sapp_thread with sapp_usbserial on the Tab5. Starts OpenThread against the C5's
 * thread-rcp image on the USB-A port, runs an active and an energy scan, forms a network of its own and
 * prints its state and tables every 10 s. Built by CI for the size check; not run on a device yet.
 */
#include <stdio.h>
#include "board.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sapp_thread.h"
#include "sapp_usbserial.h"

static const char *TAG = "thread_host";

void app_main(void)
{
    char msg[160];
    if (nvs_flash_init() != ESP_OK) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    board_init();
    usbser_start();
    vTaskDelay(pdMS_TO_TICKS(2000));    /* let the C5 enumerate */
    esp_err_t e = sth_start(NULL, msg, sizeof(msg));
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "start: %s (%s)", esp_err_to_name(e), msg);
        return;
    }
    ESP_LOGI(TAG, "RCP %s", sth_rcp_version());

    static sth_scan_result_t nets[16];
    int n = sth_active_scan(0, 0, nets, 16, 10000);
    for (int i = 0; i < n; i++) {
        ESP_LOGI(TAG, "net \"%s\" ch %u pan 0x%04x rssi %d%s", nets[i].name, nets[i].channel, nets[i].pan_id,
                 nets[i].rssi, nets[i].joinable ? " joinable" : "");
    }
    static sth_energy_t en[16];
    n = sth_energy_scan(0, 0, en, 16, 10000);
    for (int i = 0; i < n; i++) {
        ESP_LOGI(TAG, "ch %u max %d dBm", en[i].channel, en[i].max_rssi);
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(sth_form("sentinel-bench", 25));
    static sth_neighbor_t nb[16];
    static sth_diag_t diag;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        sth_state_t st;
        if (sth_state(&st) == ESP_OK) {
            ESP_LOGI(TAG, "%s, partition %08lx, rloc 0x%04x, ch %u", sth_role_str(st.role),
                     (unsigned long)st.partition_id, st.rloc16, st.channel);
        }
        n = sth_neighbors(nb, 16);
        for (int i = 0; i < n; i++) {
            ESP_LOGI(TAG, "neighbour 0x%04x lq %u rssi %d", nb[i].rloc16, nb[i].lq_in, nb[i].avg_rssi);
            if (sth_diag_get(nb[i].rloc16, &diag, 5000) == ESP_OK) {
                ESP_LOGI(TAG, "  diag: %d routes, %d children", diag.route_n, diag.child_n);
            }
        }
    }
}
