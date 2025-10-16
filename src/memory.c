#include "memory.h"
#include "cpu.h"
#include "ppu.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

int gb_current_test = 0;
int gb_trigger_debug = 0;

static const int32_t APU_CH1_LENGTH_CYCLES = 20480;
static const int32_t APU_CH2_LENGTH_CYCLES = 512;

static int is_mbc1(const Memory* memory) {
  switch (memory->cart_type) {
    case 0x01: // MBC1
    case 0x02: // MBC1+RAM
    case 0x03: // MBC1+RAM+BATTERY
      return 1;
    default:
      return 0;
  }
}

static size_t ram_size_from_code(uint8_t code) {
  switch (code) {
    case 0x00: return 0;
    case 0x01: return 0x800;   // 2KB
    case 0x02: return 0x2000;  // 8KB
    case 0x03: return 0x8000;  // 32KB (4 banks 8KB)
    case 0x04: return 0x20000; // 128KB (16 banks)
    case 0x05: return 0x10000; // 64KB (8 banks)
    default:   return 0;
  }
}

static void mbc1_update_banks(Memory* memory) {
  static uint16_t prev_bank = 0xFFFF;
  static uint16_t prev_bank0 = 0xFFFF;
  if (memory->rom_bank_count == 0) {
    memory->current_rom_bank = 0;
    memory->current_rom_bank0 = 0;
    memory->ram_bank = 0;
    return;
  }

  uint16_t low = memory->rom_bank_low5 & 0x1F;
  if (low == 0) {
    low = 1;
  }

  uint16_t high = memory->rom_bank_high2 & 0x03;
  uint16_t bank = low;
  uint16_t bank0 = 0;

  if (memory->banking_mode == 0) {
    bank |= (high << 5);
    memory->ram_bank = 0;
  } else {
    bank0 = (high << 5);
    if (memory->ram_bank_count > 0) {
      memory->ram_bank = high % memory->ram_bank_count;
    } else {
      memory->ram_bank = 0;
    }
  }

  if (memory->rom_bank_count > 1) {
    bank %= memory->rom_bank_count;
    if (bank == 0) {
      bank = 1;
    }
  } else {
    bank = 0;
  }

  if (memory->rom_bank_count > 0) {
    bank0 %= memory->rom_bank_count;
  } else {
    bank0 = 0;
  }

  memory->current_rom_bank = bank;
  memory->current_rom_bank0 = bank0;

  if (bank != prev_bank || bank0 != prev_bank0) {
    printf("[MBC1] bank0=%u bank1=%u mode=%u low=%u high=%u\n",
           memory->current_rom_bank0, memory->current_rom_bank,
           memory->banking_mode, memory->rom_bank_low5, memory->rom_bank_high2);
    prev_bank = bank;
    prev_bank0 = bank0;
  }
}

void memory_init(Memory* RAM, CPU* cpu){
  memset(RAM, 0, sizeof(*RAM));
  RAM->cpu = cpu;
  RAM->timer = &cpu->timer;
  RAM->IF = &cpu->IF;
  RAM->IE = &cpu->IE;
  RAM->ppu = NULL;
  RAM->rom_bank_low5 = 1;
  RAM->current_rom_bank = 1;
  RAM->apu_power = 1;
  RAM->apu_ch1_cycles = 0;
  RAM->apu_ch2_cycles = 0;
  RAM->data[0xFF26] = 0x80;
  printf("Initialized empty RAM\n");
}

void memory_set_ppu(Memory* RAM, PPU* ppu) {
  RAM->ppu = ppu;
}

