#include "ui/home.h"

#include "screen.h"
#include "assets/theme_home.h"
#include "ui/chrome.h"

void home_screen_draw(void)
{
    chrome_draw(theme_home_image, "Menu", "");
    screen_present();
}

void home_screen_show_message(const char *message)
{
    home_screen_draw();
    screen_draw_rect(14, 132, 212, 56, SCREEN_COLOR_WHITE);
    screen_draw_text(SCREEN_FONT_STANDARD, 24, 151, message, SCREEN_COLOR_BLACK);
    screen_present();
}
