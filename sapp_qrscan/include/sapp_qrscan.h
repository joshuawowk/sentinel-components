/*
 * Scan a QR code with the Tab5's camera: an LVGL object with the camera's picture (640 x 360), which hands each code's text
 * to the app. Put it into a dialog of the app's own. Made for codes that are secrets (Vault's accounts):
 *
 *  - The camera runs only while the object lives, and until the app has what it wants. When qrscan_create()'s object is
 *    deleted, when the callback returns true and after qrscan_stop(), the camera is off and the frames, the grey picture, the
 *    preview, the decoder's memory (with CONFIG_SAPP_SCAN_WIPE) and stack and the texts are overwritten by the time the call
 *    returns. It waits for a picture that is being read, on the UI task: 0.7 s as a rule, up to 3 s.
 *  - Screenshots (the console's `shot`, sapp_mirror's page) show a grey rectangle in place of the picture.
 *  - Nothing of a code goes into the log. What the app makes of the text is the app's.
 *  - Not covered: the panel's frame buffers and LVGL's draw buffers, which the next refreshes write over.
 *
 * An app with it sets, beside tab5_camera's and sapp_scan's options (CONFIG_COMPILER_CXX_EXCEPTIONS=y):
 *   CONFIG_SAPP_SCAN_QR_ONLY=y     about 200 KB less image, if it reads no other codes
 *   CONFIG_SAPP_SCAN_TEXT_MAX=2960 the fullest QR code whole
 *   CONFIG_SAPP_SCAN_WIPE=y        for secrets
 * One scan at a time. Every call on the UI task or with gfx_lock held, except qrscan_exit(). Since v0.43.0.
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
/* Camera off, everything overwritten; the object stays, black. Nothing to do when no scan runs. */
void qrscan_stop(void);
bool qrscan_running(void);
/*
 * In the app's exit function (sapp_on_exit()), from any task: overwrites what a running scan holds and leaves its memory and tasks
 * alone, as the restart comes next. sapp_core has stopped the camera before, which overwrote the frames.
 */
void qrscan_exit(void);

#if CONFIG_SAPP_QRSCAN_TEST
void qrscan_test_register(void);        /* the console command `qrscan` */
#endif

#ifdef __cplusplus
}
#endif
