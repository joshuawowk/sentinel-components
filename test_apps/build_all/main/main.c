/* Build check only (see ../CMakeLists.txt): one entry point from each component is referenced
 * so the linker keeps it and its dependencies. app_main prints the addresses and returns. */
#include <stdio.h>
#include "board.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "sapp.h"
#include "sapp_blehid.h"
#include "sapp_mirror.h"
#include "sapp_remote.h"
#include "sapp_tls.h"
#include "sapp_net.h"
#include "sapp_netui.h"
#include "sapp_radio.h"
#include "sapp_radio_wifi_netif.h"
#include "rfdec.h"
#include "bitdec.h"
#include "ethdec.h"
#include "sapp_usbhid.h"
#include "sapp_wg.h"
#include "sapp_usbserial.h"
#include "sapp_usbkbd.h"
#include "sapp_scan.h"
#include "gecko_job.h"
#include "tab5_audio.h"
#include "tab5_camera.h"
#include "tab5_imu.h"
#include "espflash/flasher.h"
#include "tc358743.h"
#include "usb/uvc_host.h"
#include "sdmmc_fix.h"

/* The C5 Wi-Fi radio as sapp_net's second Wi-Fi radio (sapp_radio_wifi_netif.h). */
static int c5_wifi_extra(void)
{
    return net_extra_add(&(net_extra_t){RADIO_WIFI_NETIF_EXTRA});
}

static const void *const used[] = {
    (const void *)sapp_init,        /* sapp_core */
    (const void *)gfx_init,         /* sapp_gfx */
    (const void *)gfx_kbd_set_raw,  /* sapp_gfx: raw keys */
    (const void *)net_start,        /* sapp_net */
    (const void *)netui_wifi_open,  /* sapp_netui: the shared Wi-Fi screen */
    (const void *)net_c5_state,     /* sapp_net: the C5's state for a Wi-Fi screen */
    (const void *)usbhid_init,      /* sapp_usbhid */
    (const void *)blehid_init,      /* sapp_blehid */
    (const void *)mirror_init,      /* sapp_mirror */
    (const void *)sapp_remote_start, /* sapp_remote */
    (const void *)sapp_remote_notify,
    (const void *)tls_cert_get,     /* sapp_tls */
    (const void *)gfx_kbd_remote_key, /* sapp_gfx: keys from elsewhere */
    (const void *)gfx_return_button, /* sapp_gfx: Return to Sentinel (return_btn.c) */
    (const void *)gfx_list_row,     /* sapp_gfx: the launcher's list rows (v0.30.0) */
    (const void *)wg_init,          /* sapp_wg */
    (const void *)wg_panel_create,  /* sapp_wg: settings panel */
    (const void *)usbser_start,     /* sapp_usbserial */
    (const void *)usbkbd_start,     /* sapp_usbkbd */
    (const void *)scan_grey,        /* sapp_scan */
    (const void *)gecko_job_run,    /* sapp_gecko */
    (const void *)audio_init,       /* tab5_audio */
    (const void *)camera_open,      /* tab5_camera */
    (const void *)imu_init,         /* tab5_imu */
    (const void *)fl_init,          /* sapp_espflash */
    (const void *)radio_init,       /* sapp_radio */
    (const void *)radio_init_route,
    (const void *)radio_route_set,
    (const void *)radio_absent_text,
    (const void *)c5_wifi_extra,    /* sapp_radio + sapp_net: two Wi-Fi radios */
    (const void *)rfdec_decode,     /* sapp_rfdec */
    (const void *)bitdec_pocsag,    /* sapp_bitdec */
    (const void *)ethd_parse_frame, /* sapp_ethdec */
    (const void *)board_init,       /* tab5_board */
    (const void *)tc358743_probe,   /* tc358743 */
    (const void *)uvc_host_install, /* usb_host_uvc */
    (const void *)sdmmc_fix_get_stats, /* idf_fixes/esp_driver_sdmmc */
};

void app_main(void)
{
    for (size_t i = 0; i < sizeof(used) / sizeof(used[0]); i++) {
        printf("%p\n", used[i]);
    }
}
