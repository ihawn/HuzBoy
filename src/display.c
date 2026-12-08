// JD9853 2.01" 240x296 IPS TFT on SPI0 (GP2 SCK, GP3 MOSI, GP7 DC, GP8 CS, GP6 RST; BL GP22 unwired).
// Core 1 streams either the 4bpp UI canvas (through its palette) or a scaled game frame,
// a few lines at a time into double line buffers sent by DMA.
#include "display.h"
#include <string.h>
#include <stdio.h>
#include "config.h"
#include "gfx.h"
#include "storage.h"
#include "nes.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/spi.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"
#include "hardware/sync.h"

uint8_t gb_fb[2][GB_H][GB_W];
uint16_t (*gb_cgb_pal)[GB_H][64];
volatile bool gb_cgb_active;

#define SPI spi0
static int dma_ch = -1;
static uint32_t spi_hz;
static bool present;
static volatile uint32_t frames_sent, err_count, last_frame_us;
static uint8_t cur_bl = 128;

// ---- low level ----
static void __not_in_flash_func(bus_wait)(void) {
    while (dma_channel_is_busy((uint)dma_ch)) tight_loop_contents();
    while (spi_is_busy(SPI)) tight_loop_contents();
    while (spi_is_readable(SPI)) (void)spi_get_hw(SPI)->dr;
}

static void __not_in_flash_func(cmd)(uint8_t c, const uint8_t *d, int n) {
    bus_wait();
    gpio_put(PIN_TFT_DC, 0);
    spi_write_blocking(SPI, &c, 1);
    gpio_put(PIN_TFT_DC, 1);
    if (n) spi_write_blocking(SPI, d, (size_t)n);
}

static void __not_in_flash_func(dma_send)(const void *buf, uint32_t nbytes) {
    while (dma_channel_is_busy((uint)dma_ch)) tight_loop_contents();
    dma_channel_transfer_from_buffer_now((uint)dma_ch, buf, nbytes);
}

