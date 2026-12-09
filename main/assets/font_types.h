#pragma once

#include <stdint.h>

typedef struct {
    uint32_t codepoint;
    uint32_t bitmap_offset;
    uint8_t width;
    uint8_t advance;
} screen_glyph_t;
