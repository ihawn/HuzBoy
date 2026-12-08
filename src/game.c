// In-game loop, pause menu, benchmark.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "config.h"
#include "app.h"
#include "audio.h"
#include "display.h"
#include "emu.h"
#include "gfx.h"
#include "input.h"
#include "power.h"
#include "storage.h"
#include "bench_rom.h"
#include "pm.h"
#include "nes.h"
#include "hardware/watchdog.h"

static int16_t abuf[(EMU_AUDIO_SAMPLES > 480 ? EMU_AUDIO_SAMPLES : 480) * 2 + 16];   // NES: up to 480

// One emulated system: the game loop below drives either through these.
typedef struct {
    void (*set_buttons)(uint8_t);
    void (*run_frame)(int fb);
    int (*audio)(int16_t *stereo);
    bool (*dirty)(void);
    uint32_t (*quiet_ms)(void);
    int (*save)(const char *why);
    uint32_t (*ram_size)(void);
    const char *(*title)(void);
    bool (*fatal)(char *msg, int len);
    void (*unload)(void);
    uint32_t frame_us_x3;
    bool fixed_view;          // PM, NES: fixed layout, the Display setting does not apply
    uint8_t fixed_mode;       // MODE_PM / MODE_NES when fixed_view
    const char *fixed_label;  // shown as the pause menu's Display value
    bool (*drawn)(void);      // optional: false if the last frame was skipped (not rendered)
} core_t;

