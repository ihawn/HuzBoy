// NES mapper subset for the PicoBoy (replaces deps/pico-infones/infones/InfoNES_Mapper.cpp, which
// compiles ~130 mappers plus a 40 KB Disk System buffer). Keep in sync with NES_MAPPERS in
// tools/pack_roms.py.
#include "InfoNES.h"
#include "InfoNES_System.h"
#include "InfoNES_Mapper.h"
#include "K6502.h"
#include <pico.h>

BYTE DRAM[1];   // Disk System RAM: only mapper 235 uses it, not compiled in

struct MapperTable_tag MapperTable[] = {
    {0, Map0_Init},
    {1, Map1_Init},
    {2, Map2_Init},
    {3, Map3_Init},
    {4, Map4_Init},
    {7, Map7_Init},
    {9, Map9_Init},
    {10, Map10_Init},
    {11, Map11_Init},
    {66, Map66_Init},
    {71, Map71_Init},
    {-1, NULL}};

#include "mapper/InfoNES_Mapper_000.cpp"
#include "mapper/InfoNES_Mapper_001.cpp"
#include "mapper/InfoNES_Mapper_002.cpp"
#include "mapper/InfoNES_Mapper_003.cpp"
#include "mapper/InfoNES_Mapper_004.cpp"
#include "mapper/InfoNES_Mapper_007.cpp"
#include "mapper/InfoNES_Mapper_009.cpp"
#include "mapper/InfoNES_Mapper_010.cpp"
#include "mapper/InfoNES_Mapper_011.cpp"
#include "mapper/InfoNES_Mapper_066.cpp"
#include "mapper/InfoNES_Mapper_071.cpp"
