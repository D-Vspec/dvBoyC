#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

typedef struct {
    uint16_t div;                // Internal 16-bit divider counter
    uint8_t tima;                // Timer counter (FF05)
    uint8_t tma;                 // Timer modulo (FF06)
    uint8_t tac;                 // Timer control (FF07)
    uint8_t prev_timer_signal;   // Cached output of timer clock gate
    uint8_t reload_delay;        // Countdown until TIMA reloads from TMA
    uint8_t reload_pending;      // Whether a reload is queued after overflow
} Timer;

void timer_init(Timer* timer);
void timer_update(Timer* timer, uint16_t cycles, uint8_t* interrupt_flag);
void timer_reset_div(Timer* timer, uint8_t* interrupt_flag);
void timer_write_tima(Timer* timer, uint8_t value);
void timer_write_tma(Timer* timer, uint8_t value);
void timer_set_tac(Timer* timer, uint8_t value, uint8_t* interrupt_flag);

#endif // TIMER_H