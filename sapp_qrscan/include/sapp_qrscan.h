/*
 * Scan a QR code with the Tab5's camera: an LVGL object with the camera's picture (640 x 360), which hands each code's text
 * to the app. Put it into a dialog of the app's own. Made for codes that are secrets (Vault's accounts):
 *
 *  - The camera runs only while the object lives, and until the app has what it wants. When qrscan_create()'s object is
 *    deleted, when the callback returns true and after qrscan_stop(), the picture is gone from LVGL at once, which takes no time. An
 *    app in a hurry (a lock screen) draws now: lv_refr_now(). The preview, the grey picture and the texts are overwritten in the
 *    next round of the UI task, and behind that the camera closes (its frames are overwritten) and the decoder ends, also in the
 *    middle of a picture. What it still finds is thrown away. Its memory (with
 *    CONFIG_SAPP_SCAN_WIPE) and stack are overwritten when it has ended.
 *  - Screenshots (the console's `shot`, sapp_mirror's page) show a grey rectangle in place of the picture.
 *  - A picture is read for 4 s at most, whatever somebody draws to keep the decoder busy.
 *  - Nothing of a code goes into the log. What the app makes of the text is the app's.
 *  - Not covered: the panel's frame buffers and LVGL's draw buffers, which the next refreshes write over.
 *
 * An app with it sets, beside tab5_camera's and sapp_scan's options (CONFIG_COMPILER_CXX_EXCEPTIONS=y):
 *   CONFIG_SAPP_SCAN_QR_ONLY=y     about 200 KB less image, if it reads no other codes
 *   CONFIG_SAPP_SCAN_TEXT_MAX=2960 the fullest QR code whole
 *   CONFIG_SAPP_SCAN_WIPE=y        for secrets
 * One scan at a time. Every call on the UI task or with gfx_lock held, except qrscan_exit(). Since v0.44.0.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
#include "sapp_scan.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QRSCAN_W 640            /* the object's size */
#define QRSCAN_H 360
#define QRSCAN_CODES 4          /* codes of one picture at most */

/*
 * On the UI task, for every picture with at least one code: the same code again and again while it is in front of the
 * camera. The texts are gone when this returns. True: that was it, the scan stops. The callback may also delete the object, for
 * instance by opening another dialog; the texts are gone then too, so copy what you need before.
 */
typedef bool (*qrscan_cb_t)(const scan_result_t *codes, int n, void *arg);

/* The object, with the camera starting. NULL: a scan runs already, or no memory. When the camera can't be started, the object
 * says so in place of the picture. */
lv_obj_t *qrscan_create(lv_obj_t *parent, qrscan_cb_t cb, void *arg);
/* The end as above; the object stays, black. Doesn't wait. Nothing to do when no scan runs. */
void qrscan_stop(void);
/* Before something is written to the flash: waits up to `ms` for the camera to be closed after the end of a scan (about 0.1 s). True
 * when it is, or was not on. False at once while a scan runs. */
bool qrscan_camera_off(uint32_t ms);
bool qrscan_running(void);
/*
 * In the app's exit function (sapp_on_exit()), from any task: overwrites what a running scan holds and leaves its memory and tasks
 * alone, as the restart comes next. Takes gfx_lock. No scan can be started afterwards. sapp_core has stopped the camera before, which overwrote the frames.
 */
void qrscan_exit(void);

#if CONFIG_SAPP_QRSCAN_TEST
void qrscan_test_register(void);        /* the console command `qrscan` */
#endif

#ifdef __cplusplus
}
#endif
