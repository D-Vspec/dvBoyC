#include "ppu.h"

#include "memory.h"

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define INTERRUPT_VBLANK 0x01
#define INTERRUPT_LCD_STAT 0x02

#define VRAM_TILE_DATA_0 0x8000
#define VRAM_TILE_DATA_1 0x8800
#define VRAM_TILE_MAP_0  0x9800
#define VRAM_TILE_MAP_1  0x9C00
#define OAM_BASE_ADDRESS 0xFE00

static inline uint32_t dmg_color_to_rgba(uint8_t shade);
static void ppu_clear_framebuffer(PPU* ppu);
static void ppu_request_interrupt(PPU* ppu, uint8_t flag);
static void ppu_set_mode(PPU* ppu, uint8_t mode);
static void ppu_check_lyc(PPU* ppu);
static void ppu_render_scanline(PPU* ppu);
static void ppu_render_background_and_window(PPU* ppu, uint8_t lcdc, uint32_t* framebuffer_line, uint8_t* priority_line);
static void ppu_render_sprites(PPU* ppu, uint8_t lcdc, uint32_t* framebuffer_line, uint8_t* priority_line);

int ppu_init(PPU* ppu, Memory* memory) {
    if (!ppu || !memory) {
        return 0;
    }

    if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
            fprintf(stderr, "SDL video init failed: %s\n", SDL_GetError());
            return 0;
        }
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

    ppu->memory = memory;
    ppu->window = SDL_CreateWindow(
        "dvBoyC",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        GB_SCREEN_WIDTH * GB_WINDOW_SCALE,
        GB_SCREEN_HEIGHT * GB_WINDOW_SCALE,
        SDL_WINDOW_SHOWN
    );

    if (!ppu->window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 0;
    }

    ppu->renderer = SDL_CreateRenderer(ppu->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ppu->renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(ppu->window);
        ppu->window = NULL;
        return 0;
    }

    if (SDL_RenderSetLogicalSize(ppu->renderer, GB_SCREEN_WIDTH, GB_SCREEN_HEIGHT) != 0) {
        fprintf(stderr, "SDL_RenderSetLogicalSize warning: %s\n", SDL_GetError());
    }

    ppu->texture = SDL_CreateTexture(
        ppu->renderer,
        SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_STREAMING,
        GB_SCREEN_WIDTH,
        GB_SCREEN_HEIGHT
    );

    if (!ppu->texture) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(ppu->renderer);
        SDL_DestroyWindow(ppu->window);
        ppu->renderer = NULL;
        ppu->window = NULL;
        return 0;
    }

    memset(ppu->framebuffer, 0, sizeof(ppu->framebuffer));
    memset(ppu->bg_priority, 0, sizeof(ppu->bg_priority));

    ppu->mode_clock = 0;
    ppu->mode = 2;
    ppu->ly = 0;
    ppu->frame_ready = 0;
    ppu->lcd_enabled = true;
    ppu->window_line = 0;
    ppu->window_render_active = false;

    memory->data[0xFF40] = 0x91; // LCDC
    memory->data[0xFF41] = 0x85; // STAT
    memory->data[0xFF42] = 0x00; // SCY
    memory->data[0xFF43] = 0x00; // SCX
    memory->data[0xFF44] = 0x00; // LY
    memory->data[0xFF45] = 0x00; // LYC
    memory->data[0xFF47] = 0xFC; // BGP
    memory->data[0xFF48] = 0xFF; // OBP0
    memory->data[0xFF49] = 0xFF; // OBP1
    memory->data[0xFF4A] = 0x00; // WY
    memory->data[0xFF4B] = 0x00; // WX

    ppu->lcd_enabled = (memory->data[0xFF40] & 0x80) != 0;
    ppu_check_lyc(ppu);

    ppu_clear_framebuffer(ppu);

    return 1;
}

