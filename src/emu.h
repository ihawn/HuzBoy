// Walnut-CGB (Game Boy + Game Boy Color) wrapper: ROM from XIP flash, cart RAM in SRAM, saves via storage.c.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "storage.h"

#define EMU_AUDIO_SAMPLES 401     // per frame at 24 kHz (minigb_apu AUDIO_SAMPLES)

bool emu_load(const uint8_t *rom, uint32_t rom_size, const char *title, uint16_t gchk,
              char *err, int errlen);
void emu_set_buttons(uint8_t pressed);       // BTN_* bits, 1 = pressed
void emu_run_frame(int fb_index);            // draws into gb_fb[fb_index]
void emu_audio(int16_t *stereo_out);         // EMU_AUDIO_SAMPLES stereo pairs
void emu_tick_rtc(void);                     // call once per second
bool emu_fatal(char *msg, int len);
bool emu_frame_drawn(void);                  // false if the last frame skipped rendering          // true after an unrecoverable emulator error

uint32_t emu_ram_size(void);
bool emu_ram_dirty(void);
uint32_t emu_ram_quiet_ms(void);             // ms since cart RAM last changed
int emu_save(const char *why);               // writes changed sectors; <0 on error
const char *emu_title(void);
