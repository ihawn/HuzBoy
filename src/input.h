#pragma once
#include <stdint.h>
#include <stdbool.h>

// Bit layout matches Peanut-GB's JOYPAD_* (pressed = 1 here; Peanut uses active-low).
enum {
    BTN_A = 0x01, BTN_B = 0x02, BTN_SELECT = 0x04, BTN_START = 0x08,
    BTN_RIGHT = 0x10, BTN_LEFT = 0x20, BTN_UP = 0x40, BTN_DOWN = 0x80,
};
#define BTN_DPAD (BTN_RIGHT | BTN_LEFT | BTN_UP | BTN_DOWN)

void input_init(void);
uint8_t input_state(void);                 // debounced physical | injected
void input_inject(uint8_t mask, uint32_t ms);  // virtual press (serial debug)
const char *input_name(int bit);           // "A", "B", "SELECT", ...
void input_names(uint8_t mask, char *out, int outlen);
void input_sleep_pins(void);               // pulls off while powered down
void input_wake_pins(void);

// BOOTSEL (flash CS). Pauses core 1 when it is running. Safe to call ~every 50-100 ms.
bool input_bootsel(void);
void input_set_core1_running(bool running);
