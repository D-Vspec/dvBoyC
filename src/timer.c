#include "timer.h"

static const int clock_select_bit[4] = {9, 3, 5, 7};

static inline uint8_t timer_signal(const Timer* timer) {
    if (!(timer->tac & 0x04)) {
        return 0;
    }
    int bit = clock_select_bit[timer->tac & 0x03];
    return (timer->div >> bit) & 0x01;
}

static inline void timer_queue_reload(Timer* timer, uint8_t* interrupt_flag) {
    if (timer->reload_pending == 0) {
        timer->reload_pending = 1;
        timer->reload_delay = 4; // TIMA reload happens after 4 cycles on hardware
    }
    (void)interrupt_flag; // silence unused warning if interrupts disabled
}

static inline void timer_process_reload(Timer* timer, uint8_t* interrupt_flag) {
    if (timer->reload_pending) {
        if (timer->reload_delay > 0) {
            timer->reload_delay--;
        }
        if (timer->reload_delay == 0) {
            timer->tima = timer->tma;
            timer->reload_pending = 0;
            if (interrupt_flag) {
                *interrupt_flag |= 0x04;
            }
        }
    }
}

static inline void timer_increment(Timer* timer, uint8_t* interrupt_flag) {
    if (timer->reload_pending) {
        // During the reload delay TIMA reads as 0, but increments still queue another reload
        timer_queue_reload(timer, interrupt_flag);
        return;
    }

    if (timer->tima == 0xFF) {
        timer->tima = 0x00;
        timer_queue_reload(timer, interrupt_flag);
    } else {
        timer->tima++;
    }
}

void timer_init(Timer* timer) {
    timer->div = 0;
    timer->tima = 0;
    timer->tma = 0;
    timer->tac = 0;
    timer->prev_timer_signal = 0;
    timer->reload_delay = 0;
    timer->reload_pending = 0;
}

void timer_update(Timer* timer, uint16_t cycles, uint8_t* interrupt_flag) {
    for (uint16_t i = 0; i < cycles; ++i) {
        uint8_t old_signal = timer->prev_timer_signal;
        timer->div = (timer->div + 1) & 0xFFFF;
        uint8_t new_signal = timer_signal(timer);
        timer->prev_timer_signal = new_signal;

        if (old_signal && !new_signal) {
            timer_increment(timer, interrupt_flag);
        }

        timer_process_reload(timer, interrupt_flag);
    }
}

void timer_reset_div(Timer* timer, uint8_t* interrupt_flag) {
    uint8_t old_signal = timer->prev_timer_signal;
    timer->div = 0;
    uint8_t new_signal = timer_signal(timer);
    timer->prev_timer_signal = new_signal;

    if (old_signal && !new_signal) {
        timer_increment(timer, interrupt_flag);
    }
}

void timer_write_tima(Timer* timer, uint8_t value) {
    timer->tima = value;
    if (timer->reload_pending) {
        // Writing TIMA during the reload delay cancels the pending reload
        timer->reload_pending = 0;
        timer->reload_delay = 0;
    }
}

void timer_write_tma(Timer* timer, uint8_t value) {
    timer->tma = value;
    if (timer->reload_pending && timer->reload_delay == 0) {
        // If reload is about to happen this cycle, ensure new TMA is used
        timer->tima = timer->tma;
    }
}

void timer_set_tac(Timer* timer, uint8_t value, uint8_t* interrupt_flag) {
    value &= 0x07;
    uint8_t old_signal = timer->prev_timer_signal;
    timer->tac = value;
    uint8_t new_signal = timer_signal(timer);
    timer->prev_timer_signal = new_signal;

    if (old_signal && !new_signal) {
        timer_increment(timer, interrupt_flag);
    }
}