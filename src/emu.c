#include "emu.h"
#include <string.h>
#include <stdio.h>
#include "config.h"
#include "display.h"
#include "input.h"
#include "pico/stdlib.h"

#include "minigb_apu.h"
uint8_t audio_read(uint16_t addr);
void audio_write(uint16_t addr, uint8_t val);
struct gb_s;   // walnut_cgb.h prototypes its internals before defining the struct
#include "walnut_cgb.h"   // Walnut-CGB (MIT): Peanut-GB derivative with Game Boy Color support

static struct minigb_apu_ctx apu;
static const uint8_t *rom_ptr;
static uint32_t rom_len;
// 128 KB shared by whichever core runs. Game Boy layout: cart RAM (max 32 KB), then the emulator
// state (~49 KB, incl. GBC's 32 KB WRAM + 16 KB VRAM), then the per-line GBC palettes (36 KB).
// NES keeps its frame buffers here and PM uses it as its arena.
uint8_t emu_shared_ram[128 * 1024] __attribute__((aligned(16)));
#define cart_ram emu_shared_ram
#define GB_RAM_MAX 0x8000u
#define GB_STATE_OFS GB_RAM_MAX
#define GB_PAL_OFS ((GB_STATE_OFS + sizeof(struct gb_s) + 15u) & ~15u)
_Static_assert(GB_PAL_OFS + sizeof(uint16_t[2][GB_H][64]) <= sizeof emu_shared_ram, "GB state does not fit");
#define gb (*(struct gb_s *)(emu_shared_ram + GB_STATE_OFS))
static uint32_t ram_size;
static volatile bool ram_dirty;
static uint64_t ram_changed_at;
static int draw_fb;
static char cur_title[17];
static uint16_t cur_gchk;
static bool fatal;
static char fatal_msg[40];
static uint32_t soft_errors;

uint8_t audio_read(uint16_t addr) { return minigb_apu_audio_read(&apu, addr); }
void audio_write(uint16_t addr, uint8_t val) { minigb_apu_audio_write(&apu, addr, val); }

static uint8_t rom_read(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    return addr < rom_len ? rom_ptr[addr] : 0xFF;
}

static uint16_t rom_read16(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    if (addr + 2 > rom_len) return 0xFFFF;
    uint16_t v;
    memcpy(&v, rom_ptr + addr, 2);
    return v;
}

static uint32_t rom_read32(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    if (addr + 4 > rom_len) return 0xFFFFFFFFu;
    uint32_t v;
    memcpy(&v, rom_ptr + addr, 4);
    return v;
}

static uint8_t ram_read(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    return addr < ram_size ? cart_ram[addr] : 0xFF;
}

static void ram_write(struct gb_s *g, const uint_fast32_t addr, const uint8_t val) {
    (void)g;
    if (addr < ram_size && cart_ram[addr] != val) {
        cart_ram[addr] = val;
        ram_dirty = true;
        ram_changed_at = time_us_64();
    }
}

static void gb_err(struct gb_s *g, const enum gb_error_e e, const uint16_t addr) {
    (void)g;
    if (e == GB_INVALID_OPCODE) {
        fatal = true;
        snprintf(fatal_msg, sizeof fatal_msg, "Bad opcode @%04X", addr);
    } else if (soft_errors++ < 5) {
        printf("emu: error %d at %04X (ignored)\n", (int)e, addr);
    }
}

// GBC: pixels are indices into the 64-entry RGB565 palette (BG 0..31, OBJ 32..63); keep a copy
// of the palette per line so mid-frame palette changes show correctly.
static bool drew;
bool emu_frame_drawn(void) { return drew; }

static void lcd_line(struct gb_s *g, const uint8_t *pixels, const uint_fast8_t line) {
    drew = true;
    memcpy(gb_fb[draw_fb][line], pixels, GB_W);
    if (g->cgb.cgbMode) memcpy(gb_cgb_pal[draw_fb][line], g->cgb.fixPalette, sizeof g->cgb.fixPalette);
}

bool emu_load(const uint8_t *rom, uint32_t rom_size, const char *title, uint16_t gchk,
              char *err, int errlen) {
    rom_ptr = rom;
    rom_len = rom_size;
    fatal = false;
    soft_errors = 0;
    ram_dirty = false;
    enum gb_init_error_e r = gb_init(&gb, rom_read, rom_read16, rom_read32, ram_read, ram_write, gb_err, NULL);
    if (r != GB_INIT_NO_ERROR) {
        snprintf(err, (size_t)errlen, r == GB_INIT_CARTRIDGE_UNSUPPORTED ? "Unsupported cart" : "Bad checksum");
        return false;
    }
    size_t sz = 0;
    if (gb_get_save_size_s(&gb, &sz) != 0 || sz > GB_RAM_MAX) {
        snprintf(err, (size_t)errlen, "Cart RAM too big");
        return false;
    }
    ram_size = (uint32_t)sz;
    strncpy(cur_title, title, 16);
    cur_title[16] = 0;
    cur_gchk = gchk;
    memset(cart_ram, 0xFF, GB_RAM_MAX);
    if (ram_size) {
        bool found = save_load(cur_title, cur_gchk, cart_ram, ram_size);
        printf("emu: cart RAM %lu bytes, save %s\n", (unsigned long)ram_size, found ? "loaded" : "not found (new)");
    }
    gb_init_lcd(&gb, lcd_line);
    minigb_apu_audio_init(&apu);
    gb.direct.joypad = 0xFF;
    // The panel shows at most ~30 fps, so only render every other frame (the CPU still runs all 60).
    gb.direct.frame_skip = true;
    gb_cgb_pal = (uint16_t (*)[GB_H][64])(emu_shared_ram + GB_PAL_OFS);
    gb_cgb_active = gb.cgb.cgbMode != 0;
    printf("emu: %s mode\n", gb_cgb_active ? "Game Boy Color" : "Game Boy");
    return true;
}

void emu_set_buttons(uint8_t pressed) { gb.direct.joypad = (uint8_t)~pressed; }

void emu_run_frame(int fb_index) {
    draw_fb = fb_index;
    drew = false;
    gb_run_frame_dualfetch(&gb);
}

void emu_audio(int16_t *stereo_out) { minigb_apu_audio_callback(&apu, stereo_out); }

void emu_tick_rtc(void) {
    // Walnut-CGB advances the MBC3 RTC from emulated cycles; nothing to do here.
}

bool emu_fatal(char *msg, int len) {
    if (fatal && msg) snprintf(msg, (size_t)len, "%s", fatal_msg);
    return fatal;
}

uint32_t emu_ram_size(void) { return ram_size; }
bool emu_ram_dirty(void) { return ram_dirty; }
uint32_t emu_ram_quiet_ms(void) { return (uint32_t)((time_us_64() - ram_changed_at) / 1000); }
const char *emu_title(void) { return cur_title; }

int emu_save(const char *why) {
    if (!ram_size) return 0;
    if (!ram_dirty && strcmp(why, "manual") != 0) return 0;
    ram_dirty = false;
    uint64_t t0 = time_us_64();
    int n = save_write(cur_title, cur_gchk, cart_ram, ram_size);
    printf("save: %s %s: %d sector(s) written in %lu ms\n", cur_title, why, n,
           (unsigned long)((time_us_64() - t0) / 1000));
    if (n < 0) ram_dirty = true;
    return n;
}
