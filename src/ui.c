// Menus: main, games, settings, button test, about.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "config.h"
#include "app.h"
#include "audio.h"
#include "display.h"
#include "gfx.h"
#include "input.h"
#include "power.h"
#include "storage.h"

#define HEADER_H     30
#define SUB_Y        36
#define LIST_Y       60
#define ROW_H        22
#define VISIBLE_ROWS ((TFT_H - LIST_Y - 2) / ROW_H)
#define TS           2          // text scale for menus

void draw_header(const char *title, const char *sub) {
    char b[8];
    gfx_clear(C_BODY);
    gfx_fill_rect(0, 0, TFT_W, HEADER_H, C_HEAD);
    gfx_text((TFT_W - gfx_text_width(title, TS)) / 2, 8, title, C_YELLOW, TS);   // centred
    app_battery_pct_str(b, sizeof b);
    gfx_text_right(TFT_W - 28, 8, b, power_charging() ? C_YELLOW : power_usb_present() ? C_GREEN : C_GREY, TS);   // clear of the rounded corner
    if (sub) gfx_text(10, SUB_Y, sub, C_DIM, TS);
}

void ui_draw_rows(const ui_row_t *rows, int n, int sel, int *top) {
    if (sel < *top) *top = sel;
    if (sel >= *top + VISIBLE_ROWS) *top = sel - VISIBLE_ROWS + 1;
    if (*top > n - VISIBLE_ROWS) *top = n > VISIBLE_ROWS ? n - VISIBLE_ROWS : 0;
    if (*top < 0) *top = 0;
    bool bar = n > VISIBLE_ROWS;
    int w = bar ? TFT_W - 16 : TFT_W - 8;
    for (int i = 0; i < VISIBLE_ROWS && *top + i < n; i++) {
        int idx = *top + i, y = LIST_Y + i * ROW_H;
        bool on = idx == sel;
        if (on) gfx_round_rect(4, y, w, ROW_H - 2, 6, C_SEL, true);
        gfx_text(14, y + 3, rows[idx].label, C_WHITE, TS);
        if (rows[idx].value[0]) gfx_text_right(w - 6, y + 3, rows[idx].value, on ? C_YELLOW : C_LTBLUE, TS);
    }
    if (bar) {
        int track = VISIBLE_ROWS * ROW_H - 2;
        gfx_fill_rect(TFT_W - 8, LIST_Y, 3, track, C_DKGREY);
        int h = track * VISIBLE_ROWS / n;
        if (h < 8) h = 8;
        int y0 = LIST_Y + (track - h) * *top / (n - VISIBLE_ROWS);
        gfx_fill_rect(TFT_W - 9, y0, 5, h, C_GREY);
    }
}

static const char *const mode_names[MODE_COUNT] = {"Smooth", "Sharp", "1:1"};

void ui_setting_value(int which, char *out, int len) {
    switch (which) {
    case SET_MODE: snprintf(out, (size_t)len, "%s", mode_names[settings.mode]); break;
    case SET_VOLUME:
        if (settings.volume < 0) snprintf(out, (size_t)len, "Mute");
        else snprintf(out, (size_t)len, "%d", settings.volume);
        break;
    case SET_CONTRAST: snprintf(out, (size_t)len, "%d", settings.contrast + 1); break;
    }
}

void ui_adjust_setting(int which, int dir) {
    switch (which) {
    case SET_MODE:
        settings.mode = (uint8_t)((settings.mode + MODE_COUNT + dir) % MODE_COUNT);
        break;
    case SET_VOLUME: {
        int v = settings.volume + 1 + dir;         // 0 = mute, 1..5 = levels 0..4
        v = (v + 6) % 6;
        settings.volume = (int8_t)(v - 1);
        audio_set_volume(settings.volume);
        break;
    }
    case SET_CONTRAST:
        settings.contrast = (uint8_t)((settings.contrast + 5 + dir) % 5);
        display_set_brightness(contrast_levels[settings.contrast]);
        break;
    }
    printf("settings: mode %d volume %d brightness %d\n", settings.mode, settings.volume, settings.contrast);
}

void ui_message(const char *title, const char *l1, const char *l2, uint32_t wait_ms) {
    keys_t k;
    keys_poll(&k);
    uint64_t end = time_us_64() + (uint64_t)wait_ms * 1000;
    for (;;) {
        app_tick();
        keys_poll(&k);
        if (k.pressed & (BTN_A | BTN_B)) return;
        if (wait_ms && time_us_64() >= end) return;
        draw_header(title, NULL);
        if (l1) gfx_text(10, 70, l1, C_WHITE, TS);
        if (l2) gfx_text(10, 96, l2, C_WHITE, TS);
        if (!wait_ms) gfx_text(10, TFT_H - 24, "A/B: back", C_DIM, TS);
        app_present();
        sleep_ms(16);
    }
}