void ppu_destroy(PPU* ppu) {
    if (!ppu) {
        return;
    }

    if (ppu->texture) {
        SDL_DestroyTexture(ppu->texture);
        ppu->texture = NULL;
    }

    if (ppu->renderer) {
        SDL_DestroyRenderer(ppu->renderer);
        ppu->renderer = NULL;
    }

    if (ppu->window) {
        SDL_DestroyWindow(ppu->window);
        ppu->window = NULL;
    }

    if (SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

void ppu_step(PPU* ppu, int cycles) {
    if (!ppu || !ppu->lcd_enabled) {
        return;
    }

    uint8_t lcdc = ppu->memory->data[0xFF40];
    ppu->lcd_enabled = (lcdc & 0x80) != 0;
    if (!ppu->lcd_enabled) {
        return;
    }

    ppu->mode_clock += cycles;

    switch (ppu->mode) {
        case 2: // OAM search
            if (ppu->mode_clock >= 80) {
                ppu->mode_clock -= 80;
                ppu_set_mode(ppu, 3);
            }
            break;
        case 3: // Pixel transfer
            if (ppu->mode_clock >= 172) {
                ppu->mode_clock -= 172;
                ppu_render_scanline(ppu);
                ppu_set_mode(ppu, 0);
            }
            break;
        case 0: // HBlank
            if (ppu->mode_clock >= 204) {
                ppu->mode_clock -= 204;
                ppu->ly++;
                if (ppu->ly == 144) {
                    ppu_set_mode(ppu, 1);
                    ppu_request_interrupt(ppu, INTERRUPT_VBLANK);
                    ppu->frame_ready = 1;
                } else {
                    ppu_set_mode(ppu, 2);
                }
                ppu->memory->data[0xFF44] = ppu->ly;
                ppu_check_lyc(ppu);
            }
            break;
        case 1: // VBlank
            if (ppu->mode_clock >= 456) {
                ppu->mode_clock -= 456;
                ppu->ly++;
                if (ppu->ly > 153) {
                    ppu->ly = 0;
                    ppu->memory->data[0xFF44] = 0;
                    ppu->window_line = 0;
                    ppu->window_render_active = false;
                    ppu_set_mode(ppu, 2);
                    ppu_check_lyc(ppu);
                } else {
                    ppu->memory->data[0xFF44] = ppu->ly;
                    ppu_check_lyc(ppu);
                }
            }
            break;
        default:
            break;
    }
}

int ppu_frame_ready(const PPU* ppu) {
    return ppu && ppu->frame_ready;
}

void ppu_present(PPU* ppu) {
    if (!ppu || !ppu->frame_ready) {
        return;
    }

    if (SDL_UpdateTexture(ppu->texture, NULL, ppu->framebuffer, GB_SCREEN_WIDTH * (int)sizeof(uint32_t)) != 0) {
        fprintf(stderr, "SDL_UpdateTexture failed: %s\n", SDL_GetError());
        ppu->frame_ready = 0;
        return;
    }

    SDL_SetRenderDrawColor(ppu->renderer, 0, 0, 0, 255);
    SDL_RenderClear(ppu->renderer);
    SDL_RenderCopy(ppu->renderer, ppu->texture, NULL, NULL);
    SDL_RenderPresent(ppu->renderer);

    ppu->frame_ready = 0;
}

void ppu_poll_events(PPU* ppu, uint8_t* running) {
    if (!ppu || !running) {
        return;
    }

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) {
            *running = 0;
        } else if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE) {
            *running = 0;
        }
    }
}

uint8_t ppu_read_io(PPU* ppu, uint16_t address) {
    if (!ppu) {
        return 0xFF;
    }

    Memory* memory = ppu->memory;

    switch (address) {
        case 0xFF41: {
            uint8_t stat = memory->data[0xFF41];
            stat = (stat & ~0x03) | (ppu->mode & 0x03);
            if (ppu->ly == memory->data[0xFF45]) {
                stat |= 0x04;
            } else {
                stat &= (uint8_t)~0x04;
            }
            memory->data[0xFF41] = stat;
            return stat;
        }
        case 0xFF44:
            return ppu->ly;
        default:
            return memory->data[address];
    }
}

