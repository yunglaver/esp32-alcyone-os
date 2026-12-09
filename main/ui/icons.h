#pragma once

#include "screen.h"

typedef enum {
    UI_ICON_APP,
    UI_ICON_GAME,
    UI_ICON_FOLDER,
    UI_ICON_FILE,
    UI_ICON_WIFI,
    UI_ICON_REFRESH,
    UI_ICON_CLOCK,
} ui_icon_t;

void ui_icon_draw(ui_icon_t icon, int x, int y, int size);
