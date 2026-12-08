// NES wrapper around InfoNES (pico-infones fork, GPL-3).
//
// Memory: the two 256x232 index frame buffers live in emu_shared_ram (only one emulator runs at a
// time). The ROM is never copied: PRG/CHR pointers go straight into the XIP-mapped ROM pack.
// The core's own state (2 KB RAM, 8 KB SRAM, 16 KB PPU RAM, 32 KB ChrBuf...) is static.
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "pico/stdlib.h"

#include "InfoNES.h"
#include "InfoNES_System.h"
#include "InfoNES_pAPU.h"

extern "C" {
#include "nes.h"
#include "input.h"
#include "storage.h"
extern uint8_t emu_shared_ram[];          // emu.c, 128 KB
}

extern int InfoNES_FrameDone;              // patched into InfoNES.cpp: InfoNES_Cycle returns per frame

uint8_t (*nes_fb[2])[NES_W];

// The core writes NesPalette[] values into the line buffer (bit 15 marks background pixels),
// so an identity table makes it emit the 6-bit NES colour index; display.c maps it to RGB565.
#define I8(n) n, n + 1, n + 2, n + 3, n + 4, n + 5, n + 6, n + 7
const WORD NesPalette[64] = {I8(0), I8(8), I8(16), I8(24), I8(32), I8(40), I8(48), I8(56)};

static WORD line_buf[NES_W];
static int cur_fb;
static uint8_t pad_state;
static char cur_title[17];
static uint16_t cur_gchk;
static bool has_battery, created;
static bool dirty;
static uint64_t changed_at;
static char fatal_msg[40];

// audio: mono samples for the current frame, high-passed (the NES mix is unipolar)
#define AUD_MAX 480
static int16_t aud[AUD_MAX];
static int aud_n;
static int32_t aud_dc;

// ---- InfoNES system hooks ----
int InfoNES_Menu() { return 0; }
int InfoNES_ReadRom(const char *) { return -1; }
void InfoNES_ReleaseRom() { ROM = nullptr; VROM = nullptr; }
void InfoNES_DebugPrint(const char *msg) { printf("nes: %s\n", msg); }
void InfoNES_MessageBox(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(fatal_msg, sizeof fatal_msg, fmt, ap);
    va_end(ap);
    printf("nes: %s\n", fatal_msg);
}
void InfoNES_SoundInit() {}
int InfoNES_SoundOpen(int, int) { return 0; }
void InfoNES_SoundClose() {}
void InfoNES_LoadFrame() { InfoNES_FrameDone = 1; }

void InfoNES_PadState(DWORD *pad1, DWORD *pad2, DWORD *sys) {
    // NES bit order: A B Select Start Up Down Left Right
    uint8_t s = pad_state, v = 0;
    if (s & BTN_A) v |= 1 << 0;
    if (s & BTN_B) v |= 1 << 1;
    if (s & BTN_SELECT) v |= 1 << 2;
    if (s & BTN_START) v |= 1 << 3;
    if (s & BTN_UP) v |= 1 << 4;
    if (s & BTN_DOWN) v |= 1 << 5;
    if (s & BTN_LEFT) v |= 1 << 6;
    if (s & BTN_RIGHT) v |= 1 << 7;
    *pad1 = v;
    *pad2 = 0;
    *sys = 0;
}

int __not_in_flash_func(InfoNES_GetSoundBufferSize)() { return AUD_MAX - aud_n; }

void __not_in_flash_func(InfoNES_SoundOutput)(int n, BYTE *w1, BYTE *w2, BYTE *w3, BYTE *w4, BYTE *w5) {
    for (int i = 0; i < n && aud_n < AUD_MAX; i++) {
        // Mix tuned for a piezo (2026-12-06): it is loud at the noise channel's high hiss and weak
        // at melody/bass pitches, so the pulses (0..255 each) and triangle (0..255) are boosted
        // and the noise channel (0..15) cut to ~1/10 of the NES ratio (Isaac: "cut snare even more"). DPCM (0..127) unchanged.
        int32_t x = (w1[i] + w2[i]) * 28 + w3[i] * 20 + w4[i] * 5 + w5[i] * 128;
        x <<= 4;
        aud_dc += (x - (aud_dc >> 8));            // DC tracker, ~10 ms
        int32_t y = (x - (aud_dc >> 8)) / 8;
        if (y > 32767) y = 32767;
        if (y < -32768) y = -32768;
        aud[aud_n++] = (int16_t)y;
    }
}

void __not_in_flash_func(InfoNES_PreDrawLine)(int) { InfoNES_SetLineBuffer(line_buf, NES_W); }

