#include "ui/chrome.h"

#include "screen.h"
#include "ui/status_bar.h"

static const uint16_t *s_background;

static void draw_status_bar(void)
{
    screen_blend_rect(0, 0, SCREEN_WIDTH, 24, SCREEN_COLOR_BLACK, 9);
    status_bar_draw();
}

void chrome_draw(const uint16_t *background,
                 const char *left_action, const char *right_action)
{
    s_background = background;
    screen_draw_image(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, background);

    /* The system chrome is shared by every native OS screen. */
    draw_status_bar();
    screen_blend_rect(0, 296, SCREEN_WIDTH, 24, SCREEN_COLOR_BLACK, 10);
    screen_draw_text(SCREEN_FONT_COMPACT, 7, 294, left_action, SCREEN_COLOR_WHITE);

    int right_width = screen_text_width(SCREEN_FONT_COMPACT, right_action);
    screen_draw_text(SCREEN_FONT_COMPACT, 233 - right_width, 294,
                     right_action, SCREEN_COLOR_WHITE);

}

void chrome_tick(void)
{
    if (s_background == NULL || !status_bar_changed()) return;
    screen_draw_image(0, 0, SCREEN_WIDTH, 24, s_background);
    draw_status_bar();
    screen_present_region(0, 0, SCREEN_WIDTH, 24);
}
