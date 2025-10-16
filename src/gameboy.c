#define _POSIX_C_SOURCE 199309L //including this fixes clock_gettime error on linux somehow idk at this point im losing my mind

#include "gameboy.h"
#include "cpu.h"
#include "memory.h"
#include "instructions.h"
#include "timer.h"
#include "interrupt.h"
#include "log.h" 

#include <unistd.h>
#include <time.h>
#include <stdio.h>

const double FRAME_DURATION_MS = 1000.0 / 60.0;
const int cyclesPerFrame = 4194304 / 60;
int debug = 0;
static unsigned long long instruction_counter = 0;
extern int gb_current_test;
extern int gb_trigger_debug;

int gameboy_init(GameBoy* gb, const char* rom_filename) {
    if (!gb) {
        return 1;
    }

    cpu_init(&gb->cpu);
    memory_init(&gb->mem, &gb->cpu);

    if (!load_rom(&gb->mem, rom_filename)) {
        fprintf(stderr, "Failed to load ROM %s\n", rom_filename);
        return 1;
    }

    if (gb->mem.rom_data && gb->mem.rom_size > 0x0143) {
        uint8_t cgb_flag = gb->mem.rom_data[0x0143];
        gb->cpu.cgb_mode = (cgb_flag & 0x80) != 0;
    } else {
        gb->cpu.cgb_mode = 0;
    }
    if (gb->cpu.cgb_mode) {
        gb->cpu.a = 0x11;
        gb->cpu.f = 0x80;
        gb->cpu.b = 0x00;
        gb->cpu.c = 0x00;
        gb->cpu.d = 0x00;
        gb->cpu.e = 0x08;
        gb->cpu.h = 0x00;
        gb->cpu.l = 0x7C;
    }
    gb->cpu.double_speed = 0;
    gb->cpu.key1 = gb->cpu.cgb_mode ? 0x00 : 0x7E; // Bits 1-6 read as 1 on CGB, treat DMG as key1 unavailable

    if (!ppu_init(&gb->ppu, &gb->mem)) {
        fprintf(stderr, "Failed to initialize PPU\n");
        return 1;
    }

    memory_set_ppu(&gb->mem, &gb->ppu);

    init_regular_opcode_table();
    init_cb_opcode_table();

    gb->running = 1;
    return 0;
}

static int execute_and_get_cycles(GameBoy* gb, uint8_t opcode);

uint8_t fetch_opcode(GameBoy* gb) {
    if(debug) LOGD("PC at: 0x%04X\n", gb->cpu.pc);
    instruction_counter++;
    if ((instruction_counter % 1000000ULL) == 0) {
        printf("[TRACE] %llu instructions, PC=0x%04X, bank0=%u bank1=%u mode=%u\n",
               instruction_counter,
               gb->cpu.pc,
               gb->mem.current_rom_bank0,
               gb->mem.current_rom_bank,
               gb->mem.banking_mode);
    }
    if (gb->cpu.pc == 0x064B && (instruction_counter % 100000ULL) == 0) {
        printf("[PC064B] B=%02X C=%02X D=%02X E=%02X H=%02X L=%02X A=%02X SP=%04X\n",
               gb->cpu.b, gb->cpu.c, gb->cpu.d, gb->cpu.e,
               gb->cpu.h, gb->cpu.l, gb->cpu.a, gb->cpu.sp);
    }
    return read_memory_byte(&gb->mem, gb->cpu.pc);
}

static int execute_and_get_cycles(GameBoy* gb, uint8_t opcode) {
    Opcode op;
    uint8_t effective_opcode = opcode;
    if (opcode == 0xCB) {
        effective_opcode = read_memory_byte(&gb->mem, gb->cpu.pc + 1);
        op = cb_opcode_table[effective_opcode];
    } else {
        op = regular_opcode_table[opcode];
    }
    
    if (op.handler == NULL) {
        fprintf(stderr,
                "Unhandled opcode 0x%02X (prefix 0x%02X) at PC=0x%04X\n",
                effective_opcode,
                opcode,
                gb->cpu.pc);
        gb->running = 0;
        return 0;
    }

    if(debug) printf("0x%02X  %s\n", effective_opcode, op.mnemonic);
    uint16_t old_pc = gb->cpu.pc;
    gb->cpu.cycles = 0;
    op.handler(&gb->mem, &gb->cpu);

    if (gb->cpu.pc == old_pc) {
        gb->cpu.pc += op.bytes;
    }

    if (old_pc == gb->cpu.pc && op.bytes == 0) {
        LOGW("Warning: PC did not advance and instruction length is 0. Possible infinite loop or jump?\n");
        debug = 1;
    }

    extern int gb_current_test;
    if (instruction_counter < 50 && gb_current_test == 0) {
        printf("[CYCLE TRACE] opcode 0x%02X total cycles=%u (base=%u extra=%u)\n",
               opcode,
               (unsigned)(op.cycles + gb->cpu.cycles),
               op.cycles,
               gb->cpu.cycles);
    }

    return op.cycles + gb->cpu.cycles;
}

