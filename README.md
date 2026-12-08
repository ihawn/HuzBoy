# HuzBoy

NES, Game Boy / Game Boy Color and Pokémon Mini emulator firmware for a DIY Raspberry Pi
Pico 2 (RP2350) handheld: InfoNES, Walnut-CGB and PokeMini cores, a 2.01" 240x296 JD9853 IPS
TFT over SPI, piezo audio, games and saves in flash. Runs at 250 MHz (core 1.20 V).

The overview, pins and controls are current; other sections (clock benchmarks, display
modes, OLED notes) still describe the original 128x64 OLED Game Boy build.

Dependencies are not vendored: `build.sh` fetches each one at a pinned commit into `deps/`
and applies the small changes in `patches/`. No game ROMs or BIOS files are included.

## Quick start

    ./build.sh            # fetches deps into ./deps if missing, builds everything into out/
    ./flash.sh --init     # FIRST INSTALL ONLY: firmware + empty ROM pack + blank saves (erases saves!)
    ./flash.sh            # later firmware updates: games and saves are kept
    ./add_roms.sh         # pack roms/*.nes, *.gb, *.gbc, *.min and write only the ROM pack region

The scripts reboot a running PicoBoy into BOOTSEL over USB by themselves. If the Pico
doesn't show up, hold BOOTSEL while plugging in USB and run the script again.

Clock: default **250 MHz** (needed for GBC/NES at full speed). OLED-era figures follow. Benchmark (self-written worst-case cart that never HALTs, all 4
sound channels on, BG + window + 40 sprites): 150 MHz 58.0 fps, 160 MHz 61.8, 170 MHz 65.6,
180 MHz 69.5 (59.7 needed). Real games at 170 MHz: Zelda ~72% of the frame budget,
Pokemon Red 33-68%. Override with `SYS_CLOCK_KHZ=<kHz> ./build.sh`. Above 150 MHz the core
voltage is raised to 1.15 V. Only some
values are reachable from the 12 MHz crystal: 150, 160, 170, 180, 190, 200, 210, 220, ...
(not 155/175/185). An unreachable value falls back to 150 MHz instead of crashing.

## Adding games

1. Copy `.gb` (Game Boy) or `.min` (Pokémon Mini) files into `roms/`. The file name is the
   Pokémon Mini game's name in the menu. A 4 KB `.min` is used as the Pokémon Mini BIOS;
   without one the core's free BIOS is used.
2. Run `./add_roms.sh`.

The packer uses the cartridge-header title, skips Game Boy Color-only carts (header byte
0x143 = 0xC0) and bad header checksums with a warning, and refuses to write a pack larger
than 3328 KB. Remove games by deleting them from `roms/` and running it again (an empty
`roms/` gives an empty pack). Games that don't fit can wait in `roms-extra/`.

Saves are keyed by cartridge title + global checksum, so they survive adding, removing
or reordering games.

## Pins

| Function | GPIO | Notes |
|---|---|---|
| TFT SCK ("SCL") | GP2 | SPI0, 41.7 MHz |
| TFT MOSI ("SDA") | GP3 | SPI0 |
| TFT RES | GP6 | |
| TFT CS | GP7 | |
| TFT DC | GP8 | |
| TFT BL | GP22 | PWM, optional (not wired yet) |
| Charger CHRG | GP10 | 4056 CHRG, open drain, low while charging (optional) |
| Left / Up / Right / A | GP12 / 13 / 14 / 15 | active low, internal pull-ups |
| Down / B / Select / Start | GP16 / 17 / 18 / 19 | |
| Piezo | GP20 + GP21 | bridge drive (antiphase PWM), 220 ohm in series |
| VBUS sense | GP24 | USB present |
| VSYS sense | GP29 / ADC3 | battery voltage (VSYS / 3, plus the charger diode drop) |
| Power button | BOOTSEL | read via the flash CS pin |

## Flash layout (4 MB)

| Range | Size | Use |
|---|---|---|
| 0x10000000-0x1007FFFF | 512 KB | firmware (about 255 KB used, incl. a 64 KB benchmark cart; build.sh refuses an image past 512 KB) |
| 0x10080000-0x103BFFFF | 3328 KB | ROM pack: 32-byte header, 64-byte entries, ROMs 256-byte aligned |
| 0x103C0000-0x103FFFFF | 256 KB | sector 0 settings, sector 1 save directory, sectors 2-63 cart RAM (248 KB) |

