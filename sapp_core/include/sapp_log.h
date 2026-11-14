/* The log ring: the last few kilobytes of log output, kept in RAM for the console's "log". */
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void logring_init(void);
/* Copy out the newest `max_lines` lines (0 = all), oldest first. Returns bytes written. */
size_t logring_tail(char *out, size_t cap, int max_lines);

#ifdef __cplusplus
}
#endif
