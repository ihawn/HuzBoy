// PicoBoy: Game Boy (DMG) emulator firmware for a Pico 2 handheld.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/bootrom.h"
#include "pico/stdio_usb.h"
#include "hardware/clocks.h"
#include "hardware/watchdog.h"
#include "hardware/gpio.h"
#include "config.h"
#include "app.h"
#include "audio.h"
#include "display.h"
#include "emu.h"
#include "gfx.h"
#include "input.h"
#include "power.h"
#include "storage.h"

volatile bool app_redraw = true;
volatile uint32_t app_power_epoch;
bool app_in_game;

uint32_t app_clock_mhz(void) { return clock_get_hz(clk_sys) / 1000000; }

void app_battery_str(char *out, int len) {
    uint16_t mv = power_battery_mv();
    snprintf(out, (size_t)len, "%u.%02uV", mv / 1000, (mv % 1000) / 10);
}

// Single Li-ion cell, resting-voltage curve (mV at 100, 95, ... 0 %).
int app_battery_pct(void) {
    static const uint16_t curve[21] = {4200, 4150, 4110, 4080, 4020, 3980, 3950, 3910, 3870, 3850, 3840,
                                       3820, 3800, 3790, 3770, 3750, 3730, 3710, 3690, 3610, 3300};
    int mv = power_battery_mv() + BATT_DIODE_MV;   // VSYS sits one diode drop below the cell
    if (mv >= curve[0]) return 100;
    for (int i = 1; i < 21; i++)
        if (mv >= curve[i]) return 100 - 5 * i + 5 * (mv - curve[i]) / (curve[i - 1] - curve[i]);
    return 0;
}

// "CHG" while charging, "USB" while USB powers the board (VSYS is then the USB rail, not the
// cell), else "87%".
void app_battery_pct_str(char *out, int len) {
    if (power_charging()) snprintf(out, (size_t)len, "CHG");
    else if (power_usb_present()) snprintf(out, (size_t)len, "USB");
    else snprintf(out, (size_t)len, "%d%%", app_battery_pct());
}

// ---------------- display presentation ----------------
static uint32_t last_hash;
static bool have_last;

void app_present(void) {
    uint32_t h = gfx_hash();
    if (!app_redraw && have_last && h == last_hash) return;
    last_hash = h;
    have_last = true;
    app_redraw = false;
    display_show_canvas();
    display_wait_idle();          // the canvas is shared: don't draw the next frame over it mid-send
}

// ---------------- keys ----------------
static uint8_t log_prev;
static void keys_log(uint8_t s) {
    uint8_t ch = s ^ log_prev;
    if (!ch) return;
    for (int i = 0; i < 8; i++)
        if (ch & (1u << i)) printf("btn: %s %s\n", input_name(i), (s & (1u << i)) ? "down" : "up");
    log_prev = s;
}

static uint8_t keys_prev;
static uint64_t next_repeat[8];

void keys_poll(keys_t *k) {
    uint8_t s = input_state();
    uint64_t now = time_us_64();
    keys_log(s);
    k->held = s;
    k->pressed = (uint8_t)(s & ~keys_prev);
    k->repeat = k->pressed;
    for (int i = 4; i < 8; i++) {          // D-pad bits
        uint8_t m = (uint8_t)(1u << i);
        if (k->pressed & m) {
            next_repeat[i] = now + 400000;
        } else if ((s & m) && now >= next_repeat[i]) {
            k->repeat |= m;
            next_repeat[i] = now + 100000;
        }
    }
    keys_prev = s;
}

void game_keys_log(uint8_t s) { keys_log(s); }

// ---------------- power button ----------------
static uint64_t bootsel_since;
static uint32_t sleeptest_cycles;

static void power_off_ex(uint32_t max_cycles) {
    printf("power: off\n");
    game_save_if_running("power-off");
    settings_save();
    gfx_clear(C_BLACK);
    gfx_text_center(TFT_W / 2, TFT_H / 2 - 14, "Off", C_GREY, 4);
    display_show_canvas();
    display_wait_idle();
    sleep_ms(500);
    audio_silence();
    display_power_down();
    input_sleep_pins();
    printf("power: sleeping (dormant, AON timer wake every 200 ms)\n");
    watchdog_disable();
    CRUMB(CR_SLEEP);
    stdio_flush();
    sleep_ms(30);
    uint32_t cycles = power_dormant_until_bootsel(max_cycles);
    watchdog_enable(3000, true);
    input_wake_pins();
    display_power_up();
    // wait for BOOTSEL to be released so the same hold doesn't switch it off again
    for (int i = 0; i < 100 && input_bootsel(); i++) sleep_ms(20);
    bootsel_since = 0;
    app_redraw = true;
    app_power_epoch++;
    power_update();
    printf("power: on (slept %lu x 200 ms)\n", (unsigned long)cycles);
}

