// Brute-force wiring/protocol scan: RES fixed on GP6; SCK/MOSI/DC/CS permuted over GP2..GP5;
// 4-wire (DC pin) and 3-wire 9-bit. Each attempt: reset, sleep-out, display-on, fill a wide band.
#include <stdio.h>
#include "pico/stdlib.h"
#define RST 6
static uint SCK, MOSI, DC, CS;
static int three;
static inline void dly(void) { busy_wait_us_32(1); }
static void bit(int b) { gpio_put(MOSI, b); dly(); gpio_put(SCK, 1); dly(); gpio_put(SCK, 0); }
static void byte(int dcbit, uint8_t b) {
    if (three) bit(dcbit);
    else gpio_put(DC, dcbit);
    for (int i = 7; i >= 0; i--) bit((b >> i) & 1);
}
static void wr(uint8_t c, const uint8_t *d, int n) {
    gpio_put(CS, 0); byte(0, c);
    for (int i = 0; i < n; i++) byte(1, d[i]);
    gpio_put(CS, 1); dly();
}
int main(void) {
    stdio_init_all();
    sleep_ms(2000);
    static const uint8_t perm[24][4] = {
        {2,3,4,5},{2,3,5,4},{2,4,3,5},{2,4,5,3},{2,5,3,4},{2,5,4,3},
        {3,2,4,5},{3,2,5,4},{3,4,2,5},{3,4,5,2},{3,5,2,4},{3,5,4,2},
        {4,2,3,5},{4,2,5,3},{4,3,2,5},{4,3,5,2},{4,5,2,3},{4,5,3,2},
        {5,2,3,4},{5,2,4,3},{5,3,2,4},{5,3,4,2},{5,4,2,3},{5,4,3,2}};
    gpio_init(RST); gpio_set_dir(RST, GPIO_OUT); gpio_put(RST, 1);
    gpio_init(PICO_DEFAULT_LED_PIN); gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    for (int round = 0;; round++) {
        for (int ci = 0; ci < 3; ci++) { int a = 0;
            three = a >= 24;
            const uint8_t *p = perm[a % 24];
            SCK = p[0]; MOSI = p[1]; DC = p[2]; CS = p[3];
            for (uint g = 2; g <= 5; g++) { gpio_init(g); gpio_set_dir(g, GPIO_OUT); gpio_put(g, 0); }
            gpio_put(CS, 1);
            gpio_put(PICO_DEFAULT_LED_PIN, a & 1);
            printf("attempt %d: %s sck GP%u mosi GP%u dc GP%u cs GP%u  t=%lu ms\n", a + 1, three ? "3-wire" : "4-wire",
                   SCK, MOSI, DC, CS, (unsigned long)to_ms_since_boot(get_absolute_time()));
            gpio_put(RST, 0); sleep_ms(10); gpio_put(RST, 1); sleep_ms(120);
            wr(0x01, NULL, 0); sleep_ms(120);
            wr(0x11, NULL, 0); sleep_ms(120);
            uint8_t v = 0x05; wr(0x3A, &v, 1);
            v = 0x00; wr(0x36, &v, 1);
            wr(0x21, NULL, 0);
            wr(0x29, NULL, 0);
            uint8_t ca[4] = {0, 0, 0, 239}, ra[4] = {0, 0, 0x01, 0x27};
            wr(0x2A, ca, 4); wr(0x2B, ra, 4);
            gpio_put(CS, 0); byte(0, 0x2C);
            static const uint16_t cl[3] = {0xF800, 0x07E0, 0x001F};
            for (int i = 0; i < 240 * 296; i++) { byte(1, cl[ci] >> 8); byte(1, cl[ci] & 0xFF); }
            gpio_put(CS, 1);
            sleep_ms(2000);
        }
    }
}
