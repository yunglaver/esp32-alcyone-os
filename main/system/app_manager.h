#pragma once

#include "apps/warrior.h"
#include "apps/file_browser.h"
#include "settings/wifi_settings.h"
#include "settings/time_settings.h"
#include "apps/notes.h"
#include "apps/telegram.h"
#include "system/input.h"
#include "ui/menu_screen.h"

typedef enum {
    SYSTEM_VIEW_HOME,
    SYSTEM_VIEW_MENU,
    SYSTEM_VIEW_GAMES,
    SYSTEM_VIEW_SETTINGS,
    SYSTEM_VIEW_WIFI,
    SYSTEM_VIEW_TIME,
    SYSTEM_VIEW_NOTES,
    SYSTEM_VIEW_TELEGRAM,
    SYSTEM_VIEW_FILES,
    SYSTEM_VIEW_APPLICATION,
    SYSTEM_VIEW_CLOSING_APPLICATION,
} system_view_t;

typedef struct {
    system_view_t view;
    warrior_app_t warrior;
    file_browser_t files;
    wifi_settings_t wifi;
    time_settings_t time;
    notes_app_t notes;
    telegram_app_t telegram;
    menu_screen_t menu;
    int64_t last_file_render_us;
} app_manager_t;

void app_manager_init(app_manager_t *manager);
void app_manager_handle_input(app_manager_t *manager, input_event_t event);
void app_manager_tick(app_manager_t *manager);
