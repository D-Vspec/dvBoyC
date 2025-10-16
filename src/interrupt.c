#include "interrupt.h"
#include "cpu.h"
#include "memory.h"

static int service_interrupt(GameBoy* gb, uint16_t vector, uint8_t bit_mask) {
    gb->cpu.ime = 0; // disable IME
    gb->cpu.IF &= ~bit_mask; // acknowledge interrupt
    gb->cpu.sp -= 2;
    write_memory_word(&gb->mem, gb->cpu.sp, gb->cpu.pc);
    gb->cpu.pc = vector;
    return 20;
}

int handle_interrupts(GameBoy* gb) {
    CPU* cpu = &gb->cpu;
    uint8_t pending = cpu->IF & cpu->IE & 0x1F;
    int cycles = 0;

    if (pending) {
        cpu->halted = 0;
    }

    if (cpu->ime == 0) return 0;
    if (!pending) return 0;
    if (pending & 0x01) { // VBlank
        cycles = service_interrupt(gb, 0x40, 0x01);
    } else if (pending & 0x02) { // LCD STAT
        cycles = service_interrupt(gb, 0x48, 0x02);
    } else if (pending & 0x04) { // Timer
        cycles = service_interrupt(gb, 0x50, 0x04);
    } else if (pending & 0x08) { // Serial
        cycles = service_interrupt(gb, 0x58, 0x08);
    } else if (pending & 0x10) { // Joypad
        cycles = service_interrupt(gb, 0x60, 0x10);
    }
    return cycles;
}
