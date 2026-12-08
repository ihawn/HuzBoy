cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board type")
set(PICO_PLATFORM rp2350-arm-s CACHE STRING "Platform")
include(pico_sdk_import.cmake)

project(picoboy C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(PEANUT ${CMAKE_CURRENT_LIST_DIR}/deps/Peanut-GB)
set(WALNUT ${CMAKE_CURRENT_LIST_DIR}/deps/Walnut-CGB)
set(PMINI ${CMAKE_CURRENT_LIST_DIR}/deps/pokemini)
set(PMLRC ${PMINI}/libretro/libretro-common)

# PokeMini core (GPL-3) as its own library: its own defines, and its malloc/free go to the
# firmware's arena (src/pm.c), not the heap.
add_library(pokemini_core STATIC
    ${PMINI}/freebios/freebios.c
    ${PMINI}/source/CommandLine.c
    ${PMINI}/source/Hardware.c
    ${PMINI}/source/Joystick.c
    ${PMINI}/source/MinxAudio.c
    ${PMINI}/source/MinxColorPRC.c
    ${PMINI}/source/MinxCPU_CE.c
    ${PMINI}/source/MinxCPU_CF.c
    ${PMINI}/source/MinxCPU_SP.c
    ${PMINI}/source/MinxCPU_XX.c
    ${PMINI}/source/MinxCPU.c
    ${PMINI}/source/MinxIO.c
    ${PMINI}/source/MinxIRQ.c
    ${PMINI}/source/MinxLCD.c
    ${PMINI}/source/MinxPRC.c
    ${PMINI}/source/MinxTimers.c
    ${PMINI}/source/PMCommon.c
    ${PMINI}/source/PokeMini.c
    ${PMLRC}/streams/memory_stream.c
    ${PMLRC}/string/stdstring.c
    src/pm_compat.c
)
target_include_directories(pokemini_core PUBLIC ${PMINI}/source ${PMINI}/freebios ${PMINI}/resource ${PMLRC}/include)
target_compile_definitions(pokemini_core PUBLIC PERFORMANCE MINX_AUDIOFREQ=24000)
target_compile_definitions(pokemini_core PRIVATE __LIBRETRO__ malloc=pm_malloc free=pm_free)
target_compile_options(pokemini_core PRIVATE -O3 -w "$<$<COMPILE_LANGUAGE:C>:SHELL:-include ${CMAKE_CURRENT_LIST_DIR}/src/pm_prefix.h>")

# NES core: InfoNES from pico-infones (GPL-3), C++. Mapper subset in src/nes_mappers.cpp.
set(INFONES ${CMAKE_CURRENT_LIST_DIR}/deps/pico-infones/infones)
add_library(infones_core STATIC
    ${INFONES}/InfoNES.cpp
    ${INFONES}/InfoNES_pAPU.cpp
    ${INFONES}/K6502.cpp
    src/nes_mappers.cpp
    src/nes.cpp
)
target_include_directories(infones_core PUBLIC ${INFONES} src/nes_stub src)
target_compile_options(infones_core PRIVATE -O2 -w -fno-exceptions -fno-rtti)
target_link_libraries(infones_core PRIVATE pico_stdlib)

add_executable(picoboy
    src/main.c
    src/ui.c
    src/game.c
    src/emu.c
    src/display.c
    src/gfx.c
    src/audio.c
    src/input.c
    src/storage.c
    src/power.c
    src/pm.c
    ${PEANUT}/examples/sdl2/minigb_apu/minigb_apu.c
)


target_include_directories(picoboy PRIVATE
    src
    ${WALNUT}
    ${PEANUT}/examples/sdl2/minigb_apu
)
set_source_files_properties(src/emu.c PROPERTIES COMPILE_OPTIONS "-fno-strict-aliasing;-Wno-unused-variable;-Wno-unused-but-set-variable")

target_compile_definitions(picoboy PRIVATE
    ENABLE_SOUND=1
    MINIGB_APU_AUDIO_FORMAT_S16SYS=1
    AUDIO_SAMPLE_RATE=24000
    PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=0
    PICO_FLASH_SIZE_BYTES=4194304
    PICO_STACK_SIZE=0x1000          # core 0: all of SCRATCH_Y (screen buffers are static, not on the stack)
    PICO_CORE1_STACK_SIZE=0x1000
)
if (DEFINED SYS_CLOCK_KHZ)
    target_compile_definitions(picoboy PRIVATE SYS_CLOCK_KHZ=${SYS_CLOCK_KHZ})
endif()

target_compile_options(picoboy PRIVATE -O3 -Wall -Wno-unused-function)

target_link_libraries(picoboy
    pokemini_core
    infones_core
    pico_stdlib
    pico_multicore
    pico_low_power
    pico_aon_timer
    hardware_pio
    hardware_spi
    hardware_dma
    hardware_pwm
    hardware_adc
    hardware_flash
    hardware_clocks
    hardware_vreg
    hardware_timer
)

# Whole firmware runs from SRAM: the XIP cache then serves only ROM reads, flash writes
# and BOOTSEL polling never pull code out from under a core.
pico_set_binary_type(picoboy copy_to_ram)
pico_add_linker_script_override_path(picoboy ${CMAKE_CURRENT_LIST_DIR}/ld)
pico_enable_stdio_usb(picoboy 1)
pico_enable_stdio_uart(picoboy 0)
pico_set_program_name(picoboy "PicoBoy")
pico_set_program_version(picoboy "1.0.0")
pico_add_extra_outputs(picoboy)
