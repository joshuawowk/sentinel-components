/* LVGL 9.4 for the host theme test (tests/host/test_theme.c): software rendering into a
 * memory buffer, the widgets the Sentinel theme styles, the fonts it names. Everything not
 * set here has LVGL's own default, as in an ESP-IDF build with the Kconfig defaults. */
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 32
#define LV_USE_STDLIB_MALLOC  LV_STDLIB_CLIB     /* so ASan and LeakSanitizer see LVGL's allocations */
#define LV_USE_STDLIB_STRING  LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB
#define LV_USE_OS LV_OS_NONE
#define LV_USE_LOG 0
#define LV_USE_PRIVATE_API 1                     /* theme.c and kbd.c include lvgl_private.h */

#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 0                  /* as an app that sets nothing: light, until gfx_theme_apply() */
#define LV_THEME_DEFAULT_GROW 1
#define LV_THEME_DEFAULT_TRANSITION_TIME 80

#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_MONTSERRAT_48 1     /* test_digits */
#define LV_FONT_DEFAULT &lv_font_montserrat_20

#define LV_USE_BUTTON 1
#define LV_USE_BUTTONMATRIX 1
#define LV_USE_LABEL 1
#define LV_USE_TEXTAREA 1
#define LV_USE_DROPDOWN 1
#define LV_USE_KEYBOARD 1
#define LV_USE_SWITCH 1
#define LV_USE_CHECKBOX 1
#define LV_USE_SLIDER 1
#define LV_USE_BAR 1
#define LV_USE_ARC 1
#define LV_USE_ROLLER 1
#define LV_USE_LIST 1
#define LV_USE_TABLE 1
#define LV_USE_MSGBOX 1
#define LV_USE_TABVIEW 1
#define LV_USE_SPINNER 1
#define LV_USE_CHART 1

#endif
