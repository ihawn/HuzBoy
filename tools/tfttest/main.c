// Standalone JD9853 screen test for any Pico (RP2040 or RP2350). Same wiring as PicoBoy:
// GP2 SCL, GP3 SDA, GP7 DC, GP8 CS, GP6 RES (BL optional). Loops forever: reset, init,
// fill red / green / blue with a white box in the middle. Onboard LED blinks each cycle.
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/spi.h"

#define SCK 2
#define MOSI 3
#define DC 7
#define CS 8
#define RST 6

typedef struct { uint8_t cmd, n; uint16_t delay_ms; uint8_t d[32]; } init_t;
static const init_t init_seq[] = {
    {0x11, 0, 120, {0}},
    {0x3A, 1, 0, {0x05}},
    {0x36, 1, 0, {0x08}},
    {0x20, 0, 0, {0}},
    {0x29, 0, 20, {0}},
};

static void cmd(uint8_t c, const uint8_t *d, int n) {
    gpio_put(CS, 1); busy_wait_us_32(1); gpio_put(CS, 0);
    gpio_put(DC, 0);
    spi_write_blocking(spi0, &c, 1);
    gpio_put(DC, 1);
    if (n) spi_write_blocking(spi0, d, (size_t)n);
}

int main(void) {
    stdio_init_all();
    gpio_init(PICO_DEFAULT_LED_PIN); gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    gpio_init(DC); gpio_set_dir(DC, GPIO_OUT);
    gpio_init(CS); gpio_set_dir(CS, GPIO_OUT); gpio_put(CS, 1);
    gpio_init(RST); gpio_set_dir(RST, GPIO_OUT); gpio_put(RST, 1);
    // BL not wired
    spi_init(spi0, 1 * 1000 * 1000);
    gpio_set_function(SCK, GPIO_FUNC_SPI);
    gpio_set_function(MOSI, GPIO_FUNC_SPI);
    // Long hand-wired runs: soften edges so SCK ringing can't double-clock the panel.
    static const uint pins[] = {SCK, MOSI, DC, CS, RST};
    for (unsigned i = 0; i < 5; i++) {
        gpio_set_slew_rate(pins[i], GPIO_SLEW_RATE_SLOW);
        gpio_set_drive_strength(pins[i], GPIO_DRIVE_STRENGTH_2MA);
    }
    static const uint16_t cols[3] = {0xF800, 0x07E0, 0x001F};
    static uint8_t line[240 * 2];
    for (int k = 0;; k++) {
        gpio_put(PICO_DEFAULT_LED_PIN, k & 1);
        gpio_put(RST, 0); sleep_ms(10);
        gpio_put(RST, 1); sleep_ms(120);
        gpio_put(CS, 0);
        cmd(0x01, NULL, 0); sleep_ms(150);
        for (unsigned i = 0; i < sizeof init_seq / sizeof init_seq[0]; i++) {
            cmd(init_seq[i].cmd, init_seq[i].d, init_seq[i].n);
            if (init_seq[i].delay_ms) sleep_ms(init_seq[i].delay_ms);
        }
        uint8_t ca[4] = {0, 0, 0, 239}, ra[4] = {0, 0, 0x01, 0x27};
        cmd(0x2A, ca, 4); cmd(0x2B, ra, 4); cmd(0x2C, NULL, 0);
        uint16_t c = cols[k % 3];
        for (int y = 0; y < 296; y++) {
            for (int x = 0; x < 240; x++) {
                uint16_t v = y < 74 ? 0xF800 : y < 148 ? 0x07E0 : y < 222 ? 0x001F : 0xFFFF;
                (void)c;
                line[2 * x] = (uint8_t)(v >> 8); line[2 * x + 1] = (uint8_t)v;
            }
            spi_write_blocking(spi0, line, sizeof line);
        }
        gpio_put(CS, 1);
        printf("cycle %d colour %d\n", k, k % 3);
        sleep_ms(500);
    }
}