// Helper to compute difference in nanoseconds between two timespecs (end - start)
static inline long long timespec_diff_ns(const struct timespec* start, const struct timespec* end) {
    return (long long)(end->tv_sec - start->tv_sec) * 1000000000LL + (long long)(end->tv_nsec - start->tv_nsec);
}

void gameboy_run(GameBoy* gb) {
    LOGI("Starting gameboy_run...\n");

    int frameCount = 0;
    
    struct timespec frame_start_ts, current_ts;
    struct timespec time_last_checkpoint_ts, time_fin_ts;
    
    long long frame_time_ns;

    if(debug) LOGD("Calculating timing parameters...\n");
    
    clock_gettime(CLOCK_MONOTONIC, &time_last_checkpoint_ts);  
    gb->running = 1;

    if(debug) LOGD("Entering main emulation loop...\n");

    // Target frame time in nanoseconds (1/60 second)
    const long long TARGET_FRAME_TIME_NS = (long long)(1000000000.0 / 60.0); // ~16,666,666 ns

    while (gb->running) {
        clock_gettime(CLOCK_MONOTONIC, &frame_start_ts);
        int frameCycles = 0;

        static int debug_budget = 0;

        if(debug) LOGD("Starting new frame %d\n", frameCount + 1);

        while (frameCycles < cyclesPerFrame && gb->running) {
            if (gb->cpu.ime_enable_pending) {
                gb->cpu.ime_enable_pending--;
                if (gb->cpu.ime_enable_pending == 0) {
                    gb->cpu.ime = 1;
                }
            }
            int interrupt_cycles = handle_interrupts(gb);
            if (interrupt_cycles) {
                int system_cycles = interrupt_cycles;
                if (gb->cpu.double_speed) {
                    system_cycles >>= 1;
                    if (system_cycles == 0) {
                        system_cycles = 1;
                    }
                }
                timer_update(&gb->cpu.timer, (uint16_t)interrupt_cycles, &gb->cpu.IF);
                memory_apu_step(&gb->mem, (uint16_t)system_cycles);
                ppu_step(&gb->ppu, system_cycles);
                frameCycles += system_cycles;

                if (frameCycles >= cyclesPerFrame) {
                    break;
                }
            }
            if (gb->cpu.halted) {
                int opCycles = 4;
                int system_cycles = opCycles;
                if (gb->cpu.double_speed) {
                    system_cycles >>= 1;
                    if (system_cycles == 0) {
                        system_cycles = 1;
                    }
                }
                timer_update(&gb->cpu.timer, (uint16_t)opCycles, &gb->cpu.IF);
                memory_apu_step(&gb->mem, (uint16_t)system_cycles);
                ppu_step(&gb->ppu, system_cycles);
                frameCycles += system_cycles;
                continue;
            }
            uint8_t opcode = fetch_opcode(gb);
            int opCycles = execute_and_get_cycles(gb, opcode);
            if (debug_budget > 0) {
                debug_budget--;
                if (debug_budget == 0) {
                    debug = 0;
                    printf("[DEBUG] Trace budget exhausted, disabling trace\n");
                }
            }
            if (gb_trigger_debug && debug == 0) {
                debug = 1;
                debug_budget = 200;
                printf("\n[DEBUG] Triggered trace for test %02d\n", gb_trigger_debug);
                gb_trigger_debug = 0;
            }
            int system_cycles = opCycles;
            if (gb->cpu.double_speed) {
                system_cycles >>= 1;
                if (system_cycles == 0) {
                    system_cycles = 1;
                }
            }
            timer_update(&gb->cpu.timer, (uint16_t)opCycles, &gb->cpu.IF);
            memory_apu_step(&gb->mem, (uint16_t)system_cycles);
            ppu_step(&gb->ppu, system_cycles);
            frameCycles += system_cycles;
        }

        frameCount++;

        if (ppu_frame_ready(&gb->ppu)) {
            ppu_present(&gb->ppu);
        }

        ppu_poll_events(&gb->ppu, &gb->running);

        clock_gettime(CLOCK_MONOTONIC, &current_ts);
        frame_time_ns = timespec_diff_ns(&frame_start_ts, &current_ts);

        if (frame_time_ns < TARGET_FRAME_TIME_NS) {
            long long remaining = TARGET_FRAME_TIME_NS - frame_time_ns;
            struct timespec sleep_ts;
            sleep_ts.tv_sec = remaining / 1000000000LL;
            sleep_ts.tv_nsec = remaining % 1000000000LL;
            nanosleep(&sleep_ts, NULL);
        } else if(debug) {
            LOGD("Frame over time: %lld ns\n", frame_time_ns);
        }

        if (frameCount % 60 == 0) {
            clock_gettime(CLOCK_MONOTONIC, &time_fin_ts);
            long long batch_time_ns = timespec_diff_ns(&time_last_checkpoint_ts, &time_fin_ts);
            double avg_frame_time_ms = (batch_time_ns / 60.0) / 1000000.0;
            LOGI("Batch time: %.3f s Frames %d–%d: avg frame time = %.2f ms\n", batch_time_ns / 1000000000.0, frameCount - 59, frameCount, avg_frame_time_ms);
            time_last_checkpoint_ts = time_fin_ts;
        }
    }

    ppu_destroy(&gb->ppu);
}
