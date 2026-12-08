#!/usr/bin/env bash
# Build the PicoBoy firmware, an empty ROM pack, a ROM pack from roms/, and a blank save area.
#   ./build.sh                         250 MHz (default)
#   SYS_CLOCK_KHZ=200000 ./build.sh    other clock
set -euo pipefail
cd "$(dirname "$0")"
D=$PWD/deps
# Toolchain/deps live in ./deps so nothing else on the machine changes.
[ -d "$D/pico-sdk" ] || { git clone -q --depth 1 -b 2.3.1 https://github.com/raspberrypi/pico-sdk "$D/pico-sdk"; git -C "$D/pico-sdk" submodule update --init --depth 1 -q lib/tinyusb; }
# fetch <dir> <url> <commit> [patch]: pinned checkout, our patch applied once (LF-normalised first)
fetch() {
  [ -d "$D/$1" ] && return 0
  git init -q "$D/$1" && git -C "$D/$1" remote add origin "$2"
  git -C "$D/$1" fetch -q --depth 1 origin "$3" && git -C "$D/$1" checkout -q FETCH_HEAD
  if [ -n "${4:-}" ]; then
    (cd "$D/$1" && grep '^+++ ' "$OLDPWD/patches/$4" | awk '{print $2}' | sed 's#^b/##' | xargs sed -i 's/\r$//' \
      && patch -s -p1 < "$OLDPWD/patches/$4")
  fi
}
fetch Peanut-GB https://github.com/deltabeard/Peanut-GB d0bcca771c83a2638c93a9ae61f3d51f226dc905 Peanut-GB.patch
fetch Walnut-CGB https://github.com/Mr-PauI/Walnut-CGB.git a42c186917516cc9c80515ceae1121600a071628
fetch pico-infones https://github.com/shuichitakano/pico-infones.git 41e7e829ca2c5c9bcbd66f80e7aa1edf21659cc7 pico-infones.patch
fetch pokemini https://github.com/libretro/PokeMini.git 132111b76343559860532a1ccc094f93f1ed5650
if [ ! -x "$D/picotool-install/bin/picotool" ]; then
  [ -d "$D/picotool" ] || git clone -q --depth 1 -b 2.3.1 https://github.com/raspberrypi/picotool "$D/picotool"
  cmake -S "$D/picotool" -B "$D/picotool/build" -DCMAKE_BUILD_TYPE=Release -DPICO_SDK_PATH="$D/pico-sdk" \
        -DCMAKE_INSTALL_PREFIX="$D/picotool-install" >/dev/null
  cmake --build "$D/picotool/build" -j"$(nproc)" >/dev/null && cmake --install "$D/picotool/build" >/dev/null
fi
export PICO_SDK_PATH=$D/pico-sdk
python3 tools/make_bench_rom.py src/bench_rom.h >/dev/null
extra=(-DSYS_CLOCK_KHZ="${SYS_CLOCK_KHZ:-250000}")
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -Dpicotool_DIR="$D/picotool-install/lib/cmake/picotool" "${extra[@]}" >/dev/null
cmake --build build -j"$(nproc)"
mkdir -p out roms
cp build/picoboy.elf build/picoboy.uf2 out/
# The firmware image must stay inside its 512 KB flash region (the ROM pack starts at 0x10080000).
end=$(arm-none-eabi-nm build/picoboy.elf | awk '$3=="__flash_binary_end"{print $1}')
if [ -n "$end" ] && [ $((16#$end)) -gt $((0x10080000)) ]; then
  echo "ERROR: firmware ends at 0x$end, past its region (0x10080000)" >&2; exit 1
fi
echo "firmware: $(( (16#${end:-10000000} - 0x10000000) / 1024 )) KB of 512 KB flash"
python3 tools/pack_roms.py /nonexistent out/rompack-empty.bin >/dev/null
python3 tools/pack_roms.py roms out/rompack.bin
python3 tools/make_blank.py out/save_blank.bin
echo "built: out/picoboy.elf out/picoboy.uf2 out/rompack.bin out/rompack-empty.bin out/save_blank.bin"