void ppu_write_io(PPU* ppu, uint16_t address, uint8_t value) {
    if (!ppu) {
        return;
    }

    Memory* memory = ppu->memory;

    switch (address) {
        case 0xFF40: { // LCDC
            uint8_t previous = memory->data[0xFF40];
            memory->data[0xFF40] = value;
            bool was_enabled = (previous & 0x80) != 0;
            bool now_enabled = (value & 0x80) != 0;
            ppu->lcd_enabled = now_enabled;

            if (!was_enabled && now_enabled) {
                ppu->mode_clock = 0;
                ppu->mode = 2;
                ppu->ly = 0;
                memory->data[0xFF44] = 0;
                ppu->window_line = 0;
                ppu->window_render_active = false;
                ppu_set_mode(ppu, 2);
                ppu_check_lyc(ppu);
            } else if (was_enabled && !now_enabled) {
                ppu->mode_clock = 0;
                ppu->mode = 0;
                ppu->ly = 0;
                memory->data[0xFF44] = 0;
                ppu->window_line = 0;
                ppu->window_render_active = false;
                uint8_t stat = memory->data[0xFF41];
                memory->data[0xFF41] = (stat & ~0x03);
                ppu_clear_framebuffer(ppu);
                ppu->frame_ready = 1;
                ppu_check_lyc(ppu);
            }
            break;
        }
        case 0xFF41: { // STAT (only upper 5 bits writable)
            uint8_t stat = memory->data[0xFF41];
            stat = (uint8_t)((stat & 0x07) | (value & 0x78));
            memory->data[0xFF41] = stat;
            ppu_check_lyc(ppu);
            break;
        }
        case 0xFF44: // LY reset
            ppu->ly = 0;
            memory->data[0xFF44] = 0;
            ppu->mode_clock = 0;
            ppu->window_line = 0;
            ppu->window_render_active = false;
            ppu_set_mode(ppu, 2);
            ppu_check_lyc(ppu);
            break;
        case 0xFF45: // LYC
            memory->data[0xFF45] = value;
            ppu_check_lyc(ppu);
            break;
        case 0xFF4A: // WY
            memory->data[0xFF4A] = value;
            if (ppu->ly < value) {
                ppu->window_line = 0;
                ppu->window_render_active = false;
            }
            break;
        case 0xFF4B: // WX
            memory->data[0xFF4B] = value;
            break;
        default:
            memory->data[address] = value;
            break;
    }
}

static inline uint32_t dmg_color_to_rgba(uint8_t shade) {
    switch (shade & 0x03) {
        case 0:
            return 0xFFE0F8D0;
        case 1:
            return 0xFF88C070;
        case 2:
            return 0xFF346856;
        default:
            return 0xFF081820;
    }
}

static void ppu_clear_framebuffer(PPU* ppu) {
    uint32_t color = dmg_color_to_rgba(0);
    for (size_t i = 0; i < GB_SCREEN_WIDTH * GB_SCREEN_HEIGHT; ++i) {
        ppu->framebuffer[i] = color;
        ppu->bg_priority[i] = 0;
    }
}

static void ppu_request_interrupt(PPU* ppu, uint8_t flag) {
    if (!ppu || !ppu->memory || !ppu->memory->IF) {
        return;
    }
    *(ppu->memory->IF) |= flag;
}

static void ppu_set_mode(PPU* ppu, uint8_t mode) {
    ppu->mode = mode & 0x03;
    uint8_t stat = ppu->memory->data[0xFF41];
    stat = (uint8_t)((stat & ~0x03) | (ppu->mode & 0x03));
    ppu->memory->data[0xFF41] = stat;

    switch (ppu->mode) {
        case 0:
            if (stat & 0x08) {
                ppu_request_interrupt(ppu, INTERRUPT_LCD_STAT);
            }
            break;
        case 1:
            ppu->window_render_active = false;
            if (stat & 0x10) {
                ppu_request_interrupt(ppu, INTERRUPT_LCD_STAT);
            }
            break;
        case 2:
            if (stat & 0x20) {
                ppu_request_interrupt(ppu, INTERRUPT_LCD_STAT);
            }
            break;
        default:
            break;
    }
}

