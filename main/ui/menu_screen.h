#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui/list_view.h"

typedef enum {
    MENU_ROOT,
    MENU_GAMES,
    MENU_SETTINGS,
} menu_page_t;

typedef enum {
    MENU_ACTION_GAMES,
    MENU_ACTION_ALARM,
    MENU_ACTION_CONTACTS,
    MENU_ACTION_SETTINGS,
    MENU_ACTION_PHONE,
    MENU_ACTION_FILES,
    MENU_ACTION_WARRIOR,
    MENU_ACTION_WIFI,
    MENU_ACTION_TIME,
    MENU_ACTION_NOTES,
    MENU_ACTION_TELEGRAM,
} menu_action_t;

typedef struct {
    menu_page_t page;
    list_view_t list;
} menu_screen_t;

void menu_screen_open(menu_screen_t *menu, menu_page_t page, int64_t now_us);
bool menu_screen_move(menu_screen_t *menu, int direction, int64_t now_us);
menu_action_t menu_screen_selected_action(menu_screen_t *menu);
void menu_screen_draw(menu_screen_t *menu, int64_t now_us);
