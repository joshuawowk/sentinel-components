/* The log ring: the last few kilobytes of log output, kept in RAM for the console's "log". */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void logring_init(void);
/* Copy out the newest `max_lines` lines (0 = all), oldest first. Returns bytes written. */
size_t logring_tail(char *out, size_t cap, int max_lines);

/* "panic, 2048 bytes kept" or "none"; true if a crash record is kept. */
bool crashlog_summary(char *out, size_t len);

#ifdef __cplusplus
}
#endif
