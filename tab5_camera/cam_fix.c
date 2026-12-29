/*
 * Repairs of ESP-IDF's CSI driver and of esp_video, put in with the linker's --wrap (CMakeLists.txt), so both stay
 * unmodified. See camera_fix.h.
 *
 * Late frames. When a frame is complete, the DW-GDMA interrupt calls the CSI driver's callback. It asks esp_video for
 * the next buffer, invalidates the cache for the buffers and starts the DMA again. esp_video 2.6.0 first reads its
 * table of functions, which is in flash, then its buffer list, which is in PSRAM. With CONFIG_LCD_DSI_ISR_CACHE_SAFE
 * (or _IRAM_SAFE) the interrupt also runs while a flash operation has the cache suspended. What is still in the L1
 * cache is read from there, so mostly it went well. Otherwise the load never ended, not even after the cache was back:
 * the core was gone, with the interrupt allocator's lock, and the watchdog's panic handler, in flash, could not run on
 * it. So during a flash operation the callback is put off: a task calls it, and tasks run again as soon as the
 * operation is over. Until then the DMA stands still, as it does with an interrupt that is not cache safe. When it
 * starts again after the next frame has begun, that frame arrives cut short: capture_task (tab5_camera.c) drops it.
 *
 * The test is whether the scheduler of this core is suspended, not whether the cache is on: a flash operation
 * suspends both schedulers before it touches the cache, so there is no moment in between.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_cam_ctlr_csi.h"
#include "esp_log.h"
#include "esp_private/dw_gdma.h"
#include "driver/isp_ccm.h"
#include "hal/isp_ll.h"
#include "cam_ccm.h"
#include "camera_fix.h"

#define LATE_PRIO       (configMAX_PRIORITIES - 2)
/* The largest matrix element this chip revision's ISP can hold. */
#define CCM_LIMIT       ((float)(1 << ISP_LL_CCM_MATRIX_INT_BITS) - 1.0f / (1 << ISP_LL_CCM_MATRIX_FRAC_BITS))

static const char *TAG = "cam_fix";

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_creating;                 /* the task inside esp_cam_new_csi_ctlr() */
static TaskHandle_t s_late_task;
static dw_gdma_channel_handle_t s_chan;         /* the camera's DMA channel, NULL without one */
static dw_gdma_trans_done_event_callback_t s_done;
static void *s_user;
static bool s_pending;
static volatile bool s_late_on = true, s_clamp_on = true;
static camera_fix_stats_t s_stats;

static bool IRAM_ATTR trans_done(dw_gdma_channel_handle_t chan, const dw_gdma_trans_done_event_data_t *ev, void *user)
{
    if (!s_late_on || xTaskGetSchedulerState() != taskSCHEDULER_SUSPENDED) {
        s_stats.direct++;
        return s_done(chan, ev, user);
    }
    BaseType_t woken = pdFALSE;
    portENTER_CRITICAL_ISR(&s_mux);
    s_pending = true;
    portEXIT_CRITICAL_ISR(&s_mux);
    vTaskNotifyGiveFromISR(s_late_task, &woken);
    return woken == pdTRUE;
}

static void late_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        /* With this core's interrupts off no flash operation can start: it waits for this core first. */
        portENTER_CRITICAL(&s_mux);
        if (s_pending && s_chan) {
            dw_gdma_trans_done_event_data_t ev = {};
            s_stats.late++;
            s_done(s_chan, &ev, s_user);
        }
        s_pending = false;
        portEXIT_CRITICAL(&s_mux);
    }
}

/* The name the linker is asked for (CMakeLists.txt). Not one of the wrappers: those must vanish from an app when nothing
 * calls them any more, which is what test_apps/build_all looks for. */
void cam_fix_linked(void)
{
}