// ---------------- Games ----------------
static void ui_no_games(void) {
    keys_t k;
    static const char *const lines[] = {
        "Add games from the", "computer: put .gb", "files in roms/ and", "run ./add_roms.sh", "", "B: back"};
    for (;;) {
        app_tick();
        keys_poll(&k);
        if (k.pressed & (BTN_B | BTN_A)) return;
        draw_header("Games", "No games installed");
        for (int i = 0; i < 6; i++) gfx_text(10, LIST_Y + i * ROW_H, lines[i], C_WHITE, TS);
        app_present();
        sleep_ms(16);
    }
}

static void ui_games(void) {
    int n = pack_count();
    if (n == 0) {
        ui_no_games();
        return;
    }
    static ui_row_t rows[256];
    for (int i = 0; i < n; i++) {
        const pack_entry_t *pe = pack_entry(i);
        snprintf(rows[i].label, sizeof rows[i].label, "%.18s", pe->system != SYS_GB ? pe->name : pe->title);
        snprintf(rows[i].value, sizeof rows[i].value, "%s", pack_entry(i)->system == SYS_PM ? "PM" : pack_entry(i)->system == SYS_NES ? "NES" : "");
    }
    static int sel, top;
    if (sel >= n) sel = 0;
    char sub[22];
    keys_t k;
    for (;;) {
        app_tick();
        keys_poll(&k);
        if (k.repeat & BTN_UP) sel = (sel + n - 1) % n;
        if (k.repeat & BTN_DOWN) sel = (sel + 1) % n;
        if (k.pressed & BTN_B) return;
        if (k.pressed & BTN_A) {
            game_run(pack_entry(sel));
            continue;
        }
        snprintf(sub, sizeof sub, "%d of %d", sel + 1, n);
        draw_header("Games", sub);
        ui_draw_rows(rows, n, sel, &top);
        app_present();
        sleep_ms(16);
    }
}

// ---------------- Settings ----------------
static void ui_settings(void) {
    static const char *const labels[3] = {"Display", "Volume", "Brightness"};
    ui_row_t rows[3];
    int sel = 0, top = 0;
    keys_t k;
    for (;;) {
        app_tick();
        keys_poll(&k);
        if (k.repeat & BTN_UP) sel = (sel + 2) % 3;
        if (k.repeat & BTN_DOWN) sel = (sel + 1) % 3;
        if (k.repeat & (BTN_RIGHT | BTN_A)) ui_adjust_setting(sel, +1);
        if (k.repeat & BTN_LEFT) ui_adjust_setting(sel, -1);
        if (k.pressed & BTN_B) {
            settings_save();
            return;
        }
        for (int i = 0; i < 3; i++) {
            snprintf(rows[i].label, sizeof rows[i].label, "%s", labels[i]);
            ui_setting_value(i, rows[i].value, sizeof rows[i].value);
        }
        draw_header("Settings", "</>: change  B: back");
        ui_draw_rows(rows, 3, sel, &top);
        app_present();
        sleep_ms(16);
    }
}

// ---------------- Button test ----------------
static void key_rect(int x, int y, int w, int h, bool on, uint8_t on_c) {
    gfx_round_rect(x, y, w, h, 5, on ? on_c : C_DKGREY, true);
    gfx_round_rect(x, y, w, h, 5, on ? C_WHITE : C_GREY, false);
}

static void key_circle(int cx, int cy, int r, bool on, uint8_t on_c, const char *label) {
    gfx_circle(cx, cy, r, on ? on_c : C_DKGREY, true);
    gfx_circle(cx, cy, r, on ? C_WHITE : C_GREY, false);
    gfx_text_center(cx, cy - 10, label, on ? C_WHITE : C_GREY, 3);
}

