/* The EDID the TC358743 presents to the HDMI source: no ESP-IDF dependency (host-tested). */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Two blocks (256 bytes): EDID 1.3 base block plus a CEA-861 extension, naming the display
 * `name` (at most 12 characters). Preferred mode 1920x1080 at 50 Hz: the fastest 1080p a
 * 2-lane CSI-2 link at 972 Mbit/s per lane carries as 8-bit YUV 4:2:2 (60 Hz needs 995).
 * Also offered: 1080p30/25, 720p60/50, 480p60. Returns the length.
 */
size_t tc358743_build_edid(uint8_t out[256], const char *name);

#ifdef __cplusplus
}
#endif