esp_err_t __real_esp_cam_new_csi_ctlr(const esp_cam_ctlr_csi_config_t *config, esp_cam_ctlr_handle_t *ret_handle);
esp_err_t __wrap_esp_cam_new_csi_ctlr(const esp_cam_ctlr_csi_config_t *config, esp_cam_ctlr_handle_t *ret_handle)
{
    if (!s_late_task &&
        xTaskCreatePinnedToCore(late_task, "cam_late", 2560, NULL, LATE_PRIO, &s_late_task, xPortGetCoreID()) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_chan = NULL;
    s_creating = xTaskGetCurrentTaskHandle();
    esp_err_t err = __real_esp_cam_new_csi_ctlr(config, ret_handle);
    s_creating = NULL;
    if (err == ESP_OK && !s_chan) {
        ESP_LOGE(TAG, "the CSI driver's DMA callback was not found: a flash write may reset the chip while the camera streams");
    }
    return err;
}

esp_err_t __real_dw_gdma_channel_register_event_callbacks(dw_gdma_channel_handle_t chan, dw_gdma_event_callbacks_t *cbs,
                                                          void *user_data);
esp_err_t __wrap_dw_gdma_channel_register_event_callbacks(dw_gdma_channel_handle_t chan, dw_gdma_event_callbacks_t *cbs,
                                                          void *user_data)
{
    /* The display's channel comes through here too. Only the one the CSI driver makes is the camera's. */
    if (!cbs || !cbs->on_full_trans_done || !s_creating || s_creating != xTaskGetCurrentTaskHandle()) {
        return __real_dw_gdma_channel_register_event_callbacks(chan, cbs, user_data);
    }
    dw_gdma_event_callbacks_t mine = *cbs;
    mine.on_full_trans_done = trans_done;
    portENTER_CRITICAL(&s_mux);
    s_done = cbs->on_full_trans_done;
    s_user = user_data;
    s_chan = chan;
    s_pending = false;
    portEXIT_CRITICAL(&s_mux);
    return __real_dw_gdma_channel_register_event_callbacks(chan, &mine, user_data);
}

esp_err_t __real_dw_gdma_del_channel(dw_gdma_channel_handle_t chan);
esp_err_t __wrap_dw_gdma_del_channel(dw_gdma_channel_handle_t chan)
{
    /* The CSI driver frees its context after this: a frame still put off must not reach it. */
    portENTER_CRITICAL(&s_mux);
    if (chan == s_chan) {
        s_chan = NULL;
        s_pending = false;
    }
    portEXIT_CRITICAL(&s_mux);
    return __real_dw_gdma_del_channel(chan);
}

/*
 * esp_video 2.6.0 stores a color matrix and the white balance gains before the driver has accepted their product.
 * SC202CS's tuning table has 4.54 at 2292 K, and the blue gain comes on top: 5 to 9 in warm light. The driver takes up
 * to 4 (16 from chip revision 3) and refuses the matrix as a whole. The next STREAMON applies the stored values, fails,
 * and so does every one after it.
 *
 * So the matrix is scaled down as a whole: the colors and the white balance stay right and the picture gets darker, by
 * about half a stop at 5.8. Keeping the last matrix that fitted would keep the brightness, but with the white balance
 * of an earlier light, and there may be none yet.
 */
esp_err_t __real_esp_isp_ccm_configure(isp_proc_handle_t proc, const esp_isp_ccm_config_t *cfg);
esp_err_t __wrap_esp_isp_ccm_configure(isp_proc_handle_t proc, const esp_isp_ccm_config_t *cfg)
{
    if (!cfg || !s_clamp_on) {
        return __real_esp_isp_ccm_configure(proc, cfg);
    }
    esp_isp_ccm_config_t c = *cfg;
    s_stats.clamped += cam_ccm_fit(c.matrix, CCM_LIMIT) < 1;
    return __real_esp_isp_ccm_configure(proc, &c);
}

void camera_fix_stats(camera_fix_stats_t *st)
{
    *st = s_stats;
}

void camera_fix_set(bool late, bool clamp)
{
    s_late_on = late;
    s_clamp_on = clamp;
}
