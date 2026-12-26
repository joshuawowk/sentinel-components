/*
 * What a failed LVGL assertion does in an app on sapp_gfx: a panic, with file and line on the console, a
 * backtrace and a crash record. LVGL's own default is while(1); with its log off nothing is printed, and the task
 * that spins holds the screen lock, so the app freezes with no trace.
 *
 * LVGL includes this as LV_ASSERT_HANDLER_INCLUDE (lv_assert.h), after it set its default handler. It gets here
 * through lvgl_assert.cmake, so an app has nothing to set.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif
/* ESP-IDF's assert() ends here too: "assert failed: LVGL <file>:<line> (assertion)", then the panic handler. "LVGL"
 * stands where the function's name would be: that would be about 800 more strings, and the backtrace has it. */
void __assert_func(const char *file, int line, const char *func, const char *expr) __attribute__((noreturn));
#ifdef __cplusplus
}
#endif

#undef LV_ASSERT_HANDLER
#define LV_ASSERT_HANDLER __assert_func(__FILE__, __LINE__, "LVGL", "assertion");
