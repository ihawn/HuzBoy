#!/usr/bin/env bash
# Repack every .gb and .min in roms/ and write ONLY the ROM pack region (0x10080000-0x103BFFFF).
# Firmware and saves are left untouched. Works with an empty roms/ folder (removes all games).
set -euo pipefail
cd "$(dirname "$0")"
PT=deps/picotool-install/bin/picotool
mkdir -p roms out
python3 tools/pack_roms.py roms out/rompack.bin
hint() { echo "No Pico 2 found. Plug in the PicoBoy over USB, or hold BOOTSEL while plugging it in, then retry." >&2; exit 1; }
"$PT" load -u -v out/rompack.bin -t bin -o 0x10080000 -f || hint
"$PT" reboot >/dev/null 2>&1 || true   # -f already reboots a running device back to the app
