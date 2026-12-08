#include "storage.h"
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include "config.h"
#include "audio.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/flash.h"
#include "hardware/sync.h"

settings_t settings;
const uint8_t contrast_levels[5] = {24, 56, 110, 180, 255};   // backlight PWM

static bool core1_running;
void storage_set_core1_running(bool running) { core1_running = running; }

uint32_t crc32_calc(const void *data, uint32_t len) {
    const uint8_t *p = data;
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// ---------------- Flash writes ----------------
// Pauses core 1 (multicore lockout) and disables interrupts on core 0 for the erase and
// program. All code runs from RAM, and the audio is parked first so stale samples can't
// loop while the CPU is busy.
static void flash_op(uint32_t off, const uint8_t *data, uint32_t len, bool erase) {
    audio_silence();
    if (core1_running) multicore_lockout_start_blocking();
    uint32_t ints = save_and_disable_interrupts();
    if (erase) flash_range_erase(off, len);
    flash_range_program(off, data, len);
    restore_interrupts(ints);
    if (core1_running) multicore_lockout_end_blocking();
}

static uint8_t sector_buf[FLASH_SECTOR_SIZE];

// Rewrites a 4 KB sector only if its content differs. Returns 1 if written.
static int write_sector_if_changed(uint32_t off, const uint8_t *data4k) {
    if (memcmp(XIP_PTR(off), data4k, FLASH_SECTOR_SIZE) == 0) return 0;
    flash_op(off, data4k, FLASH_SECTOR_SIZE, true);
    return 1;
}

// ---------------- ROM pack ----------------
static const pack_header_t *hdr;
static const pack_entry_t *table;
static bool valid;
static int count;
static const uint8_t *pm_bios;
static uint8_t order[256];

static int ci_cmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int ca = toupper((unsigned char)*a), cb = toupper((unsigned char)*b);
        if (ca != cb || !ca) return ca - cb;
    }
}

static void pack_scan(void) {
    hdr = (const pack_header_t *)XIP_PTR(PACK_OFFSET);
    table = (const pack_entry_t *)(XIP_PTR(PACK_OFFSET) + sizeof(pack_header_t));
    valid = false;
    count = 0;
    if (memcmp(hdr->magic, "PBPK", 4) != 0 || hdr->version != 1) return;
    if (hdr->total_size > PACK_MAX_SIZE || hdr->count > 255) return;
    uint32_t tbytes = (uint32_t)hdr->count * sizeof(pack_entry_t);
    if (crc32_calc(table, tbytes) != hdr->table_crc) return;
    for (int i = 0; i < hdr->count; i++) {
        const pack_entry_t *e = &table[i];
        if (e->offset + e->size > hdr->total_size || e->size < 0x150) return;
    }
    valid = true;
    pm_bios = NULL;
    for (int i = 0; i < hdr->count; i++) {
        if (table[i].system == SYS_PM_BIOS) {
            if (table[i].size == 4096) pm_bios = XIP_PTR(PACK_OFFSET) + table[i].offset;
        } else if (table[i].system == SYS_GB || table[i].system == SYS_PM || table[i].system == SYS_NES) {
            order[count++] = (uint8_t)i;
        }
    }
    // insertion sort by title (the packer already sorts; this keeps the menu right regardless)
    for (int i = 1; i < count; i++) {
        uint8_t v = order[i];
        int j = i - 1;
        while (j >= 0 && ci_cmp(table[order[j]].title, table[v].title) > 0) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = v;
    }
}

bool pack_valid(void) { return valid; }
int pack_count(void) { return count; }
const pack_entry_t *pack_entry(int i) { return (i >= 0 && i < count) ? &table[order[i]] : NULL; }
const uint8_t *pack_rom(const pack_entry_t *e) { return XIP_PTR(PACK_OFFSET) + e->offset; }
const uint8_t *pack_pm_bios(void) { return pm_bios; }
uint32_t pack_bytes_used(void) { return valid ? hdr->total_size : 0; }

// ---------------- Settings (sector 0 of the save area) ----------------
typedef struct __attribute__((packed)) {
    uint32_t magic;         // 'PBST'
    uint16_t version;
    uint16_t length;
    settings_t s;
    uint32_t crc;
} settings_rec_t;
#define SETTINGS_MAGIC 0x54534250u   // "PBST"

static void settings_defaults(void) {
    settings.mode = 0;       // Fit
    settings.volume = 2;
    settings.contrast = 2;
    settings.status_bar = 0;
    settings.i2c_safe = 0;
    settings.tft_rot = 3;   // panel mount after the 2026-12-06 re-solder
    settings.tft_xofs = TFT_DEFAULT_XOFS;
    settings.tft_yofs = TFT_DEFAULT_YOFS;
    settings.tft_inv = 0;
    settings.tft_bgr = 1;
}

void settings_load(void) {
    const settings_rec_t *r = (const settings_rec_t *)XIP_PTR(SAVE_OFFSET);
    settings_defaults();
    if (r->magic != SETTINGS_MAGIC || r->version != 2 || r->length != sizeof(settings_t)) return;
    if (crc32_calc(&r->s, sizeof(settings_t)) != r->crc) return;
    settings = r->s;
    if (settings.mode > 2) settings.mode = 0;
    if (settings.volume < -1 || settings.volume > 4) settings.volume = 2;
    if (settings.contrast > 4) settings.contrast = 2;
    settings.status_bar = settings.status_bar ? 1 : 0;
    settings.i2c_safe = settings.i2c_safe ? 1 : 0;
    settings.tft_rot &= 3;
    settings.tft_inv &= 1;
    settings.tft_bgr &= 1;
}