// Game Boy: the APU's noise channel is cut to 1/4 (minigb_apu.c), so lift the whole mix 1.5x.
static int gb_audio(int16_t *s) {
    emu_audio(s);
    for (int i = 0; i < 2 * EMU_AUDIO_SAMPLES; i++) {
        int v = s[i] * 3 / 2;
        s[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    return EMU_AUDIO_SAMPLES;
}
static bool no_fatal(char *m, int l) { (void)m; (void)l; return false; }
static const core_t gb_core = {emu_set_buttons, emu_run_frame, gb_audio, emu_ram_dirty, emu_ram_quiet_ms,
                               emu_save, emu_ram_size, emu_title, emu_fatal, NULL, FRAME_US_X3, false, 0, NULL,
                               emu_frame_drawn};
static const core_t pm_core = {pm_set_buttons, pm_run_frame, pm_audio, pm_ram_dirty, pm_ram_quiet_ms,
                               pm_save, pm_ram_size, pm_title, no_fatal, pm_unload, PM_FRAME_US_X3, true, MODE_PM, "3x"};
static const core_t nes_core = {nes_set_buttons, nes_run_frame, nes_audio, nes_ram_dirty, nes_ram_quiet_ms,
                                nes_save, nes_ram_size, nes_title, nes_fatal, NULL, NES_FRAME_US_X3, true, MODE_NES, "1x"};
static const core_t *core = &gb_core;

void game_save_if_running(const char *why) {
    if (app_in_game) core->save(why);
}

// Returns true to exit to the main menu.
static bool pause_menu(void) {
    enum { P_RESUME, P_MODE, P_VOLUME, P_SAVE, P_EXIT, P_N };
    ui_row_t rows[P_N];
    int sel = 0, top = 0;
    keys_t k;
    char note[22] = "";
    uint64_t note_until = 0;
    audio_silence();
    display_wait_idle();
    app_redraw = true;
    printf("pause: open\n");
    keys_poll(&k);
    for (;;) {
        app_tick();
        keys_poll(&k);
        if (k.repeat & BTN_UP) sel = (sel + P_N - 1) % P_N;
        if (k.repeat & BTN_DOWN) sel = (sel + 1) % P_N;
        if (k.pressed & BTN_B) break;
        if (sel == P_MODE && !core->fixed_view && (k.repeat & (BTN_LEFT | BTN_RIGHT | BTN_A)))
            ui_adjust_setting(SET_MODE, (k.repeat & BTN_LEFT) ? -1 : 1);
        if (sel == P_VOLUME && (k.repeat & (BTN_LEFT | BTN_RIGHT | BTN_A)))
            ui_adjust_setting(SET_VOLUME, (k.repeat & BTN_LEFT) ? -1 : 1);
        if (k.pressed & BTN_A) {
            if (sel == P_RESUME) break;
            if (sel == P_SAVE) {
                int n = core->save("manual");
                snprintf(note, sizeof note, core->ram_size() == 0 ? "No save RAM" : n < 0 ? "Save FAILED" : "Saved");
                note_until = time_us_64() + 1500000;
            }
            if (sel == P_EXIT) {
                settings_save();
                printf("pause: exit to menu\n");
                return true;
            }
        }
        snprintf(rows[P_RESUME].label, 22, "Resume");
        snprintf(rows[P_MODE].label, 22, "Display");
        snprintf(rows[P_VOLUME].label, 22, "Volume");
        snprintf(rows[P_SAVE].label, 22, "Save now");
        snprintf(rows[P_EXIT].label, 22, "Exit to menu");
        for (int i = 0; i < P_N; i++) rows[i].value[0] = 0;
        if (core->fixed_view) snprintf(rows[P_MODE].value, 12, "%s", core->fixed_label);
        else ui_setting_value(SET_MODE, rows[P_MODE].value, 12);
        ui_setting_value(SET_VOLUME, rows[P_VOLUME].value, 12);
        draw_header("Paused", time_us_64() < note_until ? note : core->title());
        ui_draw_rows(rows, P_N, sel, &top);
        app_present();
        sleep_ms(16);
    }
    settings_save();
    printf("pause: resume\n");
    return false;
}

static void run_loop(const char *title, uint32_t size);

void game_run_rom(const uint8_t *rom, uint32_t size, const char *title, uint16_t gchk) {
    char err[40];
    if (!emu_load(rom, size, title, gchk, err, sizeof err)) {
        printf("game: cannot start %s: %s\n", title, err);
        ui_message("Can't start", title, err, 0);
        return;
    }
    core = &gb_core;
    run_loop(title, size);
}

static void run_loop(const char *title, uint32_t size) {
    printf("game: start %s (%lu KB)\n", title, (unsigned long)(size / 1024));
    { char b[8]; app_battery_pct_str(b, sizeof b); display_set_overlay(b); }
    app_in_game = true;
    audio_set_volume(settings.volume);
    int back = 0;
    game_view_t view;
    memset(&view, 0, sizeof view);
    uint64_t now = time_us_64();
    uint64_t t3 = now * 3;
    uint32_t epoch = app_power_epoch;
    uint64_t chord_since = 0, last_rtc = now, stat_t0 = now;
    uint32_t frame = 0, stat_frames = 0, stat_shown = 0, disp_fps = 0;
    uint64_t emu_us = 0, emu_max = 0;

    for (;;) {
        now = time_us_64();
        watchdog_update();
        watchdog_hw->scratch[1] = frame;
        uint8_t s = input_state();
        game_keys_log(s);

        // Start+Select+Right+Down together: quit straight to the menu (saves on the way out)
        const uint8_t QUIT = BTN_START | BTN_SELECT | BTN_RIGHT | BTN_DOWN;
        if ((s & QUIT) == QUIT) {
            printf("game: quit chord\n");
            audio_silence();
            // wait for release (up to 3 s) so the held buttons don't leak into the menu
            for (int i = 0; i < 300 && (input_state() & QUIT); i++) {
                watchdog_update();
                sleep_ms(10);
            }
            break;
        }

        // Select+Start held 1 s: pause menu
        if ((s & (BTN_SELECT | BTN_START)) == (BTN_SELECT | BTN_START)) {
            if (!chord_since) chord_since = now;
            else if (now - chord_since >= 1000000) {
                chord_since = 0;
                if (pause_menu()) break;
                app_redraw = true;
                t3 = time_us_64() * 3;
                continue;
            }
        } else {
            chord_since = 0;
        }

        core->set_buttons(s);
        uint64_t t0 = time_us_64();
        CRUMB(CR_EMU);
        core->run_frame(back);
        int na = core->audio(abuf);
        uint64_t dt = time_us_64() - t0;
        emu_us += dt;
        if (dt > emu_max) emu_max = dt;
        CRUMB(CR_AUDIO);
        audio_frame(abuf, na);
        CRUMB(CR_DISPLAY);
        frame++;
        stat_frames++;

        view.mode = core->fixed_view ? core->fixed_mode : settings.mode;
        if ((!core->drawn || core->drawn()) && display_try_game(back, &view)) {
            back ^= 1;
            stat_shown++;
        }

        CRUMB(CR_BOOTSEL);
        if (frame % 3 == 0) app_check_power_hold(input_bootsel());   // ~every 50 ms
        CRUMB(CR_SAVE);
        if (app_power_epoch != epoch) {
            epoch = app_power_epoch;
            t3 = time_us_64() * 3;
        }
        if (core->dirty() && core->quiet_ms() >= 5000) {
            core->save("auto");
            t3 = time_us_64() * 3;
        }
        if (now - last_rtc >= 1000000) {
            last_rtc += 1000000;
            emu_tick_rtc();
        }
        char msg[40];
        if (core->fatal(msg, sizeof msg)) {
            printf("game: fatal: %s\n", msg);
            core->save("error");
            ui_message("Emulator error", msg, NULL, 0);
            break;
        }
        CRUMB(CR_CONSOLE);
        app_console_poll();

        if (now - stat_t0 >= 2000000) {
            uint64_t span = now - stat_t0;
            uint32_t fps10 = (uint32_t)(stat_frames * 10000000ull / span);
            uint32_t sfps10 = (uint32_t)(stat_shown * 10000000ull / span);
            uint32_t avg = (uint32_t)(emu_us / (stat_frames ? stat_frames : 1));
            disp_fps = (sfps10 + 5) / 10;
            printf("game: %lu.%lu fps, display %lu.%lu fps, emu avg %lu us max %lu us per frame (%lu%% of %lu us)\n",
                   (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
                   (unsigned long)(sfps10 / 10), (unsigned long)(sfps10 % 10),
                   (unsigned long)avg, (unsigned long)emu_max, (unsigned long)(avg * 300 / core->frame_us_x3),
                   (unsigned long)(core->frame_us_x3 / 3));
            { char ab[96]; audio_stats(ab, sizeof ab); printf("%s\n", ab); }
            stat_t0 = now;
            stat_frames = stat_shown = 0;
            emu_us = emu_max = 0;
            power_update();
            { char b[8]; app_battery_pct_str(b, sizeof b); display_set_overlay(b); }
        }

        // Pace to the core's frame time (GB: 401 samples at 24 kHz = 16708.33 us; PM: 72 Hz).
        CRUMB(CR_PACE);
        t3 += core->frame_us_x3;
        uint64_t target = t3 / 3;
        now = time_us_64();
        if (target > now) sleep_until(from_us_since_boot(target));
        else if (now - target > 50000) t3 = now * 3;    // far behind: drop the backlog
    }
    if (core->unload) core->unload();
    core->save("exit");
    settings_save();
    audio_silence();
    display_wait_idle();
    app_in_game = false;
    app_redraw = true;
    printf("game: ended\n");
}

void game_run(const pack_entry_t *e) {
    if (e->system == SYS_NES) {
        char err[40];
        if (!nes_load(e, err, sizeof err)) {
            printf("game: cannot start %s: %s\n", e->title, err);
            ui_message("Can't start", e->name, err, 0);
            return;
        }
        core = &nes_core;
        run_loop(e->name, e->size);
        core = &gb_core;
        return;
    }
    if (e->system == SYS_PM) {
        char err[40];
        if (!pm_load(e, pack_pm_bios(), err, sizeof err)) {
            printf("game: cannot start %s: %s\n", e->title, err);
            ui_message("Can't start", e->title, err, 0);
            return;
        }
        core = &pm_core;
        run_loop(e->title, e->size);
        core = &gb_core;
        return;
    }
    game_run_rom(pack_rom(e), e->size, e->title, e->global_checksum);
}

// Runs the self-written benchmark cart flat out (no frame pacing, no audio output)
// and reports how many frames per second the emulator can do at the current clock.
void game_benchmark(int frames) {
    char err[40];
    if (frames < 60) frames = 60;
    core = &gb_core;
    if (!emu_load(bench_rom, sizeof bench_rom, "PBBENCH", BENCH_ROM_GCHK, err, sizeof err)) {
        printf("bench: load failed: %s\n", err);
        return;
    }
    game_view_t view;
    memset(&view, 0, sizeof view);
    view.mode = MODE_FIT;
    int back = 0;
    uint32_t shown = 0;
    uint64_t worst = 0;
    uint64_t t_start = time_us_64();
    for (int i = 0; i < frames; i++) {
        watchdog_update();
        uint64_t t0 = time_us_64();
        emu_run_frame(back);
        emu_audio(abuf);
        uint64_t dt = time_us_64() - t0;
        if (dt > worst) worst = dt;
        if (display_try_game(back, &view)) {
            back ^= 1;
            shown++;
        }
    }
    uint64_t total = time_us_64() - t_start;
    display_wait_idle();
    uint32_t avg = (uint32_t)(total / (uint32_t)frames);
    uint32_t fps10 = (uint32_t)((uint64_t)frames * 10000000ull / total);
    printf("bench: %d frames in %lu ms at %lu MHz: %lu.%lu fps (avg %lu us, worst %lu us per frame; "
           "need <= 16708 us for full speed), display got %lu frames\n",
           frames, (unsigned long)(total / 1000), (unsigned long)app_clock_mhz(),
           (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10), (unsigned long)avg,
           (unsigned long)worst, (unsigned long)shown);
    app_redraw = true;
}