void app_power_off(void) { power_off_ex(0); }

void app_check_power_hold(bool down) {
    uint64_t now = time_us_64();
    if (!down) {
        if (bootsel_since) printf("bootsel: up\n");
        bootsel_since = 0;
        return;
    }
    if (!bootsel_since) {
        bootsel_since = now;
        printf("bootsel: down\n");
        return;
    }
    if (now - bootsel_since >= 1000000) {
        bootsel_since = 0;
        app_power_off();
    }
}

// ---------------- serial console ----------------
static void cmd_info(void) {
    printf("HuzBoy v%s  sys %lu MHz  battery %u mV  usb %s\n", FW_VERSION,
           (unsigned long)app_clock_mhz(), power_battery_mv(), power_usb_present() ? "yes" : "no");
    printf("display: JD9853 %dx%d  spi %lu kHz  frames %lu  last frame %lu us\n", TFT_W, TFT_H,
           (unsigned long)(display_spi_hz() / 1000), (unsigned long)display_frames_sent(),
           (unsigned long)display_last_frame_us());
    printf("tft: rot %d xofs %d yofs %d inv %d bgr %d\n", settings.tft_rot, settings.tft_xofs,
           settings.tft_yofs, settings.tft_inv, settings.tft_bgr);
    printf("pack: %s, %d games, %lu / %lu KB\n", pack_valid() ? "valid" : "empty/invalid", pack_count(),
           (unsigned long)(pack_bytes_used() / 1024), (unsigned long)(PACK_MAX_SIZE / 1024));
    printf("saves: %lu / %lu KB used\n", (unsigned long)(save_bytes_used() / 1024),
           (unsigned long)(save_bytes_total() / 1024));
    printf("settings: mode %d volume %d brightness %d spi_safe %d\n", settings.mode,
           settings.volume, settings.contrast, settings.i2c_safe);
}

static void cmd_dump(void) {
    // coarse ASCII view of the UI canvas (every 4th pixel): '.' black/body, '#' bright, '+' other
    char line[TFT_W / 4 + 1];
    for (int y = 0; y < TFT_H; y += 6) {
        for (int x = 0; x < TFT_W / 4; x++) {
            uint8_t b = canvas[y][(x * 4) >> 1] & 15;
            line[x] = (b == C_BLACK || b == C_BODY) ? '.' : (b == C_WHITE || b == C_YELLOW) ? '#' : '+';
        }
        line[TFT_W / 4] = 0;
        printf("%s\n", line);
    }
}

