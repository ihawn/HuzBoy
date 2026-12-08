// JD9853 read-back diagnostic (bit-banged, any Pico). Reads display ID / status over SDA
// (3-wire read: SDA turns around after the command). Prints results over USB serial.
#include <stdio.h>
#include "pico/stdlib.h"

#define SCK 2
#define SDA 3
#define DC 4
#define CS 5
#define RST 6

static void dly(void) { busy_wait_us_32(2); }
static void wbyte(uint8_t b) {
    gpio_set_dir(SDA, GPIO_OUT);
    for (int i = 7; i >= 0; i--) {
        gpio_put(SDA, (b >> i) & 1); dly();
        gpio_put(SCK, 1); dly();
        gpio_put(SCK, 0);
    }
}
static uint32_t rbits(int n) {
    gpio_set_dir(SDA, GPIO_IN);
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        gpio_put(SCK, 1); dly();
        v = (v << 1) | gpio_get(SDA);
        gpio_put(SCK, 0); dly();
    }
    return v;
}
static void w9(int dcbit, uint8_t b) {
    gpio_set_dir(SDA, GPIO_OUT);
    gpio_put(SDA, dcbit); dly(); gpio_put(SCK, 1); dly(); gpio_put(SCK, 0);
    for (int i = 7; i >= 0; i--) {
        gpio_put(SDA, (b >> i) & 1); dly();
        gpio_put(SCK, 1); dly();
        gpio_put(SCK, 0);
    }
}
static uint32_t rd9(uint8_t c, int bits) {
    gpio_put(CS, 0); w9(0, c);
    uint32_t v = rbits(bits);
    gpio_put(CS, 1); dly();
    return v;
}
static void wr9(uint8_t c, const uint8_t *d, int n) {
    gpio_put(CS, 0); w9(0, c);
    for (int i = 0; i < n; i++) w9(1, d[i]);
    gpio_put(CS, 1); dly();
}
static void cmd(uint8_t c) { gpio_put(DC, 0); wbyte(c); gpio_put(DC, 1); }
static uint32_t rd(uint8_t c, int bits) {
    gpio_put(CS, 0); cmd(c);
    uint32_t v = rbits(bits);
    gpio_put(CS, 1); dly();
    return v;
}
static void wr(uint8_t c, const uint8_t *d, int n) {
    gpio_put(CS, 0); cmd(c);
    for (int i = 0; i < n; i++) wbyte(d[i]);
    gpio_put(CS, 1); dly();
}

int main(void) {
    stdio_init_all();
    gpio_init(PICO_DEFAULT_LED_PIN); gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    const uint pins[5] = {SCK, SDA, DC, CS, RST};
    for (int i = 0; i < 5; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_OUT); gpio_put(pins[i], 1); }
    gpio_put(SCK, 0);
    gpio_pull_down(SDA);
    sleep_ms(1500);
    for (int r = 0; r < 3; r++) {
        // each line as input with pull-down: reads 1 only if the module pulls it up (= wire connected)
        const char *nm[5] = {"SCL", "SDA", "DC", "CS", "RES"};
        for (int i = 0; i < 5; i++) { gpio_set_dir(pins[i], GPIO_IN); gpio_pull_down(pins[i]); }
        sleep_ms(20);
        printf("pulldown test:");
        for (int i = 0; i < 5; i++) printf(" %s=%d", nm[i], gpio_get(pins[i]));
        printf("\n");
        for (int i = 0; i < 5; i++) { gpio_pull_up(pins[i]); }
        sleep_ms(20);
        printf("pullup test:  ");
        for (int i = 0; i < 5; i++) printf(" %s=%d", nm[i], gpio_get(pins[i]));
        printf("\n");
        sleep_ms(500);
    }
    for (int i = 0; i < 5; i++) { gpio_disable_pulls(pins[i]); gpio_set_dir(pins[i], GPIO_OUT); gpio_put(pins[i], 1); }
    gpio_put(SCK, 0);
    gpio_pull_down(SDA);
    for (int k = 0;; k++) {
        gpio_put(PICO_DEFAULT_LED_PIN, k & 1);
        gpio_put(RST, 0); sleep_ms(10); gpio_put(RST, 1); sleep_ms(150);
        printf("--- cycle %d ---\n", k);
        printf("RDDID 04 (25 bits, 1 dummy): %07lx\n", (unsigned long)rd(0x04, 25));
        printf("RDID1 DA: %02lx  RDID2 DB: %02lx  RDID3 DC: %02lx\n", (unsigned long)rd(0xDA, 8),
               (unsigned long)rd(0xDB, 8), (unsigned long)rd(0xDC, 8));
        printf("RDDPM 0A before: %02lx\n", (unsigned long)rd(0x0A, 8));
        wr(0x11, NULL, 0); sleep_ms(120);
        wr(0x29, NULL, 0); sleep_ms(20);
        printf("RDDPM 0A after sleep-out+on: %02lx (expect 9c)\n", (unsigned long)rd(0x0A, 8));
        // also try reads with a dummy clock (some controllers need it for 8-bit reads)
        printf("RDDPM 0A +dummy: %03lx\n", (unsigned long)rd(0x0A, 9));
        // 3-wire 9-bit mode
        gpio_put(RST, 0); sleep_ms(10); gpio_put(RST, 1); sleep_ms(150);
        printf("3W RDDID 04: %07lx  RDID1 DA: %03lx\n", (unsigned long)rd9(0x04, 25), (unsigned long)rd9(0xDA, 9));
        wr9(0x11, NULL, 0); sleep_ms(120);
        uint8_t px = 0x05; wr9(0x3A, &px, 1);
        wr9(0x21, NULL, 0);
        wr9(0x29, NULL, 0); sleep_ms(20);
        printf("3W RDDPM 0A after on: %03lx\n", (unsigned long)rd9(0x0A, 9));
        // fill magenta in 3-wire mode
        uint8_t ca[4] = {0, 0, 0, 239}, ra[4] = {0, 0, 0x01, 0x3F};
        wr9(0x2A, ca, 4); wr9(0x2B, ra, 4);
        gpio_put(CS, 0); w9(0, 0x2C);
        for (int i = 0; i < 240 * 320; i++) { w9(1, 0xF8); w9(1, 0x1F); }
        gpio_put(CS, 1);
        printf("3W fill magenta done\n");
        sleep_ms(3000);
    }
}
