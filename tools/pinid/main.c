// Pin identification with a multimeter: each display line gets a different PWM duty, so a DC
// voltmeter at the display pin (black probe on GND) reads a distinct average voltage.
// GP2 SCL 0.3 V, GP3 SDA 1.0 V, GP7 DC 1.65 V, GP8 CS 2.3 V, GP6 RES 3.0 V (with 3.3 V supply).
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pwm.h"

int main(void) {
    stdio_init_all();
    static const struct { int pin, pct; const char *name; } p[] = {
        {2, 10, "SCL"}, {3, 30, "SDA"}, {7, 50, "DC"}, {8, 70, "CS"}, {6, 90, "RES"},
    };
    for (unsigned i = 0; i < 5; i++) {
        gpio_set_function(p[i].pin, GPIO_FUNC_PWM);
        uint s = pwm_gpio_to_slice_num(p[i].pin);
        pwm_set_clkdiv(s, 15.0f);          // 150 MHz / 15 / 1000 = 10 kHz
        pwm_set_wrap(s, 999);
        pwm_set_gpio_level(p[i].pin, (uint16_t)(p[i].pct * 10));
        pwm_set_enabled(s, true);
    }
    gpio_init(PICO_DEFAULT_LED_PIN); gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    for (int k = 0;; k++) {
        gpio_put(PICO_DEFAULT_LED_PIN, k & 1);
        printf("pinid running: SCL 10%% SDA 30%% DC 50%% CS 70%% RES 90%%\n");
        sleep_ms(1000);
    }
}