static void cmd_tft(char *a1, char *a2) {
    if (!a1) {
        printf("tft: rot %d xofs %d yofs %d inv %d bgr %d  (tft rot|xofs|yofs|inv|bgr <v>, tft test)\n",
               settings.tft_rot, settings.tft_xofs, settings.tft_yofs, settings.tft_inv, settings.tft_bgr);
        return;
    }
    if (!strcmp(a1, "test")) { display_test_pattern(); printf("tft: test pattern\n"); return; }
    if (!strcmp(a1, "pins")) {
        // wiring check: each pin pulled up while one is driven low; reports shorts and stuck pins
        static const uint pins[6] = {PIN_TFT_SCK, PIN_TFT_MOSI, PIN_TFT_DC, PIN_TFT_CS, PIN_TFT_RST, PIN_TFT_BL};
        static const char *const names[6] = {"SCL", "SDA", "DC", "CS", "RES", "BL"};
        display_wait_idle();
        for (int i = 0; i < 6; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_IN); gpio_pull_up(pins[i]); }
        sleep_ms(5);
        printf("pins pulled up:");
        for (int i = 0; i < 6; i++) printf(" %s=%d", names[i], gpio_get(pins[i]));
        printf("\n");
        for (int i = 0; i < 6; i++) { gpio_pull_down(pins[i]); }
        sleep_ms(5);
        printf("pins pulled down:");
        for (int i = 0; i < 6; i++) printf(" %s=%d", names[i], gpio_get(pins[i]));
        printf("\n");
        for (int i = 0; i < 6; i++) gpio_pull_up(pins[i]);
        for (int d = 0; d < 6; d++) {
            gpio_set_dir(pins[d], GPIO_OUT); gpio_put(pins[d], 0); sleep_ms(2);
            printf("drive %s low:", names[d]);
            for (int i = 0; i < 6; i++) if (i != d && !gpio_get(pins[i])) printf(" %s LOW(short?)", names[i]);
            printf(" self=%d\n", gpio_get(pins[d]));
            gpio_put(pins[d], 1); sleep_ms(1);
            printf("drive %s high: self=%d\n", names[d], gpio_get(pins[d]));
            gpio_set_dir(pins[d], GPIO_IN);
        }
        printf("reboot to restore the display (command: reboot)\n");
        return;
    }
    if (!strcmp(a1, "hold")) {
        // re-init + bright full-screen colour over and over (for wiggling wires); any button stops
        static const uint8_t cols[3] = {C_RED, C_GREEN, C_BLUE};
        bool forever = a2 && !strcmp(a2, "forever");
        uint32_t mins = a2 && !forever ? (uint32_t)atoi(a2) : 15;
        uint64_t end = time_us_64() + (uint64_t)mins * 60000000ull;
        printf("tft hold: %s (%s)\n", forever ? "forever" : "timed", forever ? "type q to stop" : "any button stops");
        for (int k = 0; forever ? getchar_timeout_us(0) != 'q' : (time_us_64() < end && !input_state()); k++) {
            watchdog_update();
            display_set_spi_ex(10000000, 0, 0);
            gfx_clear(cols[k % 3]);
            gfx_text_center(TFT_W / 2, TFT_H / 2 - 28, "HELLO", C_WHITE, 8);
            display_show_canvas();
            display_wait_idle();
            for (int i = 0; i < 4 && (forever || !input_state()); i++) { watchdog_update(); sleep_ms(100); }
        }
        printf("tft hold: stopped\n");
        display_set_spi_ex(SPI_FAST_HZ, 0, 0);
        app_redraw = true;
        return;
    }
    if (!strcmp(a1, "bb")) {
        // bit-banged: SCK/MOSI swapped or not x DC/CS swapped or not, 8 s each; reboot after
        int k = 1;
        for (int sw = 0; sw < 2; sw++)
            for (int dcs = 0; dcs < 2; dcs++, k++) {
                int sck = sw ? 3 : 2, mosi = sw ? 2 : 3, dc = dcs ? 5 : 4, cs = dcs ? 4 : 5;
                printf("bb %d: sck GP%d mosi GP%d dc GP%d cs GP%d\n", k, sck, mosi, dc, cs);
                stdio_flush();
                display_bitbang_probe(sck, mosi, dc, cs, a2 ? atoi(a2) : 0);
                for (int i = 0; i < 80; i++) { watchdog_update(); sleep_ms(100); }
            }
        printf("bb: done (reboot to restore)\n");
        return;
    }
    if (!strcmp(a1, "probe")) {
        // cycle SPI mode x init variant; each shows a big number for 6 s
        static const int modes[2] = {0, 3};
        int k = 1;
        for (int v = 0; v < 3; v++)
            for (int m = 0; m < 2; m++, k++) {
                display_set_spi_ex(10000000, modes[m], v);
                gfx_clear(k & 1 ? C_RED : C_BLUE);
                char t[4];
                snprintf(t, sizeof t, "%d", k);
                gfx_text_center(TFT_W / 2, TFT_H / 2 - 40, t, C_WHITE, 12);
                display_show_canvas();
                display_wait_idle();
                printf("probe %d: mode %d init %d\n", k, modes[m], v);
                for (int i = 0; i < 60; i++) { watchdog_update(); sleep_ms(100); }
            }
        return;
    }
    if (!strcmp(a1, "spi") && a2) {
        display_set_spi((uint32_t)atoi(a2) * 1000u);
        printf("tft: spi %lu kHz, panel re-initialised\n", (unsigned long)(display_spi_hz() / 1000));
        return;
    }
    if (!a2) { printf("tft: missing value\n"); return; }
    int v = atoi(a2);
    if (!strcmp(a1, "rot")) settings.tft_rot = (uint8_t)(v & 3);
    else if (!strcmp(a1, "xofs")) settings.tft_xofs = (int8_t)v;
    else if (!strcmp(a1, "yofs")) settings.tft_yofs = (int8_t)v;
    else if (!strcmp(a1, "inv")) settings.tft_inv = (uint8_t)(v & 1);
    else if (!strcmp(a1, "bgr")) settings.tft_bgr = (uint8_t)(v & 1);
    else { printf("tft: unknown setting\n"); return; }
    settings_save();
    display_reconfigure();
    app_redraw = true;
    printf("tft: rot %d xofs %d yofs %d inv %d bgr %d\n", settings.tft_rot, settings.tft_xofs,
           settings.tft_yofs, settings.tft_inv, settings.tft_bgr);
}

