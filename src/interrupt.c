#include "interrupt.h"
#include "cpu.h"
#include "memory.h"

static void service_interrupt(GameBoy* gb, uint16_t vector, uint8_t bit_mask) {
    gb->cpu.ime = 0; // disable IME
    gb->cpu.IF &= ~bit_mask; // acknowledge interrupt
    gb->cpu.sp -= 2;
    write_memory_word(&gb->mem, gb->cpu.sp, gb->cpu.pc);
    gb->cpu.pc = vector;
    gb->cpu.cycles += 20; 
}

void handle_interrupts(GameBoy* gb) {
    CPU* cpu = &gb->cpu;
    uint8_t pending = cpu->IF & cpu->IE & 0x1F;

    if (pending) {
        cpu->halted = 0;
    }

    if (cpu->ime == 0) return;
    if (!pending) return;
    if (pending & 0x01) { // VBlank
        service_interrupt(gb, 0x40, 0x01);
    } else if (pending & 0x02) { // LCD STAT
        service_interrupt(gb, 0x48, 0x02);
    } else if (pending & 0x04) { // Timer
        service_interrupt(gb, 0x50, 0x04);
    } else if (pending & 0x08) { // Serial
        service_interrupt(gb, 0x58, 0x08);
    } else if (pending & 0x10) { // Joypad
        service_interrupt(gb, 0x60, 0x10);
    }
}
