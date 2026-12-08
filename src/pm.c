// Pokemon Mini wrapper around the PokeMini core.
//
// Memory: the core's buffers (LCD, EEPROM, audio FIFO, colour PRC) come from a bump arena that
// shares the Game Boy cart-RAM buffer (only one emulator runs at a time). The ROM is never
// copied: PM_ROM points straight into the XIP-mapped ROM pack.
#include "pm_prefix.h"
#include "pm.h"
#include <string.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "display.h"
#include "input.h"

#include "PokeMini.h"
#include "Hardware.h"
#include "MinxIO.h"
#include "MinxLCD.h"
#include "MinxAudio.h"
#include "CommandLine.h"

extern uint8_t emu_shared_ram[];          // emu.c, 128 KB
#define ARENA_SIZE (128 * 1024)
static uint32_t arena_used;

void *pm_malloc(size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (arena_used + n > ARENA_SIZE) {
        printf("pm: arena out of memory (%u + %u)\n", (unsigned)arena_used, (unsigned)n);
        return NULL;
    }
    void *p = emu_shared_ram + arena_used;
    arena_used += (uint32_t)n;
    return p;
}
void pm_free(void *p) { (void)p; }        // the arena is reset at each game load

#define EEP_SIZE 8192
static uint8_t *eep_saved;                // last state written to (or read from) flash
static bool created, dirty;
static uint64_t changed_at, last_poll;
static char cur_title[17];
static uint16_t cur_gchk;
static uint32_t audio_frac, last_cycles;

bool pm_load(const pack_entry_t *e, const uint8_t *bios4k, char *err, int errlen) {
    if (created) PokeMini_Destroy();
    created = false;
    arena_used = 0;

    CommandLineInit();
    CommandLine.forcefreebios = bios4k ? 0 : 1;
    CommandLine.bios_file[0] = 0;
    CommandLine.eeprom_file[0] = 0;
    CommandLine.eeprom_share = 0;
    CommandLine.updatertc = 0;            // no host RTC on the Pico: the game's clock starts at boot
    CommandLine.synccycles = 16;
    CommandLine.sound = MINX_AUDIO_GENERATED;
    CommandLine.piezofilter = 1;
    CommandLine.lcdmode = 0;              // analog: games' flicker greys come out as shades
    CommandLine.low_battery = 0;

    if (!PokeMini_Create(0, 2048)) {
        snprintf(err, (size_t)errlen, "Out of memory");
        return false;
    }
    created = true;
    PokeMini_SetLCDMode(0);
    MinxAudio_ChangeFilter(CommandLine.piezofilter);
    MinxAudio_ChangeEngine(CommandLine.sound);

    // ROM in place from flash. The core masks addresses with (power of two - 1).
    uint32_t full = 1u << e->rom_size_code;
    PM_ROM_Alloc = 0;
    PM_ROM = (uint8_t *)pack_rom(e);
    PM_ROM_Mask = (int)(full - 1);
    PM_ROM_Size = (int)full;

    if (bios4k) {
        memcpy(PM_BIOS, bios4k, 4096);
        PokeMini_FreeBIOS = 0;
    }

    strncpy(cur_title, e->title, 16);
    cur_title[16] = 0;
    cur_gchk = e->global_checksum;
    MinxIO_FormatEEPROM();
    eep_saved = pm_malloc(EEP_SIZE);
    if (!eep_saved) {
        snprintf(err, (size_t)errlen, "Out of memory");
        return false;
    }
    bool found = save_load(cur_title, cur_gchk, EEPROM, EEP_SIZE);
    memcpy(eep_saved, EEPROM, EEP_SIZE);
    dirty = false;
    printf("pm: %s, ROM %lu KB (mask %lu KB), BIOS %s, EEPROM %s, arena %lu KB\n", cur_title,
           (unsigned long)(e->size / 1024), (unsigned long)(full / 1024), bios4k ? "Nintendo" : "free",
           found ? "loaded" : "new", (unsigned long)(arena_used / 1024));
    PokeMini_Reset(0);
    audio_frac = 0;
    return true;
}