static void ppu_check_lyc(PPU* ppu) {
    uint8_t stat = ppu->memory->data[0xFF41];
    uint8_t lyc = ppu->memory->data[0xFF45];

    if (ppu->ly == lyc) {
        stat |= 0x04;
        if (stat & 0x40) {
            ppu_request_interrupt(ppu, INTERRUPT_LCD_STAT);
        }
    } else {
        stat &= (uint8_t)~0x04;
    }

    ppu->memory->data[0xFF41] = stat;
}

static void ppu_render_scanline(PPU* ppu) {
    uint8_t lcdc = ppu->memory->data[0xFF40];
    uint32_t* framebuffer_line = &ppu->framebuffer[ppu->ly * GB_SCREEN_WIDTH];
    uint8_t* priority_line = &ppu->bg_priority[ppu->ly * GB_SCREEN_WIDTH];

    ppu_render_background_and_window(ppu, lcdc, framebuffer_line, priority_line);

    if (lcdc & 0x02) {
        ppu_render_sprites(ppu, lcdc, framebuffer_line, priority_line);
    }
}

static void ppu_render_background_and_window(PPU* ppu, uint8_t lcdc, uint32_t* framebuffer_line, uint8_t* priority_line) {
    Memory* memory = ppu->memory;
    uint8_t scy = memory->data[0xFF42];
    uint8_t scx = memory->data[0xFF43];
    uint8_t wy = memory->data[0xFF4A];
    uint8_t wx = memory->data[0xFF4B];
    uint8_t bgp = memory->data[0xFF47];

    uint16_t bg_tile_map_base = (lcdc & 0x08) ? VRAM_TILE_MAP_1 : VRAM_TILE_MAP_0;
    uint16_t window_tile_map_base = (lcdc & 0x40) ? VRAM_TILE_MAP_1 : VRAM_TILE_MAP_0;
    uint16_t tile_data_base = (lcdc & 0x10) ? VRAM_TILE_DATA_0 : VRAM_TILE_DATA_1;

    bool bg_enabled = lcdc & 0x01;
    uint8_t ly = ppu->ly;

    for (int x = 0; x < GB_SCREEN_WIDTH; ++x) {
        uint8_t color_id = 0;
        if (bg_enabled) {
            uint8_t map_y = (uint8_t)(scy + ly);
            uint8_t map_x = (uint8_t)(scx + x);
            uint16_t tile_index_address = bg_tile_map_base + ((map_y >> 3) & 0x1F) * 32 + ((map_x >> 3) & 0x1F);
            uint8_t tile_index = memory->data[tile_index_address];
            uint16_t tile_address;
            if (tile_data_base == VRAM_TILE_DATA_0) {
                tile_address = tile_data_base + tile_index * 16;
            } else {
                tile_address = 0x9000 + ((int8_t)tile_index) * 16;
            }
            uint8_t line = (map_y & 0x07) * 2;
            uint8_t byte1 = memory->data[tile_address + line];
            uint8_t byte2 = memory->data[tile_address + line + 1];
            int bit = 7 - (map_x & 0x07);
            color_id = (uint8_t)(((byte2 >> bit) & 0x01) << 1 | ((byte1 >> bit) & 0x01));
        }
        priority_line[x] = color_id;
        uint8_t shade = (uint8_t)((bgp >> (color_id * 2)) & 0x03);
        framebuffer_line[x] = dmg_color_to_rgba(shade);
    }

    bool window_enabled = (lcdc & 0x20) && (wy <= 153) && (wx <= 166) && (ly >= wy);

    if (window_enabled) {
        if (!ppu->window_render_active) {
            ppu->window_render_active = true;
            ppu->window_line = 0;
        }

        uint8_t window_line = ppu->window_line;
        for (int x = 0; x < GB_SCREEN_WIDTH; ++x) {
            int window_origin = (int)wx - 7;
            if (x < window_origin) {
                continue;
            }
            int win_x = x - window_origin;
            if (win_x < 0) {
                continue;
            }
            uint16_t tile_index_address = window_tile_map_base + ((window_line >> 3) & 0x1F) * 32 + ((win_x >> 3) & 0x1F);
            uint8_t tile_index = memory->data[tile_index_address];
            uint16_t tile_address;
            if (tile_data_base == VRAM_TILE_DATA_0) {
                tile_address = tile_data_base + tile_index * 16;
            } else {
                tile_address = 0x9000 + ((int8_t)tile_index) * 16;
            }
            uint8_t line = (window_line & 0x07) * 2;
            uint8_t byte1 = memory->data[tile_address + line];
            uint8_t byte2 = memory->data[tile_address + line + 1];
            int bit = 7 - (win_x & 0x07);
            uint8_t color_id = (uint8_t)(((byte2 >> bit) & 0x01) << 1 | ((byte1 >> bit) & 0x01));
            priority_line[x] = color_id;
            uint8_t shade = (uint8_t)((bgp >> (color_id * 2)) & 0x03);
            framebuffer_line[x] = dmg_color_to_rgba(shade);
        }
        ppu->window_line++;
    } else {
        if (ly < wy || !(lcdc & 0x20)) {
            ppu->window_render_active = false;
            ppu->window_line = 0;
        }
    }
}

