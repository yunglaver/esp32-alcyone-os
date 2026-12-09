#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define SCREEN_WIDTH  240
#define SCREEN_HEIGHT 320

#define SCREEN_COLOR_BLACK   0x0000
#define SCREEN_COLOR_WHITE   0xFFFF
#define SCREEN_COLOR_RED     0xF800
#define SCREEN_COLOR_GREEN   0x07E0
#define SCREEN_COLOR_BLUE    0x001F
#define SCREEN_COLOR_YELLOW  0xFFE0

typedef enum {
    SCREEN_FONT_STANDARD,
    SCREEN_FONT_MENU,
    SCREEN_FONT_COMPACT,
} screen_font_t;

void screen_init(void);
void screen_clear(uint16_t color);
void screen_draw_pixel(int x, int y, uint16_t color);
void screen_draw_rect(int x, int y, int width, int height, uint16_t color);
void screen_blend_rect(int x, int y, int width, int height, uint16_t color, uint8_t alpha);
void screen_present(void);
void screen_present_region(int x, int y, int width, int height);
void screen_present_rgb565_be(const uint8_t *framebuffer, size_t length);
void screen_set_enabled(bool enabled);
uint16_t screen_rgb(uint8_t red, uint8_t green, uint8_t blue);
void screen_draw_image(int x, int y, int width, int height, const uint16_t *image);
int screen_text_width(screen_font_t font, const char *text);
void screen_draw_text(screen_font_t font, int x, int y, const char *text, uint16_t color);
