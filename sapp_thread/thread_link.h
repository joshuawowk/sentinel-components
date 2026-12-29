/* Between thread.c (C) and usb_spinel.cpp (OpenThread's Spinel interface in C++), USB link only. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The receive ring: filled by sapp_usbserial's rx callback (on the USB driver's task), read by
 * sapp_thread's start check and then by OpenThread's task. A byte written wakes the main loop
 * through an eventfd (sth_link_fd). */
size_t sth_link_read(uint8_t *out, size_t max, uint32_t timeout_ms);
bool sth_link_pending(void);
int sth_link_fd(void);              /* -1 before sth_start */
void sth_link_clear_wake(void);
uint32_t sth_link_dropped(void);    /* bytes lost to a full ring */
/* Sends; reopens the port first if it was lost (a C5 on its own USB port re-enumerates when it
 * restarts). */
bool sth_link_send(const uint8_t *data, size_t len);
uint32_t sth_link_baud(void);

#ifdef __cplusplus
}
#endif
