// Drawing into the colour canvas: TFT_W x TFT_H, 4 bits per pixel (16-colour palette).
// The display streams it to the panel through the palette (display_show_canvas).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "config.h"

#define FONT_W 6   // 5 px glyph + 1 px gap (at scale 1)
#define FONT_H 8

enum {
    C_BLACK, C_WHITE, C_GREY, C_DKGREY, C_YELLOW, C_HEAD, C_SEL, C_RED,
    C_GREEN, C_BLUE, C_LTBLUE, C_ORANGE, C_PURPLE, C_BODY, C_DIM, C_CYAN,
};

extern uint8_t canvas[TFT_H][TFT_W / 2];
extern const uint16_t canvas_pal[16];     // RGB565

void gfx_clear(uint8_t c);
void gfx_pixel(int x, int y, uint8_t c);
void gfx_fill_rect(int x, int y, int w, int h, uint8_t c);
void gfx_rect(int x, int y, int w, int h, uint8_t c);
void gfx_round_rect(int x, int y, int w, int h, int r, uint8_t c, bool filled);
void gfx_circle(int cx, int cy, int r, uint8_t c, bool filled);
void gfx_hline(int x, int y, int w, uint8_t c);
void gfx_vline(int x, int y, int h, uint8_t c);
// Text with the 5x7 font, scaled by an integer factor; transparent background. Returns end x.
int gfx_text(int x, int y, const char *s, uint8_t c, int scale);
int gfx_text_width(const char *s, int scale);
void gfx_text_right(int right_x, int y, const char *s, uint8_t c, int scale);
void gfx_text_center(int cx, int y, const char *s, uint8_t c, int scale);
uint32_t gfx_hash(void);                  // cheap checksum of the canvas (skip unchanged frames)
