/* Where this firmware lives on GitHub, for Sentinel's update check, and the companion radio
 * (ESP32-C5) image it needs. One copy, for every app. SAPP_ASSET_NAME and SAPP_RADIO_IMAGE come
 * from CMakeLists.txt: CONFIG_SAPP_ASSET or "<project name>.bin", and CONFIG_SAPP_RADIO_IMAGE or,
 * when the app builds sapp_radio, "sentinel-radio". SAPP_RADIO_IMAGE_MIN is CONFIG_SAPP_RADIO_IMAGE_MIN. */
#include "sentinel_app.h"
#include "sdkconfig.h"

SENTINEL_APP_INFO_RADIO_MIN(CONFIG_SAPP_REPO_URL, SAPP_ASSET_NAME, SAPP_RADIO_IMAGE, SAPP_RADIO_IMAGE_MIN);
