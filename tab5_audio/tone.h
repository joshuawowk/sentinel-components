/* The samples of audio_tone() (tab5_audio.c). Plain C, no ESP-IDF (host test: tests/host/test_audio_tone.c). */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define TONE_PEAK       16384   /* half of full scale */
#define TONE_RAMP_MS    8       /* the fade at each end */

/*
 * Fill `frames` stereo frames (left, right) with a part of a sine tone of `len` frames at `hz`, sampled at `rate`:
 * frame i of `lr` is frame `at + i` of the tone. Frames before the tone (at + i < 0) and after it are silence, so a
 * caller gets the silence around the tone from the same call. The tone goes into the left channel only; the right is
 * silent. It fades in and out over TONE_RAMP_MS (less when it is shorter than two fades) and starts and ends at zero.
 */
void tone_fill(int16_t *lr, size_t frames, int64_t at, size_t len, uint32_t hz, uint32_t rate);
