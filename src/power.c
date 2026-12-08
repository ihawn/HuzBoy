#include "power.h"
#include <stdio.h>
#include "config.h"
#include "input.h"
#include "pico/stdlib.h"
#include "pico/low_power.h"
#include "pico/aon_timer.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/gpio.h"

static uint16_t batt_mv;

void power_apply_clocks(void) {
#if SYS_CLOCK_KHZ != 150000
    if (SYS_CLOCK_KHZ > 150000) {
        vreg_set_voltage(SYS_CLOCK_KHZ > 200000 ? VREG_VOLTAGE_1_20 : VREG_VOLTAGE_1_15);
        sleep_ms(2);
    }
    // Not every frequency is reachable from the 12 MHz crystal (175 MHz isn't, for example).
    // Never panic here: an unreachable value just leaves the clock at 150 MHz.
    set_sys_clock_khz(SYS_CLOCK_KHZ, false);
#endif
    // set_sys_clock_khz parks clk_peri on the 48 MHz USB PLL, which caps SPI at 24 MHz.
    // Run it from clk_sys instead so the display SPI can reach clk_sys / 2.
    uint32_t sys = clock_get_hz(clk_sys);
    clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, sys, sys);
}

void power_init(void) {
    gpio_init(PIN_VBUS_SENSE);
    gpio_set_dir(PIN_VBUS_SENSE, GPIO_IN);
    gpio_init(PIN_CHARGING);
    gpio_set_dir(PIN_CHARGING, GPIO_IN);
    gpio_pull_up(PIN_CHARGING);
    // GP23 (regulator PS pin) stays at its reset state: low = PFM, the efficient mode.
    adc_init();
    adc_gpio_init(PIN_VSYS_ADC);
    power_update();
}

void power_update(void) {
    adc_select_input(ADC_VSYS_INPUT);
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += adc_read();
    // VSYS is divided by 3 on the Pico 2; 3.3 V reference, 12-bit
    batt_mv = (uint16_t)((sum / 16) * 3 * 3300 / 4096);
}

uint16_t power_battery_mv(void) { return batt_mv; }
bool power_usb_present(void) { return gpio_get(PIN_VBUS_SENSE); }
bool power_charging(void) { return !gpio_get(PIN_CHARGING); }

// Standby on battery: dormant in 50 ms naps (AON timer) until any button pin reads low.
void power_dormant_until_button(void) {
    const uint32_t mask = (1u << PIN_BTN_LEFT) | (1u << PIN_BTN_UP) | (1u << PIN_BTN_RIGHT) | (1u << PIN_BTN_A) |
                          (1u << PIN_BTN_DOWN) | (1u << PIN_BTN_B) | (1u << PIN_BTN_SELECT) | (1u << PIN_BTN_START);
    if (!aon_timer_is_running()) low_power_start_aon_timer();
    while ((gpio_get_all() & mask) == mask) {
        absolute_time_t until = aon_timer_make_timeout_time_ms(50);
        if (low_power_dormant_until_aon_timer(until, DORMANT_CLOCK_SOURCE_LPOSC, NULL) != 0) sleep_ms(50);
    }
    power_apply_clocks();
}

uint32_t power_dormant_until_bootsel(uint32_t max_cycles) {
    if (!aon_timer_is_running()) low_power_start_aon_timer();
    uint32_t cycles = 0;
    for (;;) {
        absolute_time_t until = aon_timer_make_timeout_time_ms(200);
        int r = low_power_dormant_until_aon_timer(until, DORMANT_CLOCK_SOURCE_LPOSC, NULL);
        if (r != 0) sleep_ms(200);      // fallback: shallow sleep if dormant was refused
        cycles++;
        // Clocks are back at the boot default (150 MHz) here, which is fine for the
        // BOOTSEL check; our own clock setup is re-applied only when powering back on.
        if (max_cycles && cycles >= max_cycles) break;
        if (!input_bootsel()) continue;
        // BOOTSEL is down: require it to stay down for ~1 s in total.
        bool held = true;
        for (int i = 0; i < 16 && held; i++) {
            sleep_ms(50);
            held = input_bootsel();
        }
        if (held) break;
    }
    power_apply_clocks();
    return cycles;
}