void __not_in_flash_func(InfoNES_PostDrawLine)(int line) {
    int y = line - 4;                           // the core draws lines 4..235
    if (y < 0 || y >= NES_H) return;
    uint8_t *o = nes_fb[cur_fb][y];
    const WORD *s = line_buf;
    for (int x = 0; x < NES_W; x += 4) {
        o[x] = (uint8_t)(s[x] & 0x3F);
        o[x + 1] = (uint8_t)(s[x + 1] & 0x3F);
        o[x + 2] = (uint8_t)(s[x + 2] & 0x3F);
        o[x + 3] = (uint8_t)(s[x + 3] & 0x3F);
    }
}

// ---- PicoBoy core API ----
extern "C" bool nes_load(const pack_entry_t *e, char *err, int errlen) {
    const uint8_t *f = pack_rom(e);
    created = false;
    fatal_msg[0] = 0;
    nes_fb[0] = (uint8_t (*)[NES_W])emu_shared_ram;
    nes_fb[1] = (uint8_t (*)[NES_W])(emu_shared_ram + NES_W * NES_H);
    memset(emu_shared_ram, 0x0F, 2 * NES_W * NES_H);     // colour 0x0F is black

    memcpy(&NesHeader, f, sizeof NesHeader);
    if (memcmp(NesHeader.byID, "NES\x1a", 4) != 0) {
        snprintf(err, (size_t)errlen, "Not an NES ROM");
        return false;
    }
    const uint8_t *p = f + 16;
    memset(SRAM, 0, SRAM_SIZE);
    if (NesHeader.byInfo1 & 4) {                // 512-byte trainer goes to $7000
        memcpy(&SRAM[0x1000], p, 512);
        p += 512;
    }
    uint32_t prg = (uint32_t)NesHeader.byRomSize * 0x4000, chr = (uint32_t)NesHeader.byVRomSize * 0x2000;
    if ((uint32_t)(p - f) + prg + chr > e->size) {
        snprintf(err, (size_t)errlen, "ROM file is truncated");
        return false;
    }
    ROM = (BYTE *)p;
    VROM = chr ? (BYTE *)(p + prg) : nullptr;

    strncpy(cur_title, e->title, 16);
    cur_title[16] = 0;
    cur_gchk = e->global_checksum;
    has_battery = (NesHeader.byInfo1 & 2) != 0;
    bool found = has_battery && save_load(cur_title, cur_gchk, SRAM, SRAM_SIZE);

    InfoNES_Init();
    if (InfoNES_Reset() < 0) {
        snprintf(err, (size_t)errlen, "%s", fatal_msg[0] ? fatal_msg : "Unsupported mapper");
        return false;
    }
    SRAMwritten = false;
    dirty = false;
    aud_n = 0;
    aud_dc = 0;
    pad_state = 0;
    created = true;
    fatal_msg[0] = 0;
    printf("nes: %s, mapper %d, PRG %lu KB, CHR %lu KB, battery %s\n", cur_title, e->cart_type,
           (unsigned long)(prg / 1024), (unsigned long)(chr / 1024),
           has_battery ? (found ? "loaded" : "new") : "none");
    return true;
}

extern "C" void nes_set_buttons(uint8_t s) { pad_state = s; }

extern "C" void nes_run_frame(int fb_index) {
    cur_fb = fb_index;
    aud_n = 0;
    InfoNES_Cycle();
    if (SRAMwritten) {
        SRAMwritten = false;
        if (has_battery) {
            dirty = true;
            changed_at = time_us_64();
        }
    }
}

extern "C" int nes_audio(int16_t *stereo) {
    int n = aud_n;
    for (int i = 0; i < n; i++) stereo[2 * i] = stereo[2 * i + 1] = aud[i];
    return n;
}

extern "C" uint32_t nes_ram_size(void) { return has_battery ? SRAM_SIZE : 0; }
extern "C" bool nes_ram_dirty(void) { return dirty; }
extern "C" uint32_t nes_ram_quiet_ms(void) { return (uint32_t)((time_us_64() - changed_at) / 1000); }
extern "C" const char *nes_title(void) { return cur_title; }

extern "C" int nes_save(const char *why) {
    if (!created || !has_battery) return 0;
    if (!dirty && strcmp(why, "manual") != 0) return 0;
    uint64_t t0 = time_us_64();
    int n = save_write(cur_title, cur_gchk, SRAM, SRAM_SIZE);
    if (n >= 0) dirty = false;
    printf("save: %s %s: %d sector(s) written in %lu ms\n", cur_title, why, n,
           (unsigned long)((time_us_64() - t0) / 1000));
    return n;
}

extern "C" bool nes_fatal(char *msg, int len) {
    if (!fatal_msg[0]) return false;
    snprintf(msg, (size_t)len, "%s", fatal_msg);
    return true;
}
