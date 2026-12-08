// PicoBoy hardware and layout configuration.
#pragma once

#define FW_VERSION      "1.0.0"

// System clock. Stock is 150 MHz; the worst-case benchmark needs ~155 MHz, so 170 MHz
// gives ~9% headroom (see README).
#ifndef SYS_CLOCK_KHZ
#define SYS_CLOCK_KHZ   250000   // 2026-12-06: raised from 170 MHz for Game Boy Color (LADX intro needed ~103% at 170)
#endif

// ---- Pins (fixed by the hardware build) ----
#define PIN_TFT_SCK     2    // SPI0 SCK  -> panel "SCL"
#define PIN_TFT_MOSI    3    // SPI0 TX   -> panel "SDA"
#define PIN_TFT_DC      8    // GP8 (pin 11); swapped with CS on 2026-12-06 to match the re-soldered wiring
#define PIN_TFT_CS      7    // GP7 (pin 10)
#define PIN_TFT_RST     6    // panel "RES"
#define PIN_TFT_BL      22   // backlight (PWM), not wired
#define PIN_BTN_LEFT    12
#define PIN_BTN_UP      13
#define PIN_BTN_RIGHT   14
#define PIN_BTN_A       15
#define PIN_BTN_DOWN    16
#define PIN_BTN_B       17
#define PIN_BTN_SELECT  18
#define PIN_BTN_START   19
#define PIN_AUDIO       20
#define PIN_AUDIO_B     21   // piezo's other lead (bridge drive, 2026-12-06); was GND
#define PIN_SMPS_PS     23   // Pico 2 regulator power-save pin (low = PFM, efficient)
#define PIN_VBUS_SENSE  24   // high when USB power is present
#define BATT_DIODE_MV   250  // Schottky drop between charger OUT+ and VSYS: cell = VSYS + this (estimate; calibrate vs a meter)
#define PIN_CHARGING    10   // 4056 charger CHRG (open drain, low while charging); pull-up, unwired = not charging
#define STANDBY_MS      60000   // menu only: screen off after this long without a button press
#define PIN_VSYS_ADC    29   // VSYS / 3
#define ADC_VSYS_INPUT  3

// ---- Display: 2.01" 240x296 IPS TFT, JD9853 controller, 4-wire SPI ----
// Native panel is portrait 240x296; TFT_LANDSCAPE rotates it to 296x240.
#ifndef TFT_LANDSCAPE
#define TFT_LANDSCAPE   1
#endif
#if TFT_LANDSCAPE
#define TFT_W           296
#define TFT_H           240
#else
#define TFT_W           240
#define TFT_H           296
#endif
// Panel RAM offsets for the active area inside the controller's 240x320 RAM (adjustable over
// serial with "tft xofs/yofs", saved in settings).
#if TFT_LANDSCAPE
#define TFT_DEFAULT_XOFS    24   // rot 3 (flipped mount): visible window starts 24 columns into GRAM
#define TFT_DEFAULT_YOFS 0
#else
#define TFT_DEFAULT_XOFS 0
#define TFT_DEFAULT_YOFS 0
#endif
#define SPI_FAST_HZ     42500000     // highest clk_peri/even divider <= this: 41.7 MHz at 250 MHz (/6)
#define SPI_SAFE_HZ     21250000

// ---- Flash layout (offsets from start of flash; XIP base 0x10000000) ----
#define FLASH_TOTAL         (4u * 1024 * 1024)
#define FW_REGION_SIZE      0x80000u             // 0x10000000-0x1007FFFF (512 KB; build.sh checks the image fits)
#define PACK_OFFSET         0x80000u             // 0x10080000
#define PACK_MAX_SIZE       0x340000u            // up to 0x103BFFFF (3328 KB)
#define SAVE_OFFSET         0x3C0000u            // 0x103C0000
#define SAVE_AREA_SIZE      0x40000u             // 256 KB
#define XIP_PTR(off)        ((const uint8_t *)(0x10000000u + (off)))

// ---- Audio ----
#define AUDIO_RATE_HZ       24000                // must match AUDIO_SAMPLE_RATE for minigb_apu
#define AUDIO_CARRIER_HZ    100000               // PWM carrier target (inaudible)

// ---- Emulation timing ----
// minigb_apu makes AUDIO_SAMPLES (=401) samples per frame at 24 kHz, so pace frames at
// 401/24000 s = 16708.33 us (59.85 fps, within 0.2% of real DMG 59.73 fps).
#define FRAME_US_X3         50125                // 3 * 16708.33 us
