#include "input.h"
#include <string.h>
#include <stdio.h>
#include "config.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"

static const uint8_t btn_pins[8] = {
    PIN_BTN_A, PIN_BTN_B, PIN_BTN_SELECT, PIN_BTN_START,
    PIN_BTN_RIGHT, PIN_BTN_LEFT, PIN_BTN_UP, PIN_BTN_DOWN,
};
static const char *const btn_names[8] = {"A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN"};

static volatile uint8_t stable;          // debounced state, 1 = pressed
static uint8_t last_raw;
static uint8_t same_count[8];
static volatile uint8_t injected;
static volatile uint64_t inject_until;
static repeating_timer_t debounce_timer;
static bool core1_running;

// 4 ms poll; a button changes state after 3 consecutive identical reads (8-12 ms).
static bool debounce_cb(repeating_timer_t *t) {
    (void)t;
    uint32_t all = gpio_get_all();
    uint8_t raw = 0;
    for (int i = 0; i < 8; i++)
        if (!(all & (1u << btn_pins[i]))) raw |= (uint8_t)(1u << i);   // active low
    uint8_t s = stable;
    for (int i = 0; i < 8; i++) {
        uint8_t m = (uint8_t)(1u << i);
        if ((raw & m) == (last_raw & m)) {
            if (same_count[i] < 255) same_count[i]++;
        } else {
            same_count[i] = 0;
        }
        if (same_count[i] >= 2) s = (uint8_t)((s & ~m) | (raw & m));
    }
    last_raw = raw;
    stable = s;
    return true;
}

void input_init(void) {
    for (int i = 0; i < 8; i++) {
        gpio_init(btn_pins[i]);
        gpio_set_dir(btn_pins[i], GPIO_IN);
        gpio_pull_up(btn_pins[i]);
    }
    sleep_us(100);
    add_repeating_timer_ms(-4, debounce_cb, NULL, &debounce_timer);
}

uint8_t input_state(void) {
    uint8_t inj = 0;
    if (injected && time_us_64() < inject_until) inj = injected;
    return stable | inj;
}

void input_inject(uint8_t mask, uint32_t ms) {
    inject_until = time_us_64() + (uint64_t)ms * 1000;
    injected = mask;
}

const char *input_name(int bit) { return (bit >= 0 && bit < 8) ? btn_names[bit] : "?"; }

void input_names(uint8_t mask, char *out, int outlen) {
    out[0] = 0;
    for (int i = 0; i < 8; i++) {
        if (!(mask & (1u << i))) continue;
        if (out[0]) strncat(out, " ", (size_t)(outlen - (int)strlen(out) - 1));
        strncat(out, btn_names[i], (size_t)(outlen - (int)strlen(out) - 1));
    }
}

void input_sleep_pins(void) {
    cancel_repeating_timer(&debounce_timer);
    for (int i = 0; i < 8; i++) gpio_disable_pulls(btn_pins[i]);
}

void input_wake_pins(void) {
    for (int i = 0; i < 8; i++) gpio_pull_up(btn_pins[i]);
    sleep_us(100);
    last_raw = 0;
    memset(same_count, 0, sizeof same_count);
    stable = 0;
    add_repeating_timer_ms(-4, debounce_cb, NULL, &debounce_timer);
}

void input_set_core1_running(bool running) { core1_running = running; }

// Same method as pico-examples picoboard/button: runs from RAM with IRQs off, floats
// the flash CS pin briefly and reads it. The whole firmware runs from RAM
// (copy_to_ram), and core 1 is paused so nothing touches flash meanwhile.
static bool __no_inline_not_in_flash_func(read_bootsel_raw)(void) {
    const uint CS_PIN_INDEX = 1;
    uint32_t flags = save_and_disable_interrupts();
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    for (volatile int i = 0; i < 1000; ++i) ;  // let the pin settle (same as pico-examples)
    bool pressed = !(sio_hw->gpio_hi_in & SIO_GPIO_HI_IN_QSPI_CSN_BITS);
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    restore_interrupts(flags);
    return pressed;
}

bool input_bootsel(void) {
    if (core1_running) multicore_lockout_start_blocking();
    bool p = read_bootsel_raw();
    if (core1_running) multicore_lockout_end_blocking();
    return p;
}
