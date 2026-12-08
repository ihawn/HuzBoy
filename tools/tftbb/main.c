// Slow bit-banged JD9853 test (~50 kHz SPI, mode 0): rules out the SPI block and signal integrity.
// Resets and inits ONCE, then fills the whole screen red, green, blue, white in turn (~6 s each).
#include <stdio.h>
#include "pico/stdlib.h"

#define SCK 2
#define MOSI 3
#define DC 7
#define CS 8
#define RST 6
#define HALF_US 10

static void out(uint8_t b) {
    for (int i = 7; i >= 0; i--) {
        gpio_put(MOSI, (b >> i) & 1);
        busy_wait_us_32(HALF_US);
        gpio_put(SCK, 1);
        busy_wait_us_32(HALF_US);
        gpio_put(SCK, 0);
    }
}
static void cmd(uint8_t c, const uint8_t *d, int n) {
    gpio_put(CS, 0);
    gpio_put(DC, 0); busy_wait_us_32(HALF_US);
    out(c);
    gpio_put(DC, 1); busy_wait_us_32(HALF_US);
    for (int i = 0; i < n; i++) out(d[i]);
    gpio_put(CS, 1); busy_wait_us_32(HALF_US);
}

int main(void) {
    stdio_init_all();
    const uint pins[] = {SCK, MOSI, DC, CS, RST};
    for (int i = 0; i < 5; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_OUT); }
    gpio_put(SCK, 0); gpio_put(CS, 1); gpio_put(DC, 1); gpio_put(RST, 1);
    gpio_init(PICO_DEFAULT_LED_PIN); gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    sleep_ms(2000);
    printf("tftbb: reset\n");
    gpio_put(RST, 0); sleep_ms(20); gpio_put(RST, 1); sleep_ms(150);
    cmd(0x01, NULL, 0); sleep_ms(150);
    cmd(0x11, NULL, 0); sleep_ms(150);
    uint8_t v = 0x05; cmd(0x3A, &v, 1);
    v = 0x08; cmd(0x36, &v, 1);
    cmd(0x20, NULL, 0);
    cmd(0x29, NULL, 0); sleep_ms(50);
    printf("tftbb: init done\n");
    static const uint16_t cols[4] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    static const char *names[4] = {"red", "green", "blue", "white"};
    for (int k = 0;; k++) {
        gpio_put(PICO_DEFAULT_LED_PIN, k & 1);
        uint16_t c = cols[k % 4];
        uint8_t ca[4] = {0, 0, 0, 239}, ra[4] = {0, 0, 0x01, 0x27};
        cmd(0x2A, ca, 4); cmd(0x2B, ra, 4);
        printf("tftbb: filling %s\n", names[k % 4]);
        gpio_put(CS, 0);
        gpio_put(DC, 0); busy_wait_us_32(HALF_US); out(0x2C); gpio_put(DC, 1);
        for (int i = 0; i < 240 * 296; i++) { out((uint8_t)(c >> 8)); out((uint8_t)c); }
        gpio_put(CS, 1);
        printf("tftbb: %s done\n", names[k % 4]);
        sleep_ms(1500);
    }
}
