#ifndef PPU_H
#define PPU_H

#include <SDL2/SDL.h>
#include <stdint.h>
#include <stdbool.h>

#define GB_SCREEN_WIDTH 160
#define GB_SCREEN_HEIGHT 144
#define GB_WINDOW_SCALE 4

struct Memory;

typedef struct PPU {
    struct Memory* memory;
    SDL_Window* window;
    SDL_Renderer* renderer;
    SDL_Texture* texture;

    uint32_t framebuffer[GB_SCREEN_WIDTH * GB_SCREEN_HEIGHT];
    uint8_t bg_priority[GB_SCREEN_WIDTH * GB_SCREEN_HEIGHT];

    int mode_clock;
    uint8_t mode;
    uint8_t ly;
    uint8_t frame_ready;
    bool lcd_enabled;

    uint8_t window_line;
    bool window_render_active;
} PPU;

int ppu_init(PPU* ppu, struct Memory* memory);
void ppu_destroy(PPU* ppu);
void ppu_step(PPU* ppu, int cycles);
int ppu_frame_ready(const PPU* ppu);
void ppu_present(PPU* ppu);
void ppu_poll_events(PPU* ppu, uint8_t* running);
uint8_t ppu_read_io(PPU* ppu, uint16_t address);
void ppu_write_io(PPU* ppu, uint16_t address, uint8_t value);

#endif
