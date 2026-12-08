#include "gfx.h"
#include <string.h>
#include "font.h"

uint8_t canvas[TFT_H][TFT_W / 2];

#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
const uint16_t canvas_pal[16] = {
    [C_BLACK] = RGB(0, 0, 0),         [C_WHITE] = RGB(255, 255, 255),
    [C_GREY] = RGB(160, 164, 176),    [C_DKGREY] = RGB(70, 74, 86),
    [C_YELLOW] = RGB(255, 214, 64),   [C_HEAD] = RGB(28, 44, 92),
    [C_SEL] = RGB(56, 100, 210),      [C_RED] = RGB(230, 60, 70),
    [C_GREEN] = RGB(70, 200, 110),    [C_BLUE] = RGB(40, 90, 200),
    [C_LTBLUE] = RGB(140, 180, 255),  [C_ORANGE] = RGB(255, 150, 40),
    [C_PURPLE] = RGB(150, 90, 220),   [C_BODY] = RGB(16, 20, 32),
    [C_DIM] = RGB(110, 116, 132),     [C_CYAN] = RGB(80, 220, 230),
};

void gfx_clear(uint8_t c) { memset(canvas, (c & 15) * 0x11, sizeof canvas); }

void gfx_pixel(int x, int y, uint8_t c) {
    if ((unsigned)x >= TFT_W || (unsigned)y >= TFT_H) return;
    uint8_t *p = &canvas[y][x >> 1];
    if (x & 1) *p = (uint8_t)((*p & 0x0F) | (c << 4));
    else *p = (uint8_t)((*p & 0xF0) | (c & 15));
}

void gfx_hline(int x, int y, int w, uint8_t c) {
    if ((unsigned)y >= TFT_H) return;
    if (x < 0) { w += x; x = 0; }
    if (x + w > TFT_W) w = TFT_W - x;
    if (w <= 0) return;
    if (x & 1) { gfx_pixel(x, y, c); x++; w--; }
    if (w >= 2) memset(&canvas[y][x >> 1], (c & 15) * 0x11, (size_t)(w >> 1));
    if (w & 1) gfx_pixel(x + w - 1, y, c);
}

void gfx_vline(int x, int y, int h, uint8_t c) {
    for (int i = 0; i < h; i++) gfx_pixel(x, y + i, c);
}

void gfx_fill_rect(int x, int y, int w, int h, uint8_t c) {
    for (int j = 0; j < h; j++) gfx_hline(x, y + j, w, c);
}

void gfx_rect(int x, int y, int w, int h, uint8_t c) {
    gfx_hline(x, y, w, c);
    gfx_hline(x, y + h - 1, w, c);
    gfx_vline(x, y, h, c);
    gfx_vline(x + w - 1, y, h, c);
}

void gfx_round_rect(int x, int y, int w, int h, int r, uint8_t c, bool filled) {
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    for (int j = 0; j < h; j++) {
        int inset = 0;
        int dy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
        if (dy) {
            // smallest inset with (r-inset)^2 + dy^2 <= r^2 (approx circle)
            while (inset < r && (r - inset) * (r - inset) + dy * dy > r * r + r) inset++;
        }
        if (filled || j == 0 || j == h - 1) gfx_hline(x + inset, y + j, w - 2 * inset, c);
        else {
            gfx_pixel(x + inset, y + j, c);
            gfx_pixel(x + w - 1 - inset, y + j, c);
        }
    }
    if (!filled && r > 0) {
        // close gaps on the curved part
        for (int j = 1; j < r; j++) {
            int dy = r - j, in0 = 0, in1 = 0;
            while (in0 < r && (r - in0) * (r - in0) + dy * dy > r * r + r) in0++;
            int dy1 = dy + 1;
            while (in1 < r && (r - in1) * (r - in1) + dy1 * dy1 > r * r + r) in1++;
            if (in1 > in0 + 1) {
                gfx_hline(x + in0, y + j, in1 - in0, c);
                gfx_hline(x + w - in1, y + j, in1 - in0, c);
                gfx_hline(x + in0, y + h - 1 - j, in1 - in0, c);
                gfx_hline(x + w - in1, y + h - 1 - j, in1 - in0, c);
            }
        }
    }
}

void gfx_circle(int cx, int cy, int r, uint8_t c, bool filled) {
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d = dx * dx + dy * dy;
            if (filled ? d <= r * r + r : (d <= r * r + r && d >= r * r - r))
                gfx_pixel(cx + dx, cy + dy, c);
        }
    }
}

int gfx_text(int x, int y, const char *s, uint8_t c, int scale) {
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = '?';
        const uint8_t *g = font5x7[ch - 32];
        for (int col = 0; col < 5; col++)
            for (int row = 0; row < 8; row++)
                if (g[col] & (1u << row)) gfx_fill_rect(x + col * scale, y + row * scale, scale, scale, c);
        x += FONT_W * scale;
    }
    return x;
}

int gfx_text_width(const char *s, int scale) {
    int n = (int)strlen(s);
    return n ? (n * FONT_W - 1) * scale : 0;
}

void gfx_text_right(int right_x, int y, const char *s, uint8_t c, int scale) {
    gfx_text(right_x - gfx_text_width(s, scale) + 1, y, s, c, scale);
}

void gfx_text_center(int cx, int y, const char *s, uint8_t c, int scale) {
    gfx_text(cx - gfx_text_width(s, scale) / 2, y, s, c, scale);
}

uint32_t gfx_hash(void) {
    const uint32_t *p = (const uint32_t *)canvas;
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < sizeof canvas / 4; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
