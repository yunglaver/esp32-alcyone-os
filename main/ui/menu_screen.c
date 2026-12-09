#include "ui/menu_screen.h"

#include <string.h>

#include "assets/theme_menu.h"
#include "screen.h"
#include "ui/chrome.h"

typedef struct {
    menu_action_t id;
    const char *title;
    ui_icon_t icon;
} menu_item_definition_t;

static const menu_item_definition_t s_root_items[] = {
    {MENU_ACTION_GAMES, "Games", UI_ICON_GAME},
    {MENU_ACTION_ALARM, "Alarm", UI_ICON_APP},
    {MENU_ACTION_CONTACTS, "Contacts", UI_ICON_APP},
    {MENU_ACTION_TELEGRAM, "Telegram", UI_ICON_APP},
    {MENU_ACTION_NOTES, "Notes", UI_ICON_FILE},
    {MENU_ACTION_SETTINGS, "Settings", UI_ICON_APP},
    {MENU_ACTION_PHONE, "Phone", UI_ICON_APP},
    {MENU_ACTION_FILES, "Files", UI_ICON_FOLDER},
};

static const menu_item_definition_t s_game_items[] = {
    {MENU_ACTION_WARRIOR, "Forgotten Warrior", UI_ICON_GAME},
};

static const menu_item_definition_t s_settings_items[] = {
    {MENU_ACTION_WIFI, "WiFi", UI_ICON_APP},
    {MENU_ACTION_TIME, "Date & time", UI_ICON_CLOCK},
};

static const menu_item_definition_t *items_for(const menu_screen_t *menu, int *count)
{
    if (menu->page == MENU_GAMES) {
        *count = sizeof(s_game_items) / sizeof(s_game_items[0]);
        return s_game_items;
    }
    if (menu->page == MENU_SETTINGS) {
        *count = sizeof(s_settings_items) / sizeof(s_settings_items[0]);
        return s_settings_items;
    }
    *count = sizeof(s_root_items) / sizeof(s_root_items[0]);
    return s_root_items;
}

static int item_count(void *context)
{
    int count;
    items_for(context, &count);
    return count;
}

static bool get_item(void *context, int index, list_item_t *item)
{
    menu_screen_t *menu = context;
    int count;
    const menu_item_definition_t *items = items_for(menu, &count);
    if (index < 0 || index >= count) return false;
    *item = (list_item_t){0};
    strncpy(item->title, items[index].title, sizeof(item->title) - 1);
    item->icon = items[index].icon;
    return true;
}

void menu_screen_open(menu_screen_t *menu, menu_page_t page, int64_t now_us)
{
    *menu = (menu_screen_t){.page = page};
    list_view_init(&menu->list, 44, 30, SCREEN_FONT_MENU);
    menu->list.focused_at_us = now_us;
}

bool menu_screen_move(menu_screen_t *menu, int direction, int64_t now_us)
{
    const list_source_t source = {item_count, get_item, menu};
    return list_view_move(&menu->list, &source, direction, now_us);
}

menu_action_t menu_screen_selected_action(menu_screen_t *menu)
{
    int count;
    const menu_item_definition_t *items = items_for(menu, &count);
    if (menu->list.selected < 0 || menu->list.selected >= count) return -1;
    return items[menu->list.selected].id;
}

void menu_screen_draw(menu_screen_t *menu, int64_t now_us)
{
    const list_source_t source = {item_count, get_item, menu};
    chrome_draw(theme_menu_image, "Select", "Back");
    list_view_draw(&menu->list, &source, now_us);
    screen_present();
}
