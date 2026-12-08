// Shared app state and helpers (main.c), menus (ui.c), game loop (game.c).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "storage.h"
#include "hardware/structs/watchdog.h"

// Breadcrumbs in watchdog scratch 0 survive a watchdog reboot and are printed at boot.
#define CRUMB(x) (watchdog_hw->scratch[0] = (uint32_t)(x))
enum { CR_MENU = 1, CR_EMU, CR_AUDIO, CR_DISPLAY, CR_BOOTSEL, CR_SAVE, CR_CONSOLE, CR_PACE, CR_SLEEP, CR_PAUSE };

typedef struct {
    uint8_t held;       // currently down
    uint8_t pressed;    // went down since last poll
    uint8_t repeat;     // pressed, plus auto-repeat for the D-pad
} keys_t;

extern volatile bool app_redraw;          // set after power-on etc.: screens must redraw
extern volatile uint32_t app_power_epoch; // bumps every power cycle (game re-syncs timing)
extern bool app_in_game;

void keys_poll(keys_t *k);                // also logs button events to serial
void app_tick(void);                      // serial console + battery + BOOTSEL power hold (menus)
void app_check_power_hold(bool bootsel_down);   // feed one BOOTSEL sample (game loop)
void app_power_off(void);
void app_present(void);                   // send the canvas to the panel if it changed
void app_console_poll(void);
void app_battery_str(char *out, int len); // "3.91V"
int app_battery_pct(void);                  // 0..100 from the cell voltage
void app_battery_pct_str(char *out, int len); // "87%" or "USB"
uint32_t app_clock_mhz(void);

typedef struct {
    char label[22];
    char value[12];
} ui_row_t;

enum { SET_MODE, SET_VOLUME, SET_CONTRAST };
void ui_draw_rows(const ui_row_t *rows, int n, int sel, int *top);
void ui_setting_value(int which, char *out, int len);
void ui_adjust_setting(int which, int dir);
void game_keys_log(uint8_t s);

void ui_main_menu(void);
void ui_message(const char *title, const char *l1, const char *l2, uint32_t wait_ms);
void draw_header(const char *title, const char *sub);   // clears the canvas first

void game_run(const pack_entry_t *e);
void game_run_rom(const uint8_t *rom, uint32_t size, const char *title, uint16_t gchk);
void game_benchmark(int frames);
void game_save_if_running(const char *why);
