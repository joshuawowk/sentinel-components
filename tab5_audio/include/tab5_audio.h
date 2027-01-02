/*
 * Tab5 audio: the ES8388 codec (speaker and 3.5 mm headphone jack) and the ES7210 microphone
 * ADC, on one I2S port in full duplex, through Espressif's esp_codec_dev. Both directions run
 * at the same sample rate, 16 bits per sample.
 *
 * Output takes interleaved stereo frames (left, right). Input gives frames of four channels,
 * as the ES7210 sends them in TDM:
 *   [0] left microphone   [1] echo reference   [2] right microphone   [3] headset microphone
 * The Tab5's two built-in microphones are [0] and [2]; [3] carries a headset's microphone when
 * one is plugged into the jack.
 *
 * The speaker amplifier (IO expander E1.P1) is separate from the codec: audio_speaker(false)
 * leaves sound on the headphone jack only. It starts off, so nothing is heard from the speaker
 * until an app turns it on. The speaker is mono and plays the LEFT channel only (measured on a
 * Tab5, 2026-12-04): put anything meant for the speaker in the left channel, or in both.
 *
 * An app that only plays sounds starts the output alone (audio_init_output(), or just audio_tone()): the
 * microphones' DMA and the ES7210 are not started, which also leaves about 24 KB of internal memory free (measured
 * on a Tab5, 2027-01-01). audio_init() later adds the microphones.
 *
 * I2S DMA survives the CPU-only reset that esp_restart() does on the P4 and can write into the
 * next image as it boots; audio_init() makes audio_stop() a shutdown handler before it starts anything, so every
 * esp_restart() (sapp_restart, sapp_return_to_launcher) stops it first.
 *
 * Needs board_init() first: the codecs are on the system I2C bus (board_i2c()).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_IN_CHANNELS   4
#define AUDIO_IN_MIC_L      0
#define AUDIO_IN_REF        1
#define AUDIO_IN_MIC_R      2
#define AUDIO_IN_HEADSET    3

/* Start I2S and both codecs at `sample_rate` (8000..48000; 48000 is what M5Stack's own
 * firmware uses). Output volume starts at 0 (muted) and the speaker amplifier off. */
esp_err_t audio_init(uint32_t sample_rate);
/* The same for the output alone: no microphones. Does nothing to microphones that are already on (but sets the rate).
 * audio_init() afterwards replaces it with both directions; it waits for a tone under way and starts muted with the
 * amplifier off, as always: set the volume and the speaker again. */
esp_err_t audio_init_output(uint32_t sample_rate);
bool audio_ready(void);         /* both directions: audio_read() and audio_write() work */
bool audio_output_ready(void);  /* audio_write() and audio_tone() work, with or without the microphones */
uint32_t audio_rate(void);
/* Reopen what is open at another rate (a 44.1 kHz file, say). Blocks reads and writes
 * meanwhile. */
esp_err_t audio_set_rate(uint32_t sample_rate);

/* Write interleaved stereo frames. Returns the frames written; fewer when the timeout ran out. */
size_t audio_write(const int16_t *lr, size_t frames, uint32_t timeout_ms);
/* A sine tone of `ms` milliseconds (1..AUDIO_TONE_MAX_MS) at `hz` (AUDIO_TONE_MIN_HZ to below half the sample rate)
 * at the volume set with audio_set_volume(), in the LEFT channel (what the speaker plays). It fades in and out, so it
 * does not click. The speaker amplifier is on only while it plays: off again afterwards, unless the app had it on
 * before. Returns when the tone has left the DMA, about 110 ms more than `ms` at 48 kHz, so call it from a task that
 * may wait; a second call waits for the first. Do not call audio_write() from another task meanwhile, the two would
 * be mixed in pieces. ESP_ERR_INVALID_STATE before audio_init() or when audio_stop() cuts it short, ESP_ERR_TIMEOUT
 * when the DMA takes no more samples.
 *
 * When the sound is not started (never, or after audio_stop()), it starts the output alone at 48 kHz and keeps the
 * volume and the speaker as they were set before (the volume is 0, silent, until audio_set_volume()).
 *
 * The amplifier is switched as the tone found it: audio_speaker(true) from another task during a tone that began with
 * the speaker off is undone when the tone ends. Set it again after the call returns. */
#define AUDIO_TONE_MIN_HZ   20
#define AUDIO_TONE_MAX_MS   5000
esp_err_t audio_tone(uint32_t hz, uint32_t ms);
/* 0..100; 0 mutes the codec output. */
esp_err_t audio_set_volume(int percent);
int audio_volume(void);
/* The speaker amplifier. Off: the headphone jack only. */
esp_err_t audio_speaker(bool on);
bool audio_speaker_on(void);
/* True while the headphone jack's detect line reads as plugged (see audio_hp_detect_raw()). */
bool audio_headphones(void);
/* The detect line as read (E1.P7), for checking its polarity on a device: -1 if unreadable. */
int audio_hp_detect_raw(void);

/* Read frames of AUDIO_IN_CHANNELS channels. Returns the frames read. After audio_stop() it returns 0, one tick later
 * (audio_write() too, since v0.37.0), so that a loop around it does not keep a core busy. A loop still needs a pause of its
 * own after a read that gave nothing, vTaskDelay(1) or more: a read can fail at once for other reasons. */
size_t audio_read(int16_t *frames, size_t count, uint32_t timeout_ms);
/* Microphone gain in dB for every channel, 0..37.5 (the ES7210's range; steps of 3 dB up to
 * 33, then 34.5, 36, 37.5). */
esp_err_t audio_set_mic_gain(float db);
float audio_mic_gain(void);

/* Stop both directions' DMA and mute. audio_init() again to restart. Waits up to 0.3 s for an audio_read() and an
 * audio_write() under way in other tasks: those need not be stopped before it. An audio_init() in another task meanwhile
 * waits for the end of it, then starts the sound again. During a restart it returns ESP_ERR_INVALID_STATE instead. */
void audio_stop(void);

#ifdef __cplusplus
}
#endif