static void ui_button_test(void) {
    char names[48];
    keys_t k;
    uint64_t chord = 0;
    uint32_t presses = 0;
    printf("buttontest: enter\n");
    for (;;) {
        app_tick();
        keys_poll(&k);
        uint8_t s = k.held;
        for (uint8_t m = k.pressed; m; m &= (uint8_t)(m - 1)) presses++;
        uint64_t now = time_us_64();
        if ((s & (BTN_SELECT | BTN_START)) == (BTN_SELECT | BTN_START)) {
            if (!chord) chord = now;
            else if (now - chord >= 2000000) {
                printf("buttontest: exit\n");
                return;
            }
        } else {
            chord = 0;
        }
        char sub[32];
        if (chord) {
            uint32_t left = (uint32_t)((2000000 - (now - chord)) / 100000);
            snprintf(sub, sizeof sub, "Exiting in %lu.%lu s", (unsigned long)(left / 10), (unsigned long)(left % 10));
        } else {
            snprintf(sub, sizeof sub, "Presses: %lu", (unsigned long)presses);
        }
        draw_header("Button test", sub);
        input_names(s, names, sizeof names);
        gfx_text(10, 58, s ? names : "(none)", s ? C_YELLOW : C_DIM, TS);

        int cy = LIST_Y + (TFT_H - LIST_Y) / 2 - 8;    // middle of the free area
        // D-pad
        int dx = 70, k2 = 30;
        gfx_fill_rect(dx - k2 / 2, cy - k2 / 2, k2, k2, C_DKGREY);
        key_rect(dx - k2 / 2, cy - k2 / 2 - k2, k2, k2, s & BTN_UP, C_YELLOW);
        key_rect(dx - k2 / 2, cy + k2 / 2, k2, k2, s & BTN_DOWN, C_YELLOW);
        key_rect(dx - k2 / 2 - k2, cy - k2 / 2, k2, k2, s & BTN_LEFT, C_YELLOW);
        key_rect(dx + k2 / 2, cy - k2 / 2, k2, k2, s & BTN_RIGHT, C_YELLOW);
        // B and A
        key_circle(TFT_W - 100, cy + 14, 22, s & BTN_B, C_PURPLE, "B");
        key_circle(TFT_W - 44, cy - 14, 22, s & BTN_A, C_RED, "A");
        // Select / Start
        int py = TFT_H - 42;
        key_rect(TFT_W / 2 - 62, py, 52, 16, s & BTN_SELECT, C_CYAN);
        key_rect(TFT_W / 2 + 10, py, 52, 16, s & BTN_START, C_CYAN);
        gfx_text_center(TFT_W / 2 - 36, py + 20, "SEL", C_GREY, TS);
        gfx_text_center(TFT_W / 2 + 36, py + 20, "START", C_GREY, TS);
        app_present();
        sleep_ms(16);
    }
}

// ---------------- About ----------------
static void ui_about(void) {
    ui_row_t rows[11];
    int sel = 0, top = 0;
    keys_t k;
    for (;;) {
        app_tick();
        keys_poll(&k);
        if (k.pressed & (BTN_B | BTN_A)) return;
        int n = 0;
#define ROW(l, ...) do { snprintf(rows[n].label, sizeof rows[n].label, "%s", l); \
                         snprintf(rows[n].value, sizeof rows[n].value, __VA_ARGS__); n++; } while (0)
        uint32_t pk = pack_bytes_used() / 1024, pmax = PACK_MAX_SIZE / 1024;
        uint32_t sk = save_bytes_used() / 1024, smax = save_bytes_total() / 1024;
        ROW("Firmware", "v%s", FW_VERSION);
        ROW("CPU clock", "%lu MHz", (unsigned long)app_clock_mhz());
        ROW("Screen SPI", "%lu MHz", (unsigned long)(display_spi_hz() / 1000000));
        ROW("Screen", "%dx%d", TFT_W, TFT_H);
        ROW("Games", "%d", pack_count());
        ROW("ROM used", "%lu KB", (unsigned long)pk);
        ROW("ROM free", "%lu KB", (unsigned long)(pmax - pk));
        ROW("Save used", "%lu KB", (unsigned long)sk);
        ROW("Save free", "%lu KB", (unsigned long)(smax - sk));
        ROW("Battery", "%u mV", power_battery_mv());
        ROW("USB power", "%s", power_usb_present() ? "yes" : "no");
#undef ROW
        if (k.repeat & BTN_UP) sel = sel > 0 ? sel - 1 : 0;
        if (k.repeat & BTN_DOWN) sel = sel < n - 1 ? sel + 1 : n - 1;
        draw_header("About", "B: back");
        ui_draw_rows(rows, n, sel, &top);
        app_present();
        sleep_ms(16);
    }
}

// ---------------- Main menu ----------------
void ui_main_menu(void) {
    static const char *const items[4] = {"Games", "Settings", "Button test", "About"};
    ui_row_t rows[4];
    for (int i = 0; i < 4; i++) {
        snprintf(rows[i].label, sizeof rows[i].label, "%s", items[i]);
        rows[i].value[0] = 0;
    }
    int sel = 0, top = 0;
    char sub[22];
    keys_t k;
    printf("menu: main\n");
    for (;;) {
        app_tick();
        keys_poll(&k);
        if (k.repeat & BTN_UP) sel = (sel + 3) % 4;
        if (k.repeat & BTN_DOWN) sel = (sel + 1) % 4;
        if (k.pressed & BTN_A) {
            printf("menu: %s\n", items[sel]);
            switch (sel) {
            case 0: ui_games(); break;
            case 1: ui_settings(); break;
            case 2: ui_button_test(); break;
            case 3: ui_about(); break;
            }
            printf("menu: main\n");
            continue;
        }
        snprintf(sub, sizeof sub, pack_count() == 1 ? "%d game" : "%d games", pack_count());
        draw_header("HuzBoy", sub);
        ui_draw_rows(rows, 4, sel, &top);
        app_present();
        sleep_ms(16);
    }
}