int load_rom(Memory* RAM, const char* filename) {
  FILE* file = fopen(filename, "rb");
  if (!file) {
    printf("Error: Could not open ROM file %s\n", filename);
    return 0;
  }

  fseek(file, 0, SEEK_END);
  long file_size = ftell(file);
  fseek(file, 0, SEEK_SET);

  if (file_size <= 0) {
    printf("Error: ROM file %s is empty\n", filename);
    fclose(file);
    return 0;
  }

  uint8_t* rom_buffer = (uint8_t*)malloc((size_t)file_size);
  if (!rom_buffer) {
    printf("Error: Out of memory allocating %ld bytes for ROM\n", file_size);
    fclose(file);
    return 0;
  }

  size_t bytes_read = fread(rom_buffer, 1, (size_t)file_size, file);
  fclose(file);

  if (bytes_read != (size_t)file_size) {
    printf("Error: Could not read ROM file completely\n");
    free(rom_buffer);
    return 0;
  }

  if (RAM->rom_data) {
    free(RAM->rom_data);
  }
  RAM->rom_data = rom_buffer;
  RAM->rom_size = bytes_read;

  RAM->cart_type = (bytes_read > 0x0147) ? RAM->rom_data[0x0147] : 0x00;

  size_t rom_banks = (bytes_read + 0x3FFF) / 0x4000;
  if (rom_banks == 0) {
    rom_banks = 1;
  }
  RAM->rom_bank_count = (uint16_t)rom_banks;
  RAM->rom_bank_low5 = 1;
  RAM->rom_bank_high2 = 0;
  RAM->banking_mode = 0;
  RAM->ram_enabled = 0;
  RAM->ram_bank = 0;

  uint8_t ram_size_code = (bytes_read > 0x0149) ? RAM->rom_data[0x0149] : 0x00;
  RAM->ram_size = ram_size_from_code(ram_size_code);

  if (RAM->ext_ram) {
    free(RAM->ext_ram);
    RAM->ext_ram = NULL;
  }

  if (RAM->ram_size > 0) {
    RAM->ext_ram = (uint8_t*)calloc(1, RAM->ram_size);
    if (!RAM->ext_ram) {
      printf("Warning: Failed to allocate %zu bytes for cartridge RAM\n", RAM->ram_size);
      RAM->ram_size = 0;
    }
  }

  if (RAM->ram_size == 0) {
    RAM->ram_bank_count = 0;
  } else if (RAM->ram_size <= 0x800) {
    RAM->ram_bank_count = 1;
  } else {
    RAM->ram_bank_count = (uint8_t)(RAM->ram_size / 0x2000); // 8KB per bank
  }

  mbc1_update_banks(RAM);

  // Mirror the initially mapped banks into the unified memory array for convenience/debugging.
  size_t copy_bank0 = bytes_read > 0x4000 ? 0x4000 : bytes_read;
  memcpy(&RAM->data[0x0000], RAM->rom_data, copy_bank0);

  size_t copy_bank1 = 0;
  if (bytes_read > 0x4000) {
    copy_bank1 = bytes_read - 0x4000;
    if (copy_bank1 > 0x4000) {
      copy_bank1 = 0x4000;
    }
    memcpy(&RAM->data[0x4000], RAM->rom_data + 0x4000, copy_bank1);
  }

  printf("Loaded ROM: %s (%zu bytes, %u banks)\n", filename, bytes_read, RAM->rom_bank_count);
  printf("Cartridge type: 0x%02X%s\n", RAM->cart_type, is_mbc1(RAM) ? " (MBC1)" : "");
  if (RAM->ram_size > 0) {
    printf("External RAM: %zu bytes (%u banks)\n", RAM->ram_size, RAM->ram_bank_count ? RAM->ram_bank_count : 1);
  }

  printf("ROM Title: ");
  for (int i = 0x0134; i < 0x0143 && i < (int)bytes_read; i++) {
    uint8_t ch = RAM->rom_data[i];
    if (ch >= 32 && ch <= 126) {
      putchar((char)ch);
    }
  }
  printf("\n");

  return 1;
}

