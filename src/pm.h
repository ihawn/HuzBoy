// Pokemon Mini core (PokeMini, GPL-3): ROM read in place from XIP flash, EEPROM saves via storage.c.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "storage.h"

#define PM_FRAME_US_X3 41667        // 72 Hz frames (13888.9 us), times 3

bool pm_load(const pack_entry_t *e, const uint8_t *bios4k, char *err, int errlen);
void pm_unload(void);                         // simulates power-off so the game finishes EEPROM writes
void pm_set_buttons(uint8_t pressed);         // BTN_* bits, 1 = pressed
void pm_run_frame(int fb_index);              // draws 96x64 into gb_fb[fb_index], centred in 128 columns
int pm_audio(int16_t *stereo_out);            // returns the number of stereo pairs (333 or 334 at 24 kHz)
uint32_t pm_ram_size(void);
bool pm_ram_dirty(void);                      // polls the EEPROM for changes
uint32_t pm_ram_quiet_ms(void);
int pm_save(const char *why);
const char *pm_title(void);
uint32_t pm_last_cycles(void);