static uint8_t parse_buttons(char *s) {
    uint8_t m = 0;
    for (char *t = strtok(s, "+,"); t; t = strtok(NULL, "+,")) {
        for (int i = 0; i < 8; i++)
            if (strcasecmp(t, input_name(i)) == 0 ||
                (strcasecmp(t, "sel") == 0 && i == 2)) m |= (uint8_t)(1u << i);
    }
    return m;
}

static void run_command(char *line) {
    char *cmd = strtok(line, " ");
    char *a1 = strtok(NULL, " ");
    char *a2 = strtok(NULL, " ");
    if (!cmd) return;
    if (!strcmp(cmd, "help")) {
        printf("commands: info | dump | games | press <a+b+...> [ms] | run <n> | bench [frames]\n"
               "          off | sleeptest [cycles] | spi slow|fast | tft [...] | reboot | bootsel\n");
    } else if (!strcmp(cmd, "info")) {
        cmd_info();
    } else if (!strcmp(cmd, "dump")) {
        cmd_dump();
    } else if (!strcmp(cmd, "games")) {
        for (int i = 0; i < pack_count(); i++) {
            const pack_entry_t *e = pack_entry(i);
            printf("%d: %-16s %4lu KB  RAM %lu  type %02X  chk %04X\n", i, e->title,
                   (unsigned long)(e->size / 1024), (unsigned long)e->ram_size, e->cart_type, e->global_checksum);
        }
        if (!pack_count()) printf("no games installed\n");
    } else if (!strcmp(cmd, "press") && a1) {
        uint8_t m = parse_buttons(a1);
        uint32_t ms = a2 ? (uint32_t)atoi(a2) : 150;
        printf("inject: 0x%02X for %lu ms\n", m, (unsigned long)ms);
        input_inject(m, ms);
    } else if (!strcmp(cmd, "run") && a1) {
        if (app_in_game) { printf("busy: in a game\n"); return; }
        const pack_entry_t *e = pack_entry(atoi(a1));
        if (!e) { printf("no such game\n"); return; }
        game_run(e);
    } else if (!strcmp(cmd, "bench")) {
        if (app_in_game) { printf("busy: in a game\n"); return; }
        game_benchmark(a1 ? atoi(a1) : 600);
    } else if (!strcmp(cmd, "off")) {
        app_power_off();
    } else if (!strcmp(cmd, "sleeptest")) {
        sleeptest_cycles = a1 ? (uint32_t)atoi(a1) : 10;
        power_off_ex(sleeptest_cycles);
    } else if (!strcmp(cmd, "spi") && a1) {
        settings.i2c_safe = !strcmp(a1, "slow");
        settings_save();
        printf("spi: %s on next boot (reboot to apply)\n", settings.i2c_safe ? "slow" : "fast");
    } else if (!strcmp(cmd, "tft")) {
        cmd_tft(a1, a2);
    } else if (!strcmp(cmd, "tone")) {
        int hz = a1 ? atoi(a1) : 1000, ms = a2 ? atoi(a2) : 2000;
        if (hz < 50 || hz > 10000) hz = 1000;
        if (ms < 1 || ms > 10000) ms = 2000;
        printf("tone: %d Hz for %d ms on GP%d\n", hz, ms, PIN_AUDIO);
        stdio_flush();
        audio_tone(hz, ms);
        printf("tone: done\n");
    } else if (!strcmp(cmd, "reboot")) {
        stdio_flush();
        watchdog_reboot(0, 0, 10);
    } else if (!strcmp(cmd, "bootsel")) {
        stdio_flush();
        reset_usb_boot(0, 0);
    } else {
        printf("unknown command (try help)\n");
    }
}

