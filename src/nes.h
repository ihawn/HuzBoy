// NES core (InfoNES via pico-infones, GPL-3): ROM read in place from XIP flash, battery RAM
// saves via storage.c. Frame: 256x232 palette indices (lines 4..235 of the 240-line picture).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "storage.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NES_W 256
#define NES_H 232
#define NES_FRAME_US_X3 50000        // 60 Hz frames: 400 samples at 24 kHz each

// The two frame buffers (6-bit NES colour per byte), in emu_shared_ram while a NES game runs.
extern uint8_t (*nes_fb[2])[NES_W];

bool nes_load(const pack_entry_t *e, char *err, int errlen);
void nes_set_buttons(uint8_t pressed);       // BTN_* bits, 1 = pressed
void nes_run_frame(int fb_index);
int nes_audio(int16_t *stereo_out);          // stereo pairs produced by the last frame (~400)
uint32_t nes_ram_size(void);
bool nes_ram_dirty(void);
uint32_t nes_ram_quiet_ms(void);
int nes_save(const char *why);
const char *nes_title(void);
bool nes_fatal(char *msg, int len);

#ifdef __cplusplus
}
#endif