uint8_t read_memory_byte(Memory* RAM, uint16_t address){
  if (address < 0x4000 && RAM->rom_data) {
    size_t bank = RAM->current_rom_bank0;
    size_t offset = (size_t)address + (bank * 0x4000);
    if (offset < RAM->rom_size) {
      return RAM->rom_data[offset];
    }
    return 0xFF;
  } else if (address >= 0x4000 && address < 0x8000 && RAM->rom_data) {
    size_t bank = RAM->current_rom_bank;
    size_t offset = (size_t)(address - 0x4000) + (bank * 0x4000);
    if (offset < RAM->rom_size) {
      return RAM->rom_data[offset];
    }
    return 0xFF;
  }

  if (address >= 0xA000 && address <= 0xBFFF) {
    if (RAM->ext_ram && RAM->ram_size > 0 && RAM->ram_enabled) {
      size_t relative = (size_t)(address - 0xA000);
      if (RAM->ram_size <= 0x800) {
        // 2KB RAM repeats in this range
        relative %= RAM->ram_size;
        return RAM->ext_ram[relative];
      }
      size_t bank_offset = (size_t)RAM->ram_bank * 0x2000;
      size_t offset = bank_offset + relative;
      if (offset < RAM->ram_size) {
        return RAM->ext_ram[offset];
      }
    }
    return 0xFF;
  }

  // Timer registers
  if (address == 0xFF04) { // DIV upper 8 bits
    return (uint8_t)((RAM->timer->div >> 8) & 0xFF);
  } else if (address == 0xFF05) { // TIMA
    return RAM->timer->tima;
  } else if (address == 0xFF06) { // TMA
    return RAM->timer->tma;
  } else if (address == 0xFF07) { // TAC (lower 3 bits relevant)
    return RAM->timer->tac | 0xF8; // upper bits always read as 1 on DMG
  } else if (address == 0xFF26) { // NR52 - sound status
    if (!RAM->apu_power) {
      return 0x00;
    }
    uint8_t status = 0x70 | 0x80;
    if (RAM->apu_ch1_cycles > 0) {
      status |= 0x01;
    }
    if (RAM->apu_ch2_cycles > 0) {
      status |= 0x02;
    }
    return status;
  } else if (address == 0xFF0F) { // IF
    return *(RAM->IF) | 0xE0; // upper 3 bits set
  } else if (address == 0xFFFF) { // IE
    return *(RAM->IE) | 0xE0; // upper 3 bits set
  } else if (address == 0xFF4D) { // KEY1
    if (!RAM->cpu) {
      return 0xFF;
    }
    if (!RAM->cpu->cgb_mode) {
      return 0xFF;
    }
    uint8_t value = 0x7E; // bits 1-6 read as 1 on CGB
    if (RAM->cpu->double_speed) {
      value |= 0x80;
    }
    value |= (RAM->cpu->key1 & 0x01);
    return value;
  }
  if (RAM->ppu && address >= 0xFF40 && address <= 0xFF4B) {
    return ppu_read_io(RAM->ppu, address);
  }

  return RAM->data[address];
}

