// ROM pack (read-only, XIP) and save/settings area in flash.
#pragma once
#include <stdint.h>
#include <stdbool.h>

// Must match tools/pack_roms.py.
enum { SYS_GB = 0, SYS_PM = 1, SYS_PM_BIOS = 2, SYS_NES = 3 };
typedef struct __attribute__((packed)) {
    char magic[4];          // "PBPK"
    uint16_t version;       // 1
    uint16_t count;
    uint32_t total_size;    // header + table + ROM data
    uint32_t table_crc;     // CRC-32 of the entry table
    uint8_t reserved[16];
} pack_header_t;            // 32 bytes

typedef struct __attribute__((packed)) {
    uint32_t offset;        // from the start of the pack
    uint32_t size;
    uint32_t ram_size;      // cart RAM bytes from the header (MBC2: 512)
    uint16_t global_checksum;
    uint8_t header_checksum;
    uint8_t cart_type;      // GB: header 0x147. NES: mapper number
    uint8_t rom_size_code;  // GB: header 0x148. PM: log2 of the ROM's address space
    uint8_t ram_size_code;
    uint8_t cgb_flag;       // GB: header 0x143. PM: unused
    uint8_t system;         // SYS_GB, SYS_PM, SYS_PM_BIOS (hidden), SYS_NES
    char title[17];         // cartridge title, NUL terminated
    char name[27];          // file name stem (truncated), NUL terminated
} pack_entry_t;             // 64 bytes

typedef struct {
    uint8_t mode;           // MODE_FIT / MODE_SQUASH / MODE_WINDOW
    int8_t volume;          // -1 mute, 0..4
    uint8_t contrast;       // 0..4 index
    uint8_t status_bar;     // 0/1
    uint8_t i2c_safe;       // 1 = slow display SPI (42.5 MHz instead of 85)
    uint8_t tft_rot;        // 0/1: rotate the picture 180 degrees
    int8_t tft_xofs;        // panel RAM offsets (bring-up, serial "tft" command)
    int8_t tft_yofs;
    uint8_t tft_inv;        // 1 = INVON (IPS panels usually need it)
    uint8_t tft_bgr;        // 1 = BGR subpixel order
} settings_t;

extern settings_t settings;
extern const uint8_t contrast_levels[5];

void storage_init(void);
void storage_set_core1_running(bool running);

bool pack_valid(void);
int pack_count(void);
const pack_entry_t *pack_entry(int i);        // alphabetical order
const uint8_t *pack_rom(const pack_entry_t *e);
uint32_t pack_bytes_used(void);
const uint8_t *pack_pm_bios(void);              // Nintendo BIOS from the pack, or NULL (free BIOS)

void settings_load(void);
bool settings_save(void);                     // writes only if changed

bool save_load(const char *title, uint16_t gchk, uint8_t *ram, uint32_t size);
int save_write(const char *title, uint16_t gchk, const uint8_t *ram, uint32_t size);  // sectors written, <0 on error
uint32_t save_bytes_used(void);
uint32_t save_bytes_total(void);

uint32_t crc32_calc(const void *data, uint32_t len);
