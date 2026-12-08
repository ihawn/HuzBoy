// Force-included into the PokeMini core build: libretro-common wants PRId64 etc.
#pragma once
#include <inttypes.h>
#ifndef PRId64
#define PRId64 "lld"
#define PRIu64 "llu"
#endif
