/* From joshuawowk/sentinel-bootloader sdk/sentinel_app (the radio field, CLKUP-3772; radio_min, launcher issue 182). Do not edit here; change it there. */
/*
 * Sentinel app information: where an app lives on GitHub, read by Sentinel Bootloader from
 * the image itself so that it can offer updates however the app was installed (SD card,
 * USB drive, the USB-C cable, the library, a download link).
 *
 * Put this in exactly one source file of your app:
 *
 *     #include "sentinel_app.h"
 *     SENTINEL_APP_INFO("https://github.com/<owner>/<repo>", "<release asset>.bin");
 *
 * and keep it in the image: add this directory as an ESP-IDF component (its CMakeLists.txt
 * passes "-u sentinel_app_info" to the linker), or link with -Wl,-u,sentinel_app_info yourself
 * (PlatformIO: build_flags = -Wl,-u,sentinel_app_info). Without that the linker drops it,
 * because nothing in the app refers to it.
 *
 *   repo   The repository's address, "https://github.com/<owner>/<repo>". Its releases are
 *          where updates come from: Sentinel asks for the newest release that is not a draft
 *          or a pre-release and has the asset below.
 *   asset  The release file to install, as named in a release, such as "my-app.bin". A
 *          version in the name is allowed ("my-app-1.2.0.bin" in release v1.2.0 is
 *          "my-app-1.3.0.bin" in v1.3.0). "" lets Sentinel pick: the release's only
 *          .bin file, or the only one that names the Tab5 or the ESP32-P4.
 *
 * Updates are offered when the release's tag is a newer version than the image's
 * esp_app_desc_t version (PROJECT_VER), so give your builds versions that compare: "1.2.3",
 * "v1.2.3", or what `git describe` makes of such a tag.
 *
 * An app that talks to the companion radio (the ESP32-C5) says which firmware it needs there
 * with the three-argument form, and the launcher puts that firmware on the C5 before it
 * starts the app (docs/app-authors.md, "Say which C5 image your app needs"):
 *
 *     SENTINEL_APP_INFO_RADIO("https://github.com/<owner>/<repo>", "<asset>.bin", "sentinel-radio");
 *
 *   radio  The C5 image: "sentinel-radio" (Sentinel's radio service, what sapp_radio talks
 *          to), "sentinel-radio-mesh", "janos", "thread-rcp", "sentinel-zigbee", or the id of
 *          another image the launcher knows: 1 to 31 of a-z, 0-9 and '-', not starting with '-'
 *          (anything else is ignored). "" (the two-argument form): the launcher leaves the C5
 *          as it is.
 *
 * An app that needs a certain release of that image names the oldest one that will do:
 *
 *     SENTINEL_APP_INFO_RADIO_MIN("https://github.com/<owner>/<repo>", "<asset>.bin", "sentinel-radio-mesh", "v0.31.0");
 *
 *   radio_min  A release tag of at most 15 characters. When the C5 runs an older one, launchers from v0.1.31 on
 *              look for a newer one before the app starts. Without Wi-Fi the app starts all the same, and
 *              the start says that the image is too old: check the image's capabilities in the app too.
 *
 * The format is fixed (docs/app-authors.md, "Say where your app lives"). It sits at
 * SENTINEL_APP_INFO_OFFSET from the start of the image, straight after esp_app_desc_t, in the
 * section ESP-IDF keeps for this (.rodata_custom_desc, see "App Image Format" in the ESP-IDF
 * documentation). An app that already puts something else there cannot have both.
 */
#pragma once
#include <stdint.h>

#define SENTINEL_APP_INFO_MAGIC     0x50414E53u     /* "SNAP" */
#define SENTINEL_APP_INFO_VERSION   3               /* 2 added `radio`, 3 `radio_min`; launchers read all */
/* esp_image_header_t (24) + esp_image_segment_header_t (8) + esp_app_desc_t (256) */
#define SENTINEL_APP_INFO_OFFSET    0x120

typedef struct {
    uint32_t magic;             /* SENTINEL_APP_INFO_MAGIC                                */
    uint16_t version;           /* SENTINEL_APP_INFO_VERSION                              */
    uint16_t size;              /* sizeof(sentinel_app_info_t)                            */
    char repo[120];             /* "https://github.com/<owner>/<repo>", NUL-terminated    */
    char asset[64];             /* release file to update from, or "", NUL-terminated     */
    char radio[32];             /* version 2: companion radio (ESP32-C5) image, or ""     */
    char radio_min[16];         /* version 3: the oldest release of it that will do, or "" */
    uint32_t reserved[4];       /* zero                                                   */
} sentinel_app_info_t;

#ifdef __cplusplus
static_assert(sizeof(sentinel_app_info_t) == 256, "sentinel_app_info_t is a fixed format");
#define SENTINEL_APP_INFO_LINKAGE extern "C"
#else
_Static_assert(sizeof(sentinel_app_info_t) == 256, "sentinel_app_info_t is a fixed format");
#define SENTINEL_APP_INFO_LINKAGE
#endif

/* A string too long for its field is a compile error in C++ and a warning in C. */
#define SENTINEL_APP_INFO_RADIO_MIN(repo_url, asset_name, radio_image, oldest_version)                   \
    SENTINEL_APP_INFO_LINKAGE const sentinel_app_info_t sentinel_app_info                                \
        __attribute__((section(".rodata_custom_desc"), used, aligned(4))) = {                            \
            SENTINEL_APP_INFO_MAGIC, SENTINEL_APP_INFO_VERSION, (uint16_t)sizeof(sentinel_app_info_t),   \
            repo_url, asset_name, radio_image, oldest_version, {0}}

#define SENTINEL_APP_INFO_RADIO(repo_url, asset_name, radio_image)                                       \
    SENTINEL_APP_INFO_RADIO_MIN(repo_url, asset_name, radio_image, "")

#define SENTINEL_APP_INFO(repo_url, asset_name) SENTINEL_APP_INFO_RADIO(repo_url, asset_name, "")
