#ifndef GAMEBOY_H
#define GAMEBOY_H

#include "cpu.h"
#include "flags.h"
#include "memory.h"
#include "instructions.h"
#include "ppu.h"

typedef struct {
    CPU cpu;
    Memory mem;

    PPU ppu;

    uint8_t running;
} GameBoy;

int gameboy_init(GameBoy* gb, const char* rom_filename);
void gameboy_run(GameBoy* gb);

#endif