static void __not_in_flash_func(set_window)(int x0, int y0, int x1, int y1) {
    x0 += settings.tft_xofs; x1 += settings.tft_xofs;
    y0 += settings.tft_yofs; y1 += settings.tft_yofs;
    uint8_t ca[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
    uint8_t ra[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    cmd(0x2A, ca, 4);
    cmd(0x2B, ra, 4);
    cmd(0x2C, NULL, 0);
}

static uint8_t madctl(void) {
#if TFT_LANDSCAPE
    // 0: MV|MX, 1: MV|MY (180 deg), 2: MV (mirror of 0), 3: MV|MX|MY (mirror of 1)
    static const uint8_t tab[4] = {0x60, 0xA0, 0x20, 0xE0};
    uint8_t m = tab[settings.tft_rot & 3];
#else
    static const uint8_t tab[4] = {0x00, 0xC0, 0x40, 0x80};
    uint8_t m = tab[settings.tft_rot & 3];
#endif
    return (uint8_t)(m | (settings.tft_bgr ? 0x08 : 0));
}

static void send_orientation(void) {
    uint8_t m = madctl();
    cmd(0x36, &m, 1);
    cmd(settings.tft_inv ? 0x21 : 0x20, NULL, 0);
}

// Vendor init for JD9853 (from Waveshare's ESP32-C6-Touch-LCD-1.47 driver, which uses the same
// controller); the Estardyn module's own sequence isn't published.
typedef struct { uint8_t cmd, n; uint16_t delay_ms; uint8_t d[32]; } init_t;
static const init_t init_seq[] = {
    {0x11, 0, 120, {0}},
    {0xDF, 2, 0, {0x98, 0x53}},
    {0xDF, 2, 0, {0x98, 0x53}},
    {0xB2, 1, 0, {0x23}},
    {0xB7, 4, 0, {0x00, 0x47, 0x00, 0x6F}},
    {0xBB, 6, 0, {0x1C, 0x1A, 0x55, 0x73, 0x63, 0xF0}},
    {0xC0, 2, 0, {0x44, 0xA4}},
    {0xC1, 1, 0, {0x16}},
    {0xC3, 8, 0, {0x7D, 0x07, 0x14, 0x06, 0xCF, 0x71, 0x72, 0x77}},
    {0xC4, 12, 0, {0x00, 0x00, 0xA0, 0x79, 0x0B, 0x0A, 0x16, 0x79, 0x0B, 0x0A, 0x16, 0x82}},
    {0xC8, 32, 0, {0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28, 0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00,
                   0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28, 0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00}},
    {0xD0, 5, 0, {0x04, 0x06, 0x6B, 0x0F, 0x00}},
    {0xD7, 2, 0, {0x00, 0x30}},
    {0xE6, 1, 0, {0x14}},
    {0xDE, 1, 0, {0x01}},
    {0xB7, 5, 0, {0x03, 0x13, 0xEF, 0x35, 0x35}},
    {0xC1, 3, 0, {0x14, 0x15, 0xC0}},
    {0xC2, 2, 0, {0x06, 0x3A}},
    {0xC4, 2, 0, {0x72, 0x12}},
    {0xBE, 1, 0, {0x00}},
    {0xDE, 1, 0, {0x02}},
    {0xE5, 3, 0, {0x00, 0x02, 0x00}},
    {0xE5, 3, 0, {0x01, 0x02, 0x00}},
    {0xDE, 1, 0, {0x00}},
    {0x35, 1, 0, {0x00}},
    {0x3A, 1, 0, {0x05}},          // RGB565
};

// Alternative init (mydazy/esp_lcd_jd9853, 1.83" 240x284 BOE panel).
static const init_t init_seq_b[] = {
    {0xDF, 2, 0, {0x98, 0x53}},
    {0xDE, 1, 0, {0x00}},
    {0xB2, 1, 0, {0x25}},
    {0xB7, 4, 0, {0x00, 0x21, 0x00, 0x49}},
    {0xBB, 6, 0, {0x1F, 0x9A, 0x55, 0x73, 0x63, 0xF0}},
    {0xC0, 2, 0, {0x22, 0x22}},
    {0xC1, 1, 0, {0x12}},
    {0xC3, 8, 0, {0x7D, 0x07, 0x14, 0x06, 0xC8, 0x6A, 0x6C, 0x77}},
    {0xC4, 12, 0, {0x00, 0x00, 0xA0, 0x6F, 0x1E, 0x1A, 0x16, 0x79, 0x1E, 0x1A, 0x16, 0x82}},
    {0xC8, 32, 0, {0x3F, 0x2C, 0x26, 0x20, 0x25, 0x26, 0x21, 0x21, 0x1F, 0x1F, 0x1F, 0x13, 0x11, 0x0B, 0x04, 0x00,
                   0x3F, 0x2C, 0x26, 0x20, 0x25, 0x27, 0x21, 0x21, 0x1F, 0x1F, 0x1F, 0x13, 0x11, 0x0B, 0x04, 0x00}},
    {0xD0, 5, 0, {0x04, 0x06, 0x62, 0x0F, 0x00}},
    {0xD7, 2, 0, {0x00, 0x30}},
    {0xE6, 1, 0, {0x14}},
    {0xDE, 1, 0, {0x01}},
    {0xB7, 5, 0, {0x03, 0x13, 0xEF, 0x35, 0x35}},
    {0xC1, 3, 0, {0x14, 0x15, 0xC0}},
    {0xC2, 3, 0, {0x06, 0x3A, 0xC7}},
    {0xC4, 2, 0, {0x72, 0x12}},
    {0xBE, 1, 0, {0x00}},
    {0xDE, 1, 0, {0x00}},
    {0x35, 1, 0, {0x00}},
    {0x3A, 1, 0, {0x05}},
    {0x11, 0, 120, {0}},
};
// Minimal: rely on the panel's OTP defaults. This is what works on the Estardyn 2.01" module.
static const init_t init_seq_c[] = {
    {0x11, 0, 120, {0}},
    {0x3A, 1, 0, {0x05}},
};
static int init_variant = 2;   // minimal: the vendor tables stop this panel accepting pixels
static int spi_mode;

static uint16_t lb[2][3 * TFT_W];   // double line buffers (byte-swapped RGB565)
static int lbi;

static void __not_in_flash_func(fill_black)(void) {
    set_window(0, 0, TFT_W - 1, TFT_H - 1);
    memset(lb[0], 0, sizeof lb[0]);
    for (int y = 0; y < TFT_H; y += 3) {
        int rows = TFT_H - y < 3 ? TFT_H - y : 3;
        dma_send(lb[0], (uint32_t)rows * TFT_W * 2);
    }
    bus_wait();
}

static void __not_in_flash_func(panel_init)(void) {
    gpio_put(PIN_TFT_CS, 0);
    gpio_put(PIN_TFT_RST, 1); busy_wait_ms(5);
    gpio_put(PIN_TFT_RST, 0); busy_wait_ms(10);
    gpio_put(PIN_TFT_RST, 1); busy_wait_ms(120);
    cmd(0x01, NULL, 0); busy_wait_ms(150);           // software reset
    const init_t *seq = init_seq;
    unsigned n = sizeof init_seq / sizeof init_seq[0];
    if (init_variant == 1) { seq = init_seq_b; n = sizeof init_seq_b / sizeof init_seq_b[0]; }
    if (init_variant == 2) { seq = init_seq_c; n = sizeof init_seq_c / sizeof init_seq_c[0]; }
    for (unsigned i = 0; i < n; i++) {
        cmd(seq[i].cmd, seq[i].d, seq[i].n);
        if (seq[i].delay_ms) busy_wait_ms(seq[i].delay_ms);
    }
    send_orientation();
    fill_black();
    cmd(0x29, NULL, 0);                          // display on
    busy_wait_ms(20);
    bus_wait();
    gpio_put(PIN_TFT_CS, 1);
}

static void bl_apply(void) {
    pwm_set_gpio_level(PIN_TFT_BL, cur_bl);
}

bool display_init(bool force_safe_speed) {
    gpio_init(PIN_TFT_DC); gpio_set_dir(PIN_TFT_DC, GPIO_OUT); gpio_put(PIN_TFT_DC, 1);
    gpio_init(PIN_TFT_CS); gpio_set_dir(PIN_TFT_CS, GPIO_OUT); gpio_put(PIN_TFT_CS, 1);
    gpio_init(PIN_TFT_RST); gpio_set_dir(PIN_TFT_RST, GPIO_OUT); gpio_put(PIN_TFT_RST, 1);
    // backlight off until the panel holds a black frame
    gpio_set_function(PIN_TFT_BL, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(PIN_TFT_BL);
    pwm_config pc = pwm_get_default_config();
    pwm_config_set_wrap(&pc, 255);
    pwm_config_set_clkdiv(&pc, (float)clock_get_hz(clk_sys) / (256.0f * 25000.0f));
    pwm_init(slice, &pc, true);
    pwm_set_gpio_level(PIN_TFT_BL, 0);

    spi_hz = spi_init(SPI, force_safe_speed ? SPI_SAFE_HZ : SPI_FAST_HZ);
    spi_set_format(SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_TFT_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_TFT_MOSI, GPIO_FUNC_SPI);
    gpio_set_drive_strength(PIN_TFT_SCK, GPIO_DRIVE_STRENGTH_8MA);
    gpio_set_drive_strength(PIN_TFT_MOSI, GPIO_DRIVE_STRENGTH_8MA);
    gpio_set_slew_rate(PIN_TFT_SCK, GPIO_SLEW_RATE_FAST);
    gpio_set_slew_rate(PIN_TFT_MOSI, GPIO_SLEW_RATE_FAST);

    dma_ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config((uint)dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, spi_get_dreq(SPI, true));
    dma_channel_configure((uint)dma_ch, &c, &spi_get_hw(SPI)->dr, lb[0], 0, false);

    panel_init();
    present = true;
    bl_apply();
    return true;
}

bool display_present(void) { return present; }
uint32_t display_spi_hz(void) { return spi_hz; }
uint32_t display_error_count(void) { return err_count; }
uint32_t display_frames_sent(void) { return frames_sent; }
uint32_t display_last_frame_us(void) { return last_frame_us; }

// ---- colour tables ----
#define SW(x) ((uint16_t)__builtin_bswap16(x))
#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
static uint32_t pair_lut[256];        // canvas byte (2 pixels) -> 2 swapped RGB565
static uint16_t gb_lut[64];           // native RGB565 by (p & 0x33) | palette bits
static uint16_t pm_lut[4];
static uint16_t nes_lut[64];          // byte-swapped RGB565 by NES colour index

// 2C02 palette (RGB)
static const uint8_t nes_rgb[64][3] = {
    {84, 84, 84}, {0, 30, 116}, {8, 16, 144}, {48, 0, 136}, {68, 0, 100}, {92, 0, 48}, {84, 4, 0}, {60, 24, 0},
    {32, 42, 0}, {8, 58, 0}, {0, 64, 0}, {0, 60, 0}, {0, 50, 60}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0},
    {152, 150, 152}, {8, 76, 196}, {48, 50, 236}, {92, 30, 228}, {136, 20, 176}, {160, 20, 100}, {152, 34, 32}, {120, 60, 0},
    {84, 90, 0}, {40, 114, 0}, {8, 124, 0}, {0, 118, 40}, {0, 102, 120}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0},
    {236, 238, 236}, {76, 154, 236}, {120, 124, 236}, {176, 98, 236}, {228, 84, 236}, {236, 88, 180}, {236, 106, 100}, {212, 136, 32},
    {160, 170, 0}, {116, 196, 0}, {76, 208, 32}, {56, 204, 108}, {56, 180, 204}, {60, 60, 60}, {0, 0, 0}, {0, 0, 0},
    {236, 238, 236}, {168, 204, 236}, {188, 188, 236}, {212, 178, 236}, {236, 174, 236}, {236, 174, 212}, {236, 180, 176}, {228, 196, 144},
    {204, 210, 120}, {180, 222, 120}, {168, 226, 144}, {152, 226, 180}, {160, 214, 228}, {160, 162, 160}, {0, 0, 0}, {0, 0, 0},
};

static void build_luts(void) {
    for (int b = 0; b < 256; b++)
        pair_lut[b] = (uint32_t)SW(canvas_pal[b & 15]) | ((uint32_t)SW(canvas_pal[b >> 4]) << 16);
    // soft green DMG-style palette, light -> dark
    static const uint16_t dmg[4] = {RGB(224, 248, 208), RGB(136, 192, 112), RGB(52, 104, 86), RGB(8, 24, 32)};
    for (int i = 0; i < 64; i++) gb_lut[i] = dmg[i & 3];
    static const uint16_t pm[4] = {RGB(196, 208, 180), RGB(140, 152, 128), RGB(84, 94, 80), RGB(24, 30, 28)};
    for (int i = 0; i < 4; i++) pm_lut[i] = pm[i];
    for (int i = 0; i < 64; i++) nes_lut[i] = SW(RGB(nes_rgb[i][0], nes_rgb[i][1], nes_rgb[i][2]));
}

static inline uint16_t avg565(uint16_t a, uint16_t b) {
    return (uint16_t)((a & b) + (((a ^ b) & 0xF7DE) >> 1));
}

// ---- frame senders (core 1) ----
static int last_layout = -1;
#define LAYOUT_CANVAS 100

static void __not_in_flash_func(send_canvas)(void) {
    set_window(0, 0, TFT_W - 1, TFT_H - 1);
    for (int y = 0; y < TFT_H; y += 2) {
        uint32_t *o = (uint32_t *)lb[lbi];
        for (int r = 0; r < 2; r++) {
            const uint8_t *src = canvas[y + r];
            for (int i = 0; i < TFT_W / 2; i++) *o++ = pair_lut[src[i]];
        }
        dma_send(lb[lbi], 2 * TFT_W * 2);
        lbi ^= 1;
    }
    bus_wait();
}

static void __not_in_flash_func(send_gb)(int fbi, int mode) {
    uint8_t (*fb)[GB_W] = gb_fb[fbi];
    const bool cgb = gb_cgb_active;
#define LUT(y) (cgb ? gb_cgb_pal[fbi][y] : gb_lut)
    if (mode == MODE_1X) {
        int x0 = (TFT_W - GB_W) / 2, y0 = (TFT_H - GB_H) / 2;
        set_window(x0, y0, x0 + GB_W - 1, y0 + GB_H - 1);
        for (int y = 0; y < GB_H; y += 3) {
            uint16_t *o = lb[lbi];
            for (int r = 0; r < 3; r++) {
                const uint16_t *lut = LUT(y + r);
                for (int x = 0; x < GB_W; x++) *o++ = SW(lut[fb[y + r][x] & 0x3F]);
            }
            dma_send(lb[lbi], 3 * GB_W * 2);
            lbi ^= 1;
        }
        bus_wait();
        return;
    }
    // 1.5x: 160x144 -> 240x216, each 2x2 block becomes 3x3
    int x0 = (TFT_W - 240) / 2, y0 = (TFT_H - 216) / 2;
    set_window(x0, y0, x0 + 239, y0 + 215);
    bool smooth = mode == MODE_FIT;
    for (int r = 0; r < GB_H / 2; r++) {
        const uint8_t *a = fb[2 * r], *b = fb[2 * r + 1];
        const uint16_t *la = LUT(2 * r), *lb2 = LUT(2 * r + 1);
        uint16_t *o0 = lb[lbi], *o1 = o0 + 240, *o2 = o1 + 240;
        for (int c = 0; c < GB_W / 2; c++) {
            uint16_t c00 = la[a[2 * c] & 0x3F], c01 = la[a[2 * c + 1] & 0x3F];
            uint16_t c10 = lb2[b[2 * c] & 0x3F], c11 = lb2[b[2 * c + 1] & 0x3F];
            if (smooth) {
                uint16_t m0 = avg565(c00, c01), m2 = avg565(c10, c11);
                o0[0] = SW(c00); o0[1] = SW(m0); o0[2] = SW(c01);
                o2[0] = SW(c10); o2[1] = SW(m2); o2[2] = SW(c11);
                o1[0] = SW(avg565(c00, c10)); o1[1] = SW(avg565(m0, m2)); o1[2] = SW(avg565(c01, c11));
            } else {
                o0[0] = o0[1] = o1[0] = o1[1] = SW(c00);
                o0[2] = o1[2] = SW(c01);
                o2[0] = o2[1] = SW(c10); o2[2] = SW(c11);
            }
            o0 += 3; o1 += 3; o2 += 3;
        }
        dma_send(lb[lbi], 3 * 240 * 2);
        lbi ^= 1;
    }
    bus_wait();
#undef LUT
}

#if TFT_LANDSCAPE
#define PM_SCALE 3
#else
#define PM_SCALE 2
#endif
static void __not_in_flash_func(send_pm)(uint8_t (*fb)[GB_W]) {
    const int w = 96 * PM_SCALE, h = 64 * PM_SCALE;
    int x0 = (TFT_W - w) / 2, y0 = (TFT_H - h) / 2;
    set_window(x0, y0, x0 + w - 1, y0 + h - 1);
    for (int y = 0; y < 64; y++) {
        uint16_t *o = lb[lbi];
        const uint8_t *src = fb[y] + 16;
        for (int x = 0; x < 96; x++) {
            uint16_t v = SW(pm_lut[src[x] & 3]);
            for (int k = 0; k < PM_SCALE; k++) *o++ = v;
        }
        for (int k = 1; k < PM_SCALE; k++) memcpy(lb[lbi] + k * w, lb[lbi], (size_t)w * 2);
        dma_send(lb[lbi], (uint32_t)(w * PM_SCALE * 2));
        lbi ^= 1;
    }
    bus_wait();
}

// NES: 256x232 at 1:1, centred (20 px side borders, 4 px top/bottom)
static void __not_in_flash_func(send_nes)(int fbi) {
    int x0 = (TFT_W - NES_W) / 2, y0 = (TFT_H - NES_H) / 2;
    set_window(x0, y0, x0 + NES_W - 1, y0 + NES_H - 1);
    uint8_t (*fb)[NES_W] = nes_fb[fbi];
    for (int y = 0; y < NES_H; y += 2) {
        uint16_t *o = lb[lbi];
        for (int r = 0; r < 2; r++) {
            const uint8_t *src = fb[y + r];
            for (int x = 0; x < NES_W; x++) *o++ = nes_lut[src[x] & 63];
        }
        dma_send(lb[lbi], 2 * NES_W * 2);
        lbi ^= 1;
    }
    bus_wait();
}

// ---- status overlay in the black borders around the game picture ----
// Tiny 3x5 font: digits, %, U, S, B. Drawn after a frame, only when the text changed or the
// borders were cleared.
static char ovl_text[8];
static volatile bool ovl_dirty;
static const char ovl_chars[] = "0123456789%USBCHG";
static const uint8_t ovl_font[][5] = {
    {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
    {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 2, 2, 2}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
    {5, 1, 2, 4, 5}, {5, 5, 5, 5, 7}, {7, 4, 7, 1, 7}, {6, 5, 6, 5, 6},
    {7, 4, 4, 4, 7}, {5, 5, 7, 5, 5}, {7, 4, 5, 5, 7},
};

void display_set_overlay(const char *s) {
    if (strncmp(s, ovl_text, sizeof ovl_text) == 0) return;
    char t[8];
    strncpy(t, s, sizeof t - 1);
    t[7] = 0;
    display_wait_idle();
    memcpy(ovl_text, t, sizeof t);
    ovl_dirty = true;
}

// Content size of each game layout, to find the borders.
static void layout_size(int layout, int *w, int *h) {
    switch (layout) {
    case MODE_NES: *w = NES_W; *h = NES_H; break;
    case MODE_PM: *w = 96 * PM_SCALE; *h = 64 * PM_SCALE; break;
    case MODE_1X: *w = GB_W; *h = GB_H; break;
    default: *w = 240; *h = 216; break;
    }
}

static void __not_in_flash_func(send_overlay)(int layout) {
    int n = (int)strlen(ovl_text);
    if (!n) return;
    int cw, ch;
    layout_size(layout, &cw, &ch);
    int side = (TFT_W - cw) / 2, top = (TFT_H - ch) / 2;
    // vertical stack in the right border if it's wide enough, else a row in the top border
    bool vert = side >= 12;
    int sc = vert ? (side >= 16 ? 3 : 2) : (top >= 17 ? 3 : 2);
    int gw = 3 * sc, gh = 5 * sc, gap = sc;
    int w, h, x0, y0;
    if (vert) {
        w = gw; h = n * (gh + gap) - gap;
        x0 = TFT_W - side + (side - w) / 2; y0 = (TFT_H - h) / 2;   // mid-height: clear of the rounded corners
    } else {
        if (top < 7) return;
        w = n * (gw + gap) - gap; h = gh;
        x0 = TFT_W - w - 40; y0 = (top - h) / 2;                      // in from the rounded corner
    }
    if (w * h > 3 * TFT_W) return;
    uint16_t *o = lb[lbi];
    const uint16_t fg = SW(0x8410);          // mid grey: readable, not distracting
    for (int i = 0; i < w * h; i++) o[i] = 0;
    for (int k = 0; k < n; k++) {
        const char *p = strchr(ovl_chars, ovl_text[k]);
        if (!p) continue;
        const uint8_t *g = ovl_font[p - ovl_chars];
        int bx = vert ? 0 : k * (gw + gap), by = vert ? k * (gh + gap) : 0;
        for (int r = 0; r < gh; r++)
            for (int c = 0; c < gw; c++)
                if (g[r / sc] & (4 >> (c / sc))) o[(by + r) * w + bx + c] = fg;
    }
    set_window(x0, y0, x0 + w - 1, y0 + h - 1);
    dma_send(o, (uint32_t)(w * h * 2));
    lbi ^= 1;
    bus_wait();
}

// ---- core 1 job loop ----
enum { JOB_CANVAS = 1, JOB_GAME, JOB_SLEEP, JOB_WAKE, JOB_ORIENT, JOB_INIT };
static volatile bool job_busy;
static volatile int job_type;
static int job_fb;
static game_view_t job_view;
static volatile bool core1_running;

static void __not_in_flash_func(do_job)(void) {
    uint64_t t0 = time_us_64();
    gpio_put(PIN_TFT_CS, 0);
    switch (job_type) {
    case JOB_CANVAS:
        send_canvas();
        last_layout = LAYOUT_CANVAS;
        frames_sent++;
        break;
    case JOB_GAME: {
        int layout = job_view.mode;
        if (layout != last_layout) { fill_black(); last_layout = layout; ovl_dirty = true; }
        if (layout == MODE_PM) send_pm(gb_fb[job_fb]);
        else if (layout == MODE_NES) send_nes(job_fb);
        else send_gb(job_fb, layout);
        if (ovl_dirty) { ovl_dirty = false; send_overlay(layout); }
        frames_sent++;
        break;
    }
    case JOB_SLEEP:
        cmd(0x28, NULL, 0);
        cmd(0x10, NULL, 0);
        bus_wait();
        break;
    case JOB_WAKE:
        cmd(0x11, NULL, 0);
        busy_wait_ms(120);
        cmd(0x29, NULL, 0);
        bus_wait();
        last_layout = -1;
        break;
    case JOB_INIT:
        gpio_put(PIN_TFT_CS, 1);
        panel_init();
        gpio_put(PIN_TFT_CS, 0);
        last_layout = -1;
        break;
    case JOB_ORIENT:
        send_orientation();
        fill_black();
        last_layout = -1;
        break;
    }
    bus_wait();
    gpio_put(PIN_TFT_CS, 1);
    last_frame_us = (uint32_t)(time_us_64() - t0);
}

void display_core1_main(void) {
    multicore_lockout_victim_init();
    build_luts();
    core1_running = true;
    __sev();
    for (;;) {
        while (!job_busy) __wfe();
        __dmb();
        if (present) do_job();
        __dmb();
        job_busy = false;
        __sev();
    }
}

bool display_busy(void) { return job_busy; }
bool display_core1_ready(void) { return core1_running; }
void display_wait_idle(void) { while (job_busy) __wfe(); }

static void submit(int type) {
    __dmb();
    job_type = type;
    __dmb();
    job_busy = true;
    __sev();
}

void display_show_canvas(void) {
    display_wait_idle();
    submit(JOB_CANVAS);
}

bool display_try_game(int fb_index, const game_view_t *view) {
    if (job_busy) return false;
    job_fb = fb_index;
    job_view = *view;
    submit(JOB_GAME);
    return true;
}

void display_set_brightness(uint8_t value) {
    cur_bl = value;
    bl_apply();
}

void display_reconfigure(void) {
    display_wait_idle();
    submit(JOB_ORIENT);
    display_wait_idle();
}

void display_power_down(void) {
    display_wait_idle();
    pwm_set_gpio_level(PIN_TFT_BL, 0);
    submit(JOB_SLEEP);
    display_wait_idle();
}

void display_power_up(void) {
    display_wait_idle();
    submit(JOB_WAKE);
    display_wait_idle();
    bl_apply();
}

void display_set_spi_ex(uint32_t hz, int mode, int variant) {
    display_wait_idle();
    spi_mode = mode;
    init_variant = variant;
    spi_set_format(SPI, 8, mode == 3 ? SPI_CPOL_1 : SPI_CPOL_0, mode == 3 ? SPI_CPHA_1 : SPI_CPHA_0, SPI_MSB_FIRST);
    spi_hz = spi_set_baudrate(SPI, hz);
    submit(JOB_INIT);
    display_wait_idle();
}

// ---- bit-banged probe: tries the panel with SCK/MOSI and DC/CS possibly swapped ----
static uint bb_sck, bb_mosi, bb_dc, bb_cs;
static void bb_byte(uint8_t b) {
    for (int i = 7; i >= 0; i--) {
        gpio_put(bb_mosi, (b >> i) & 1);
        busy_wait_at_least_cycles(8);
        gpio_put(bb_sck, 1);
        busy_wait_at_least_cycles(8);
        gpio_put(bb_sck, 0);
    }
}
static void bb_cmd(uint8_t c, const uint8_t *d, int n) {
    gpio_put(bb_dc, 0); bb_byte(c);
    gpio_put(bb_dc, 1);
    for (int i = 0; i < n; i++) bb_byte(d[i]);
}
void display_bitbang_probe(int sck, int mosi, int dc, int cs, int variant) {
    display_wait_idle();
    bb_sck = (uint)sck; bb_mosi = (uint)mosi; bb_dc = (uint)dc; bb_cs = (uint)cs;
    const uint pins[4] = {bb_sck, bb_mosi, bb_dc, bb_cs};
    for (int i = 0; i < 4; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_OUT); gpio_put(pins[i], 0); }
    gpio_put(bb_cs, 1); gpio_put(bb_dc, 1);
    gpio_init(PIN_TFT_RST); gpio_set_dir(PIN_TFT_RST, GPIO_OUT);
    gpio_put(PIN_TFT_RST, 1); sleep_ms(5);
    gpio_put(PIN_TFT_RST, 0); sleep_ms(10);
    gpio_put(PIN_TFT_RST, 1); sleep_ms(120);
    gpio_put(bb_cs, 0);
    bb_cmd(0x01, NULL, 0); sleep_ms(150);
    const init_t *seq = variant == 1 ? init_seq_b : variant == 2 ? init_seq_c : init_seq;
    unsigned n = variant == 1 ? sizeof init_seq_b / sizeof init_seq_b[0]
               : variant == 2 ? sizeof init_seq_c / sizeof init_seq_c[0] : sizeof init_seq / sizeof init_seq[0];
    for (unsigned i = 0; i < n; i++) {
        bb_cmd(seq[i].cmd, seq[i].d, seq[i].n);
        if (seq[i].delay_ms) sleep_ms(seq[i].delay_ms);
    }
    uint8_t m = 0x00; bb_cmd(0x36, &m, 1);
    bb_cmd(0x21, NULL, 0);
    bb_cmd(0x29, NULL, 0);
    sleep_ms(20);
    // fill: top half red, bottom half green (native 240x320 RAM, portrait)
    uint8_t ca[4] = {0, 0, 0, 239}, ra[4] = {0, 0, 0x01, 0x3F};
    bb_cmd(0x2A, ca, 4); bb_cmd(0x2B, ra, 4); bb_cmd(0x2C, NULL, 0);
    for (int y = 0; y < 320; y++)
        for (int x = 0; x < 240; x++) {
            uint16_t c = y < 160 ? 0xF800 : 0x07E0;
            bb_byte((uint8_t)(c >> 8)); bb_byte((uint8_t)c);
        }
    gpio_put(bb_cs, 1);
}

void display_set_spi(uint32_t hz) { display_set_spi_ex(hz, spi_mode, init_variant); }

void display_test_pattern(void) {
    display_wait_idle();
    gfx_clear(C_BLACK);
    static const uint8_t bars[8] = {C_WHITE, C_YELLOW, C_CYAN, C_GREEN, C_PURPLE, C_RED, C_BLUE, C_BLACK};
    for (int i = 0; i < 8; i++) gfx_fill_rect(40 + i * (TFT_W - 80) / 8, 90, (TFT_W - 80) / 8, 60, bars[i]);
    gfx_rect(0, 0, TFT_W, TFT_H, C_WHITE);
    gfx_fill_rect(0, 0, 24, 24, C_RED);
    gfx_fill_rect(TFT_W - 24, 0, 24, 24, C_GREEN);
    gfx_fill_rect(0, TFT_H - 24, 24, 24, C_BLUE);
    gfx_fill_rect(TFT_W - 24, TFT_H - 24, 24, 24, C_YELLOW);
    gfx_text_center(TFT_W / 2, 30, "TOP", C_WHITE, 3);
    gfx_text_center(TFT_W / 2, 170, "red  TL   green TR", C_GREY, 1);
    gfx_text_center(TFT_W / 2, 182, "blue BL  yellow BR", C_GREY, 1);
    display_show_canvas();
    display_wait_idle();
}
