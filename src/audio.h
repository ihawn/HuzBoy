// Piezo audio on GP20: PWM carrier ~100 kHz, samples fed by DMA paced by a DMA timer.
#pragma once
#include <stdint.h>

void audio_init(void);
void audio_set_volume(int8_t vol);                 // -1 = mute, 0..4
void audio_frame(const int16_t *stereo, int n);    // n stereo sample pairs (one emulated frame)
void audio_silence(void);                          // stop output now, pin driven LOW
int audio_is_running(void);
void audio_stats(char *buf, int len);              // debug line; resets the counters
void audio_tone(int hz, int ms);                   // blocking square wave on the pin (wiring test)