static void ppu_render_sprites(PPU* ppu, uint8_t lcdc, uint32_t* framebuffer_line, uint8_t* priority_line) {
    Memory* memory = ppu->memory;
    const uint8_t* oam = &memory->data[OAM_BASE_ADDRESS];
    int sprite_height = (lcdc & 0x04) ? 16 : 8;
    uint8_t ly = ppu->ly;

    int sprite_indices[10];
    int sprite_count = 0;

    for (int i = 0; i < 40 && sprite_count < 10; ++i) {
        int sprite_y = oam[i * 4] - 16;
        if (sprite_y > (int)ly || (sprite_y + sprite_height) <= (int)ly) {
            continue;
        }
        sprite_indices[sprite_count++] = i;
    }

    for (int idx = sprite_count - 1; idx >= 0; --idx) {
        int i = sprite_indices[idx];
        int oam_index = i * 4;
        int sprite_y = oam[oam_index] - 16;
        int sprite_x = oam[oam_index + 1] - 8;
        uint8_t tile_index = oam[oam_index + 2];
        uint8_t attributes = oam[oam_index + 3];

        int line = ly - sprite_y;
        if (line < 0 || line >= sprite_height) {
            continue;
        }

        if (attributes & 0x40) {
            line = sprite_height - 1 - line;
        }

        uint8_t tile_line = (uint8_t)(line & 0x07);
        uint16_t tile_address = VRAM_TILE_DATA_0 + ((sprite_height == 16 ? (tile_index & 0xFE) : tile_index) * 16);
        if (sprite_height == 16 && (line >= 8)) {
            tile_address += 16;
        }
        tile_address += tile_line * 2;

        uint8_t byte1 = memory->data[tile_address];
        uint8_t byte2 = memory->data[tile_address + 1];

        for (int pixel = 0; pixel < 8; ++pixel) {
            int screen_x = sprite_x + pixel;
            if (screen_x < 0 || screen_x >= GB_SCREEN_WIDTH) {
                continue;
            }

            int bit = (attributes & 0x20) ? pixel : (7 - pixel);
            uint8_t color_id = (uint8_t)(((byte2 >> bit) & 0x01) << 1 | ((byte1 >> bit) & 0x01));
            if (color_id == 0) {
                continue;
            }

            if ((attributes & 0x80) && priority_line[screen_x] != 0) {
                continue;
            }

            uint8_t palette = (attributes & 0x10) ? memory->data[0xFF49] : memory->data[0xFF48];
            uint8_t shade = (uint8_t)((palette >> (color_id * 2)) & 0x03);
            framebuffer_line[screen_x] = dmg_color_to_rgba(shade);
        }
    }
}