void pm_unload(void) {
    if (!created) return;
    // Hold power until the CPU halts (at most 1 emulated second) so EEPROM writes finish.
    for (int i = 0; i < 72 && MinxCPU.Status != MINX_STATUS_HALT; i++) {
        MinxIO_Keypad(MINX_KEY_POWER, 1);
        PokeMini_EmulateFrame();
    }
    MinxIO_Keypad(MINX_KEY_POWER, 0);
}

void pm_set_buttons(uint8_t s) {
    static uint8_t prev;
    static const struct { uint8_t btn, key; } map[] = {
        {BTN_A, MINX_KEY_A}, {BTN_B, MINX_KEY_B}, {BTN_START, MINX_KEY_C},
        {BTN_UP, MINX_KEY_UP}, {BTN_DOWN, MINX_KEY_DOWN}, {BTN_LEFT, MINX_KEY_LEFT},
        {BTN_RIGHT, MINX_KEY_RIGHT}, {BTN_SELECT, MINX_KEY_SHOCK},
    };
    uint8_t ch = s ^ prev;
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (ch & map[i].btn) MinxIO_Keypad(map[i].key, (s & map[i].btn) ? 1 : 0);
    prev = s;
}

void pm_run_frame(int fb_index) {
    last_cycles = (uint32_t)PokeMini_EmulateFrame();
    // 0..255 intensity (high = dark pixel) -> 0..3 shade, dark lights the OLED like the GB path.
    for (int y = 0; y < 64; y++) {
        uint8_t *row = gb_fb[fb_index][y];
        const uint8_t *src = &LCDPixelsA[y * 96];
        memset(row, 0, 16);
        for (int x = 0; x < 96; x++) row[16 + x] = (uint8_t)((src[x] * 3 + 127) / 255);
        memset(row + 112, 0, 16);
    }
}

int pm_audio(int16_t *stereo) {
    // 24000 / 72 = 333.33: two frames of 333 then one of 334.
    int n = 333;
    if (++audio_frac == 3) { audio_frac = 0; n = 334; }
    static int16_t mono[340];
    MinxAudio_GetSamplesS16Ch(mono, n, 1);
    for (int i = 0; i < n; i++) stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    return n;
}

uint32_t pm_ram_size(void) { return EEP_SIZE; }

bool pm_ram_dirty(void) {
    uint64_t now = time_us_64();
    if (created && now - last_poll >= 250000) {      // 8 KB compare, 4x a second
        last_poll = now;
        static bool was_diff;
        bool diff = memcmp(EEPROM, eep_saved, EEP_SIZE) != 0;
        if (diff && !dirty) changed_at = now;
        if (diff) {
            // restart the quiet timer while the game keeps writing
            static uint32_t sum_prev;
            uint32_t sum = 0;
            for (int i = 0; i < EEP_SIZE; i += 4) sum = sum * 31 + *(const uint32_t *)&EEPROM[i];
            if (!was_diff || sum != sum_prev) changed_at = now;
            sum_prev = sum;
        }
        was_diff = diff;
        dirty = diff;
    }
    return dirty;
}

uint32_t pm_ram_quiet_ms(void) { return (uint32_t)((time_us_64() - changed_at) / 1000); }
const char *pm_title(void) { return cur_title; }
uint32_t pm_last_cycles(void) { return last_cycles; }

int pm_save(const char *why) {
    if (!created) return 0;
    bool diff = memcmp(EEPROM, eep_saved, EEP_SIZE) != 0;
    if (!diff && strcmp(why, "manual") != 0) return 0;
    uint64_t t0 = time_us_64();
    int n = save_write(cur_title, cur_gchk, EEPROM, EEP_SIZE);
    if (n >= 0) {
        memcpy(eep_saved, EEPROM, EEP_SIZE);
        dirty = false;
    }
    printf("save: %s %s: %d sector(s) written in %lu ms\n", cur_title, why, n,
           (unsigned long)((time_us_64() - t0) / 1000));
    return n;
}