bool settings_save(void) {
    memset(sector_buf, 0xFF, sizeof sector_buf);
    settings_rec_t r = {SETTINGS_MAGIC, 2, sizeof(settings_t), settings, 0};
    r.crc = crc32_calc(&settings, sizeof(settings_t));
    memcpy(sector_buf, &r, sizeof r);
    int w = write_sector_if_changed(SAVE_OFFSET, sector_buf);
    if (w) printf("save: settings written\n");
    return true;
}

// ---------------- Cart RAM saves ----------------
// Sector 1: directory of 128 x 32-byte entries, appended in place (no erase needed).
// Sectors 2..63: save data, allocated contiguously.
typedef struct __attribute__((packed)) {
    uint32_t magic;          // 'PBSV'
    char title[17];
    uint8_t reserved;
    uint16_t gchk;
    uint16_t start;          // sector index within the save area
    uint16_t nsect;
    uint32_t size;
} dirent_t;                  // 32 bytes
#define DIR_MAGIC     0x56534250u   // "PBSV"
#define DIR_OFFSET    (SAVE_OFFSET + FLASH_SECTOR_SIZE)
#define DIR_ENTRIES   (FLASH_SECTOR_SIZE / sizeof(dirent_t))
#define DATA_FIRST    2u
#define AREA_SECTORS  (SAVE_AREA_SIZE / FLASH_SECTOR_SIZE)

static const dirent_t *dir(void) { return (const dirent_t *)XIP_PTR(DIR_OFFSET); }

static int dir_find(const char *title, uint16_t gchk, int *free_slot, uint32_t *next_sector) {
    const dirent_t *d = dir();
    int found = -1;
    uint32_t next = DATA_FIRST;
    *free_slot = -1;
    for (uint32_t i = 0; i < DIR_ENTRIES; i++) {
        if (d[i].magic == 0xFFFFFFFFu) { *free_slot = (int)i; break; }
        if (d[i].magic != DIR_MAGIC) continue;
        if (d[i].start + d[i].nsect > next) next = d[i].start + d[i].nsect;
        if (d[i].gchk == gchk && strncmp(d[i].title, title, 17) == 0) found = (int)i;
    }
    *next_sector = next;
    return found;
}

bool save_load(const char *title, uint16_t gchk, uint8_t *ram, uint32_t size) {
    int free_slot;
    uint32_t next;
    int i = dir_find(title, gchk, &free_slot, &next);
    if (i < 0) return false;
    const dirent_t *e = &dir()[i];
    uint32_t n = e->size < size ? e->size : size;
    memcpy(ram, XIP_PTR(SAVE_OFFSET + (uint32_t)e->start * FLASH_SECTOR_SIZE), n);
    return true;
}

int save_write(const char *title, uint16_t gchk, const uint8_t *ram, uint32_t size) {
    if (size == 0) return 0;
    uint32_t nsect = (size + FLASH_SECTOR_SIZE - 1) / FLASH_SECTOR_SIZE;
    int free_slot;
    uint32_t next;
    int i = dir_find(title, gchk, &free_slot, &next);
    const dirent_t *e = i >= 0 ? &dir()[i] : NULL;
    if (!e || e->nsect < nsect) {
        // allocate a new slot (an old, smaller one is left behind)
        if (free_slot < 0 || next + nsect > AREA_SECTORS) {
            printf("save: no space for %s (%lu bytes)\n", title, (unsigned long)size);
            return -1;
        }
        dirent_t ne;
        memset(&ne, 0, sizeof ne);
        ne.magic = DIR_MAGIC;
        strncpy(ne.title, title, 16);
        ne.title[16] = 0;
        ne.gchk = gchk;
        ne.start = (uint16_t)next;
        ne.nsect = (uint16_t)nsect;
        ne.size = size;
        uint32_t ent_off = DIR_OFFSET + (uint32_t)free_slot * sizeof(dirent_t);
        uint32_t page_off = ent_off & ~(uint32_t)(FLASH_PAGE_SIZE - 1);
        static uint8_t page[FLASH_PAGE_SIZE];
        memcpy(page, XIP_PTR(page_off), FLASH_PAGE_SIZE);
        memcpy(page + (ent_off - page_off), &ne, sizeof ne);
        flash_op(page_off, page, FLASH_PAGE_SIZE, false);   // slot was erased (0xFF): program only
        i = free_slot;
        e = &dir()[i];
        printf("save: new slot for %s at sector %u (%u sectors)\n", title, ne.start, ne.nsect);
    }
    int written = 0;
    for (uint32_t s = 0; s < nsect; s++) {
        uint32_t chunk = size - s * FLASH_SECTOR_SIZE;
        if (chunk > FLASH_SECTOR_SIZE) chunk = FLASH_SECTOR_SIZE;
        memset(sector_buf, 0xFF, sizeof sector_buf);
        memcpy(sector_buf, ram + s * FLASH_SECTOR_SIZE, chunk);
        written += write_sector_if_changed(SAVE_OFFSET + ((uint32_t)e->start + s) * FLASH_SECTOR_SIZE, sector_buf);
    }
    return written;
}

uint32_t save_bytes_used(void) {
    int free_slot;
    uint32_t next;
    dir_find("", 0, &free_slot, &next);
    return (next - DATA_FIRST) * FLASH_SECTOR_SIZE;
}

uint32_t save_bytes_total(void) { return (AREA_SECTORS - DATA_FIRST) * FLASH_SECTOR_SIZE; }

void storage_init(void) {
    pack_scan();
    settings_load();
}
