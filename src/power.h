#pragma once
#include <stdint.h>
#include <stdbool.h>

void power_init(void);
void power_update(void);              // refresh the cached battery reading (call ~every 2 s)
uint16_t power_battery_mv(void);      // VSYS in millivolts
bool power_usb_present(void);
bool power_charging(void);              // charger CHRG pin low (needs the GP10 wire)
void power_dormant_until_button(void);  // battery standby: dormant until a button is pressed
void power_apply_clocks(void);        // sys clock + ADC clock (after boot and after wake)

// Dormant loop: sleeps with the AON timer waking every ~200 ms to check BOOTSEL.
// Returns once BOOTSEL has been held ~1 s. If max_cycles > 0, returns after that many
// sleep cycles even without BOOTSEL (serial "sleeptest"). Returns the number of cycles slept.
uint32_t power_dormant_until_bootsel(uint32_t max_cycles);
