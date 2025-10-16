#ifndef MEMORY_H
#define MEMORY_H

#include <stdint.h>
#include <stddef.h>
#include "timer.h" // Add timer.h for Timer struct

struct PPU;
struct CPU;

typedef struct Memory {
  uint8_t data[0x10000];
  Timer* timer;
  uint8_t* IF; // Interrupt Flag register (0xFF0F)
  uint8_t* IE; // Interrupt Enable register (0xFFFF)
  struct PPU* ppu;
  struct CPU* cpu; // back-reference to parent CPU (for CGB-specific registers)

  uint8_t* rom_data;
  size_t rom_size;
  uint16_t rom_bank_count;
  uint8_t cart_type;

  uint8_t rom_bank_low5;
  uint8_t rom_bank_high2;
  uint8_t banking_mode; // 0 = ROM banking, 1 = RAM banking
  uint16_t current_rom_bank;   // mapped at 0x4000-0x7FFF
  uint16_t current_rom_bank0;  // mapped at 0x0000-0x3FFF when banking_mode == 1

  uint8_t ram_enabled;
  uint8_t ram_bank;
  uint8_t ram_bank_count;
  uint8_t* ext_ram;
  size_t ram_size;

  uint8_t apu_power;
  int32_t apu_ch1_cycles;
  int32_t apu_ch2_cycles;
} Memory;

// Initialize memory and set pointers to CPU so reads/writes can map registers
void memory_init(Memory* RAM, struct CPU* cpu);
void memory_set_ppu(Memory* RAM, struct PPU* ppu);
uint8_t read_memory_byte(Memory* RAM, uint16_t address);
void write_memory_byte(Memory* RAM, uint16_t address, uint8_t value);
uint16_t read_memory_word(Memory* RAM, uint16_t address);
void write_memory_word(Memory* RAM, uint16_t address, uint16_t value);
int load_rom(Memory* memory, const char* filename);
void memory_apu_step(Memory* RAM, uint16_t cycles);

extern int gb_current_test;
extern int gb_trigger_debug;

#endif /* ifndef MEMORY_H */
