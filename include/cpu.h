#ifndef CPU_H
#define CPU_H

#include <stdint.h>
#include "timer.h"

typedef struct {
    uint8_t a;
    uint8_t f;
    uint8_t b;
    uint8_t c;
    uint8_t d;
    uint8_t e;
    uint8_t h;
    uint8_t l;

    uint16_t sp; 
    uint16_t pc;

    uint8_t ime; 
    uint8_t ime_enable_pending; // counts down for delayed EI (set to 2 on EI; enable when reaches 0)
    int cycles;
    uint8_t halted;

    Timer timer;
    uint8_t IF;          
    uint8_t IE;          // Interrupt Enable register (0xFFFF)
} CPU;

uint16_t get_af(CPU* cpu);
uint16_t get_bc(CPU* cpu);
uint16_t get_de(CPU* cpu);
uint16_t get_hl(CPU* cpu);

void set_af(CPU* cpu, uint16_t val);
void set_bc(CPU* cpu, uint16_t val);
void set_de(CPU* cpu, uint16_t val);
void set_hl(CPU* cpu, uint16_t val);

void cpu_init(CPU* cpu);

#endif