void app_console_poll(void) {
    static char line[64];
    static int n;
    int c;
    while ((c = getchar_timeout_us(0)) >= 0) {
        if (c == '\r' || c == '\n') {
            if (n) {
                line[n] = 0;
                n = 0;
                run_command(line);
            }
        } else if (n < (int)sizeof line - 1 && isprint(c)) {
            line[n++] = (char)c;
        }
    }
}

// ---------------- menu tick ----------------
// Menu standby: screen off after STANDBY_MS without a button; any button wakes it (that press is
// swallowed). Never in a game (app_in_game also covers the pause menu).
static void app_standby(void) {
    printf("power: standby\n");
    display_wait_idle();
    audio_silence();
    display_power_down();
    bool usb = power_usb_present();
    if (usb) {
        // keep USB alive (serial console) when plugged in: just poll
        while (!input_state()) { watchdog_update(); app_console_poll(); sleep_ms(20); }
    } else {
        watchdog_disable();
        stdio_flush();
        power_dormant_until_button();
        watchdog_enable(3000, true);
    }
    display_power_up();
    for (int i = 0; i < 150 && input_state(); i++) { watchdog_update(); sleep_ms(20); }
    app_redraw = true;
    app_power_epoch++;
    power_update();
    printf("power: awake\n");
}

void app_tick(void) {
    static uint64_t last_bootsel, last_batt, idle_since, last_tick;
    watchdog_update();
    CRUMB(CR_MENU);
    uint64_t now = time_us_64();
    // a gap in ticks means we were away (in a game, flashing...): restart the idle clock
    bool away = now - last_tick > 1000000;
    last_tick = now;
    if (!idle_since || input_state() || app_in_game || away) idle_since = now;
    else if (now - idle_since >= (uint64_t)STANDBY_MS * 1000) {
        app_standby();
        idle_since = time_us_64();
        now = idle_since;
    }
    app_console_poll();
    if (now - last_bootsel >= 60000) {
        last_bootsel = now;
        app_check_power_hold(input_bootsel());
    }
    if (now - last_batt >= 2000000) {
        last_batt = now;
        power_update();
    }
}

// ---------------- boot ----------------
int main(void) {
    bool wd_reboot = watchdog_enable_caused_reboot();
    uint32_t wd_crumb = watchdog_hw->scratch[0], wd_frame = watchdog_hw->scratch[1];
    power_apply_clocks();
    stdio_init_all();
    power_init();
    storage_init();
    input_init();
    sleep_ms(30);
    bool hold_b = input_state() & BTN_B;
    audio_init();
    audio_set_volume(settings.volume);
    bool disp = display_init(settings.i2c_safe || hold_b);

    multicore_launch_core1(display_core1_main);
    while (!display_core1_ready()) tight_loop_contents();
    input_set_core1_running(true);
    storage_set_core1_running(true);
    display_set_brightness(contrast_levels[settings.contrast]);

    // Give a USB host a moment to open the serial port so the boot report is seen.
    if (power_usb_present())
        for (int i = 0; i < 150 && !stdio_usb_connected(); i++) sleep_ms(10);
    printf("\n=== PicoBoy v%s ===\n", FW_VERSION);
    printf("boot: sys clock %lu MHz, peri %lu MHz, display %s, SPI %lu kHz%s\n",
           (unsigned long)app_clock_mhz(), (unsigned long)(clock_get_hz(clk_peri) / 1000000),
           disp ? "initialised" : "FAILED", (unsigned long)(display_spi_hz() / 1000),
           hold_b ? " (B held: slow SPI)" : "");
    cmd_info();
    if (wd_reboot) printf("boot: WATCHDOG RESET (stuck at stage %lu, frame %lu)\n",
                          (unsigned long)wd_crumb, (unsigned long)wd_frame);
    printf("type 'help' for commands\n");
#ifdef TFT_DEBUG_HOLD
    {   // screen bring-up build: run the colour loop from boot (type q on serial to stop)
        char h1[] = "hold", h2[] = "forever";
        watchdog_enable(3000, true);
        cmd_tft(h1, h2);
    }
#endif
    watchdog_enable(3000, true);    // resets the Pico if the firmware ever stops for 3 s

    ui_main_menu();
    return 0;
}
