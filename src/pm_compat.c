// Stand-ins for the libretro-common file and path calls the PokeMini core references.
// The firmware never loads files: ROM, BIOS and EEPROM come from flash (see pm.c).
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
typedef struct RFILE RFILE;
RFILE *filestream_open(const char *path, unsigned mode, unsigned hints) { (void)path; (void)mode; (void)hints; return NULL; }
int64_t filestream_read(RFILE *s, void *d, int64_t len) { (void)s; (void)d; (void)len; return -1; }
int64_t filestream_write(RFILE *s, const void *d, int64_t len) { (void)s; (void)d; (void)len; return -1; }
int filestream_close(RFILE *s) { (void)s; return 0; }
bool path_is_valid(const char *p) { (void)p; return false; }

// Video.c (scalers and palettes) is left out: the firmware reads LCDPixelsA directly.
int VidEnableHighcolor = 0;
void *PokeMini_VideoCurrent = NULL;
int PokeMini_VideoDepth = 0;
int PokeMini_SetVideo(void *videospec, int bpp, int filter, int lcdmode) { (void)videospec; (void)bpp; (void)filter; (void)lcdmode; return 1; }