Saves only rewrite 4 KB sectors whose contents changed. Flash writes pause core 1
(multicore lockout) and disable interrupts.

## Controls

- In game: **Start + Select + Right + Down** together quits to the menu.
- In the menu: the screen sleeps after 60 s without a button press; any button wakes it.

- Menus: Up/Down move (hold to repeat), A select, B back. Left/Right change settings.
- In game: hold **Select+Start 1 s** for the pause menu (resume, display mode, volume, save now, exit).
- Window mode: **Select + D-pad** pans the 128x64 view around the 160x144 screen.
- Button test: hold **Select+Start 2 s** to leave.
- **Hold BOOTSEL ~1 s** to power off (saves first). Hold ~1 s again to power on; the game
  continues exactly where it was. Plugging in USB while holding BOOTSEL still enters the
  normal USB flashing mode.
- Hold **B while powering on** to force 400 kHz I2C (if the screen shows garbage at 1 MHz).

## Pokémon Mini

- Core: PokeMini (libretro version, GPL-3), its code and tables run from flash (XIP); the rest
  of the firmware runs from SRAM. ROMs are read in place from the pack, never copied.
- Screen: the PM's 96x64 LCD shown 1:1, centred. Its flicker greys are shown as dithered shades.
- Speed at 170 MHz: 38-53% of the 72 Hz frame budget (Party Mini, Shock Tetris, Psychic Seeds,
  Galactix, Frank the Fruit Fly).
- Buttons: A = A, B = B, Start = C, Select = shake, D-pad = D-pad. Hold Select+Start 1 s
  for the pause menu as on the Game Boy.
- Saves: the 8 KB EEPROM is saved like GB cart RAM (5 s after the game stops writing, on exit,
  power-off and from the pause menu). On exit the core holds the power key until the game halts,
  so it finishes its own EEPROM writes first.
- No real-time clock on the Pico: games that read the PM clock start at the power-on time.

## Display modes

- **Fit** (default): 2x2 average to 80x72, 4 rows cropped top and bottom, centred. With the
  status bar on, battery/mode/fps go in the empty side gutters of the yellow band.
- **Squash**: full 128x64, aspect distorted. No status bar.
- **Window**: 1:1 pixels, pannable. With the status bar on, the game uses the blue 128x48 area.

Shades are converted with a 4x4 Bayer ordered dither.

## Serial debug (USB CDC)

`python3 tools/serial_cmd.py info dump` or any terminal on /dev/ttyACM0. Boot prints clock,
display address and I2C speed. In game it prints fps and emulation time every 2 s, and all
button events. Commands: `info`, `dump` (ASCII screen), `games`, `press a+b [ms]`,
`run <n>`, `bench [frames]`, `off`, `sleeptest [cycles]`, `i2c 400|1000`, `reboot`, `bootsel`.

## Third-party code

Walnut-CGB (MIT), minigb_apu from Peanut-GB (MIT), InfoNES via pico-infones (GPL), PokeMini (GPL-3, so the combined firmware binary is GPL-3),
Pico SDK and pico-examples PIO I2C (BSD-3), Adafruit GFX 5x7 font (BSD). `tools/make_bench_rom.py` builds a tiny self-written benchmark cart; no
commercial ROMs are included or downloaded.

## Power notes

- Sleep is RP2350 DORMANT with the always-on timer waking every 200 ms to check BOOTSEL.
  Not measured (no meter): estimated 3-4 mA total from Raspberry Pi's pico_low_power figures
  for Pico 2 (3.3 mA dormant) plus the wake checks. The deeper P-state (~0.25 mA) reboots
  on wake, so it can't resume a game in place; it would be the next step for standby life.
- Audio carrier is ~100 kHz rather than higher: a piezo is a capacitor and every PWM edge
  costs C*V^2 of energy. Audio stops and GP20 goes LOW after ~1 s of silence or on mute.
- OLED is power-cut via GP2 when off, and the I2C pins are floated so the module isn't
  back-powered.
