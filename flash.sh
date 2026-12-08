#!/usr/bin/env bash
# Flash the firmware over USB.
#   ./flash.sh          firmware only (games and saves are left alone)
#   ./flash.sh --init   first install: firmware + EMPTY ROM pack + blank save/settings area.
#                       This ERASES all saves and settings on the device.
# The Pico must be in BOOTSEL mode, or running PicoBoy over USB (it is rebooted into BOOTSEL).
set -euo pipefail
cd "$(dirname "$0")"
PT=deps/picotool-install/bin/picotool
[ -f out/picoboy.elf ] || ./build.sh
hint() { echo "No Pico 2 found. Plug in the PicoBoy over USB, or hold BOOTSEL while plugging it in, then retry." >&2; exit 1; }
"$PT" load -u -v out/picoboy.elf -f || hint
if [ "${1:-}" = "--init" ]; then
  "$PT" load -u -v out/rompack-empty.bin -t bin -o 0x10080000
  "$PT" load -v out/save_blank.bin -t bin -o 0x103C0000
fi
"$PT" reboot >/dev/null 2>&1 || true   # -f already reboots a running device back to the app
