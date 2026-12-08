// JD9853 240x296 colour TFT over SPI0, driven from core 1.
#pragma once
#include <stdint.h>
#include <stdbool.h>

// Game Boy scaling modes (setting "Display").
enum { MODE_FIT = 0, MODE_SHARP = 1, MODE_1X = 2, MODE_COUNT, MODE_PM = 16, MODE_NES = 17 };

#define GB_W 160
#define GB_H 144

// Two Game Boy frame buffers (2-bit shade per byte, plus Peanut-GB palette bits).
// Pokemon Mini draws 96x64 into columns 16..111, rows 0..63.
extern uint8_t gb_fb[2][GB_H][GB_W];
// Game Boy Color: gb_fb holds palette indices 0..63; this is the RGB565 palette in effect per line.
extern uint16_t (*gb_cgb_pal)[GB_H][64];    // [2] buffers, lives in emu_shared_ram (set by emu_load)
extern volatile bool gb_cgb_active;

typedef struct {
    uint8_t mode;              // MODE_FIT / MODE_SHARP / MODE_1X / MODE_PM
} game_view_t;

bool display_init(bool force_safe_speed);   // core 0, before core 1 starts
bool display_present(void);                 // SPI is write-only: true once initialised
uint32_t display_spi_hz(void);
uint32_t display_error_count(void);
uint32_t display_frames_sent(void);

void display_core1_main(void);
bool display_core1_ready(void);

void display_set_overlay(const char *s);    // short status text (e.g. "87%") drawn in the game borders
void display_show_canvas(void);             // stream gfx canvas (waits for idle first)
bool display_try_game(int fb_index, const game_view_t *view);  // false if core 1 busy
void display_set_brightness(uint8_t value); // 0..255 backlight PWM
void display_power_down(void);
void display_power_up(void);
void display_wait_idle(void);
bool display_busy(void);
void display_reconfigure(void);             // re-send MADCTL/INV after a settings change
void display_test_pattern(void);
void display_set_spi(uint32_t hz);
void display_set_spi_ex(uint32_t hz, int mode, int init_variant);         // change SPI clock and re-run the panel init
uint32_t display_last_frame_us(void);
void display_bitbang_probe(int sck, int mosi, int dc, int cs, int init_variant);
