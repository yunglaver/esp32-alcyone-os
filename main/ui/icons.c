#include "ui/icons.h"

static void draw_file(int x, int y, int size)
{
    uint16_t paper = screen_rgb(235, 238, 242);
    uint16_t edge = screen_rgb(72, 78, 88);
    screen_draw_rect(x + 2, y, size - 4, size, edge);
    screen_draw_rect(x + 4, y + 2, size - 8, size - 4, paper);
    screen_draw_rect(x + size - 8, y + 2, 4, 4, screen_rgb(170, 180, 190));
}

static void draw_folder(int x, int y, int size)
{
    uint16_t shadow = screen_rgb(126, 73, 9);
    uint16_t orange = screen_rgb(239, 154, 34);
    screen_draw_rect(x + 2, y + size / 4, size - 4, size * 2 / 3, shadow);
    screen_draw_rect(x + 4, y + size / 4 - 3, size / 2, 6, orange);
    screen_draw_rect(x + 4, y + size / 4 + 2, size - 8, size / 2, orange);
}

static void draw_wifi(int x, int y, int size)
{
    uint16_t color = screen_rgb(220, 235, 248);
    screen_draw_rect(x + 2, y + 4, size - 4, 3, color);
    screen_draw_rect(x + 5, y + 10, size - 10, 3, color);
    screen_draw_rect(x + size / 2 - 2, y + 16, 4, 4, color);
}

static void draw_refresh(int x, int y, int size)
{
    uint16_t color = screen_rgb(126, 210, 151);
    screen_draw_rect(x + 5, y + 3, size - 10, 3, color);
    screen_draw_rect(x + size - 8, y + 5, 3, size - 10, color);
    screen_draw_rect(x + 5, y + size - 6, size - 10, 3, color);
    screen_draw_rect(x + 3, y + 6, 3, size - 11, color);
    screen_draw_rect(x + size - 11, y + 1, 8, 3, color);
    screen_draw_rect(x + size - 6, y + 1, 3, 8, color);
}

static void draw_clock(int x, int y, int size)
{
    uint16_t face = screen_rgb(220, 232, 240);
    uint16_t hand = screen_rgb(62, 86, 108);
    screen_draw_rect(x + 3, y + 3, size - 6, size - 6, face);
    screen_draw_rect(x + size / 2 - 1, y + 7, 3, size / 2 - 5, hand);
    screen_draw_rect(x + size / 2, y + size / 2, size / 4, 3, hand);
}

void ui_icon_draw(ui_icon_t icon, int x, int y, int size)
{
    if (icon == UI_ICON_FOLDER) {
        draw_folder(x, y, size);
        return;
    }
    if (icon == UI_ICON_FILE) {
        draw_file(x, y, size);
        return;
    }
    if (icon == UI_ICON_WIFI) {
        draw_wifi(x, y, size);
        return;
    }
    if (icon == UI_ICON_REFRESH) {
        draw_refresh(x, y, size);
        return;
    }
    if (icon == UI_ICON_CLOCK) {
        draw_clock(x, y, size);
        return;
    }

    uint16_t base = icon == UI_ICON_GAME ? screen_rgb(125, 36, 38) :
        screen_rgb(72, 103, 135);
    screen_draw_rect(x, y, size, size, screen_rgb(22, 27, 32));
    screen_draw_rect(x + 2, y + 2, size - 4, size - 4, base);
    screen_draw_text(SCREEN_FONT_COMPACT, x + size / 3, y - 1,
                     icon == UI_ICON_GAME ? "W" : "+", SCREEN_COLOR_WHITE);
}