void write_memory_byte(Memory* RAM, uint16_t address, uint8_t value){
  static int vram_log_count = 0;

  if (address < 0x8000) {
    if (is_mbc1(RAM)) {
      if (address <= 0x1FFF) {
        RAM->ram_enabled = ((value & 0x0F) == 0x0A);
      } else if (address <= 0x3FFF) {
        RAM->rom_bank_low5 = value & 0x1F;
        if (RAM->rom_bank_low5 == 0) {
          RAM->rom_bank_low5 = 1;
        }
        mbc1_update_banks(RAM);
      } else if (address <= 0x5FFF) {
        RAM->rom_bank_high2 = value & 0x03;
        mbc1_update_banks(RAM);
      } else { // 0x6000-0x7FFF
        RAM->banking_mode = value & 0x01;
        mbc1_update_banks(RAM);
      }
    }
    // Writes to ROM area are ignored on ROM-only cartridges.
    return;
  }

  if (address >= 0xA000 && address <= 0xBFFF) {
    if (RAM->ext_ram && RAM->ram_size > 0 && RAM->ram_enabled) {
      size_t relative = (size_t)(address - 0xA000);
      if (RAM->ram_size <= 0x800) {
        relative %= RAM->ram_size;
        RAM->ext_ram[relative] = value;
      } else {
        size_t bank_offset = (size_t)RAM->ram_bank * 0x2000;
        size_t offset = bank_offset + relative;
        if (offset < RAM->ram_size) {
          RAM->ext_ram[offset] = value;
        }
      }
    }
    return;
  }

  if (address == 0xFF01) { // Serial transfer data
    RAM->data[address] = value;
    return;
  }

  if (address == 0xFF02) { // Serial transfer control
    RAM->data[address] = value;
    if ((value & 0x81) == 0x81) { // internal clock transfer start
      static char serial_digits[3] = {0};
      static int digit_index = 0;
      static int expecting_result = 0;
      static char result_chars[3] = {0};
      static int result_index = 0;
      uint8_t out = RAM->data[0xFF01];
      static char serial_history[5] = {0};
      if (isdigit(out)) {
        if (digit_index < 2) {
          serial_digits[digit_index++] = (char)out;
          serial_digits[digit_index] = '\0';
        } else {
          digit_index = 0;
        }
      } else if (out == ':') {
        if (digit_index > 0) {
          int test_num = 0;
          for (int i = 0; i < digit_index; ++i) {
            test_num = test_num * 10 + (serial_digits[i] - '0');
          }
          gb_current_test = test_num;
        }
        digit_index = 0;
        expecting_result = 1;
        result_index = 0;
      } else if (!isspace(out)) {
        digit_index = 0;
      }
      if (expecting_result && !isspace(out) && out != ':') {
        if (result_index < 2) {
          result_chars[result_index++] = (char)out;
          if (result_index == 2) {
            result_chars[2] = '\0';
            if (strcmp(result_chars, "ok") != 0 && gb_current_test != 0) {
              printf("\n[SERIAL] Test %02d reported %s\n", gb_current_test, result_chars);
              gb_trigger_debug = gb_current_test;
            }
            expecting_result = 0;
          }
        }
      }
      putchar(out);
      fflush(stdout);
      memmove(serial_history, serial_history + 1, sizeof(serial_history) - 1);
      serial_history[sizeof(serial_history) - 1] = (char)out;
      if (memcmp(serial_history, "05:07", 5) == 0) {
        gb_trigger_debug = 5;
      } else if (memcmp(serial_history, "07:07", 5) == 0) {
        gb_trigger_debug = 7;
      }
      RAM->data[address] = 0; // mark transfer complete
    }
    return;
  }

  if (address == 0xFF04) { // DIV reset
    timer_reset_div(RAM->timer, RAM->IF);
    return;
  } else if (address == 0xFF05) { // TIMA
    timer_write_tima(RAM->timer, value);
    return;
  } else if (address == 0xFF06) { // TMA
    timer_write_tma(RAM->timer, value);
    return;
  } else if (address == 0xFF07) { // TAC
    timer_set_tac(RAM->timer, value, RAM->IF);
    return;
  } else if (address == 0xFF14) { // NR14 - channel 1 trigger
    RAM->data[address] = value;
    if (RAM->apu_power) {
      if (value & 0x80) {
        RAM->apu_ch1_cycles = APU_CH1_LENGTH_CYCLES;
      } else if ((value & 0x40) == 0) {
        RAM->apu_ch1_cycles = 0;
      }
    }
    return;
  } else if (address == 0xFF19) { // NR24 - channel 2 trigger
    RAM->data[address] = value;
    if (RAM->apu_power) {
      if (value & 0x80) {
        RAM->apu_ch2_cycles = APU_CH2_LENGTH_CYCLES;
      } else if ((value & 0x40) == 0) {
        RAM->apu_ch2_cycles = 0;
      }
    }
    return;
  } else if (address == 0xFF26) { // NR52 - sound power/status
    RAM->apu_power = (value & 0x80) ? 1 : 0;
    if (!RAM->apu_power) {
      RAM->apu_ch1_cycles = 0;
      RAM->apu_ch2_cycles = 0;
    }
    RAM->data[address] = value & 0x80;
    return;
  } else if (address == 0xFF0F) { // IF
    *(RAM->IF) = value & 0x1F; // only lower 5 bits used
    return;
  } else if (address == 0xFFFF) { // IE
    *(RAM->IE) = value & 0x1F;
    return;
  } else if (address == 0xFF4D) { // KEY1
    if (RAM->cpu && RAM->cpu->cgb_mode) {
      RAM->cpu->key1 = (RAM->cpu->key1 & 0x80) | (value & 0x01);
    }
    return;
  } else if (address == 0xFF46) { // DMA transfer to OAM
    uint16_t source = (uint16_t)value << 8;
    for (int i = 0; i < 0xA0; ++i) {
      uint8_t byte = read_memory_byte(RAM, source + i);
      RAM->data[0xFE00 + i] = byte;
    }
    return;
  }

  if (RAM->ppu && address >= 0xFF40 && address <= 0xFF4B) {
    ppu_write_io(RAM->ppu, address, value);
    return;
  }

  if (address >= 0x8000 && address <= 0x9FFF && vram_log_count < 20) {
    printf("VRAM write %04X <- %02X\n", address, value);
    vram_log_count++;
  }

  RAM->data[address] = value;
}

void memory_apu_step(Memory* RAM, uint16_t cycles) {
  if (!RAM || !RAM->apu_power || cycles == 0) {
    return;
  }
  int32_t delta = (int32_t)cycles;
  if (RAM->apu_ch1_cycles > 0) {
    RAM->apu_ch1_cycles -= delta;
    if (RAM->apu_ch1_cycles < 0) {
      RAM->apu_ch1_cycles = 0;
    }
  }
  if (RAM->apu_ch2_cycles > 0) {
    RAM->apu_ch2_cycles -= delta;
    if (RAM->apu_ch2_cycles < 0) {
      RAM->apu_ch2_cycles = 0;
    }
  }
}

uint16_t read_memory_word(Memory* RAM, uint16_t address){
    return (uint16_t)read_memory_byte(RAM, address) | ((uint16_t)read_memory_byte(RAM, address + 1) << 8);
}

void write_memory_word(Memory* RAM, uint16_t address, uint16_t value){
    write_memory_byte(RAM, address, (uint8_t)(value & 0xFF));
    write_memory_byte(RAM, address + 1, (uint8_t)((value >> 8) & 0xFF));
}