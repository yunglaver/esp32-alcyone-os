#include "system/app_manager.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "ui/chrome.h"
#include "ui/home.h"
#include "system/clock_service.h"
#include "system/wifi_service.h"
#include "telegram/telegram_key_service.h"

static const char *TAG = "APP_MANAGER";

void app_manager_init(app_manager_t *manager)
{
    *manager = (app_manager_t){.view = SYSTEM_VIEW_HOME};
    warrior_app_init(&manager->warrior);
    file_browser_init(&manager->files);
    wifi_settings_init(&manager->wifi);
    time_settings_init(&manager->time);
    notes_app_init(&manager->notes);
    telegram_app_init(&manager->telegram);
    /* Initialize lwIP/event infrastructure at OS startup while leaving the WiFi
       radio off. Network clients must never reach socket() before tcpip_init. */
    if (!wifi_service_init()) ESP_LOGE(TAG, "WiFi service initialization failed");
    clock_service_init();
    telegram_key_service_init();
    home_screen_draw();
}

static void open_menu(app_manager_t *manager, menu_page_t page)
{
    if (page == MENU_GAMES) manager->view = SYSTEM_VIEW_GAMES;
    else if (page == MENU_SETTINGS) manager->view = SYSTEM_VIEW_SETTINGS;
    else manager->view = SYSTEM_VIEW_MENU;
    menu_screen_open(&manager->menu, page, esp_timer_get_time());
    menu_screen_draw(&manager->menu, esp_timer_get_time());
}

static void open_wifi(app_manager_t *manager)
{
    int64_t now_us = esp_timer_get_time();
    if (!wifi_settings_open(&manager->wifi, now_us)) {
        home_screen_show_message("WiFi unavailable");
        return;
    }
    manager->view = SYSTEM_VIEW_WIFI;
    wifi_settings_draw(&manager->wifi, now_us);
}

static void open_notes(app_manager_t *manager)
{
    int64_t now_us = esp_timer_get_time();
    notes_app_open(&manager->notes, now_us);
    manager->view = SYSTEM_VIEW_NOTES;
    notes_app_draw(&manager->notes, now_us);
}

static void open_telegram(app_manager_t *manager)
{
    int64_t now_us = esp_timer_get_time();
    telegram_app_open(&manager->telegram, now_us);
    manager->view = SYSTEM_VIEW_TELEGRAM;
    telegram_app_draw(&manager->telegram, now_us);
}

static void open_time_settings(app_manager_t *manager)
{
    int64_t now_us = esp_timer_get_time();
    time_settings_open(&manager->time, now_us);
    manager->view = SYSTEM_VIEW_TIME;
    time_settings_draw(&manager->time, now_us);
}

static void open_files(app_manager_t *manager)
{
    if (!file_browser_open(&manager->files)) {
        home_screen_show_message("Storage unavailable");
        return;
    }
    manager->view = SYSTEM_VIEW_FILES;
    manager->files.list.focused_at_us = esp_timer_get_time();
    file_browser_draw(&manager->files, esp_timer_get_time());
}

static void launch_warrior(app_manager_t *manager)
{
    file_browser_close(&manager->files);
    ESP_LOGI(TAG, "Opening Forgotten Warrior");
    if (warrior_app_start(&manager->warrior)) {
        manager->view = SYSTEM_VIEW_APPLICATION;
    } else {
        manager->view = SYSTEM_VIEW_GAMES;
        menu_screen_draw(&manager->menu, esp_timer_get_time());
    }
}

static void handle_menu_select(app_manager_t *manager)
{
    menu_action_t action = menu_screen_selected_action(&manager->menu);
    if (action == MENU_ACTION_GAMES) {
        open_menu(manager, MENU_GAMES);
    } else if (action == MENU_ACTION_SETTINGS) {
        open_menu(manager, MENU_SETTINGS);
    } else if (action == MENU_ACTION_FILES) {
        open_files(manager);
    } else if (action == MENU_ACTION_WARRIOR) {
        launch_warrior(manager);
    } else if (action == MENU_ACTION_WIFI) {
        open_wifi(manager);
    } else if (action == MENU_ACTION_TIME) {
        open_time_settings(manager);
    } else if (action == MENU_ACTION_NOTES) {
        open_notes(manager);
    } else if (action == MENU_ACTION_TELEGRAM) {
        open_telegram(manager);
    }
}

static void handle_native_input(app_manager_t *manager, input_event_t event)
{
    int64_t now_us = esp_timer_get_time();

    /* Text editors need RELEASED and HELD events; menu navigation uses PRESSED. */
    if (manager->view == SYSTEM_VIEW_NOTES) {
        if (notes_app_handle_input(&manager->notes, event, now_us)) {
            notes_app_draw(&manager->notes, now_us);
        }
        if (notes_app_take_exit(&manager->notes)) open_menu(manager, MENU_ROOT);
        return;
    }
    if (manager->view == SYSTEM_VIEW_TELEGRAM) {
        if (telegram_app_handle_input(&manager->telegram, event, now_us))
            telegram_app_draw(&manager->telegram, now_us);
        if (telegram_app_take_exit(&manager->telegram)) open_menu(manager, MENU_ROOT);
        return;
    }

    if (event.type != INPUT_EVENT_PRESSED) return;

    if (manager->view == SYSTEM_VIEW_HOME) {
        if (event.key == 'Y') open_menu(manager, MENU_ROOT);
        return;
    }
    if (manager->view == SYSTEM_VIEW_MENU || manager->view == SYSTEM_VIEW_GAMES ||
        manager->view == SYSTEM_VIEW_SETTINGS) {
        if (event.key == 'U' || event.key == 'D') {
            if (menu_screen_move(&manager->menu, event.key == 'U' ? -1 : 1, now_us))
                menu_screen_draw(&manager->menu, now_us);
        } else if (event.key == 'Y') {
            handle_menu_select(manager);
        } else if (event.key == 'N') {
            if (manager->view == SYSTEM_VIEW_GAMES ||
                manager->view == SYSTEM_VIEW_SETTINGS) open_menu(manager, MENU_ROOT);
            else {
                manager->view = SYSTEM_VIEW_HOME;
                home_screen_draw();
            }
        }
        return;
    }
    if (manager->view == SYSTEM_VIEW_WIFI) {
        if (event.key == 'U' || event.key == 'D') {
            if (wifi_settings_move(&manager->wifi,
                                   event.key == 'U' ? -1 : 1, now_us))
                wifi_settings_draw(&manager->wifi, now_us);
        } else if (event.key == 'Y') {
            wifi_settings_select(&manager->wifi, now_us);
            wifi_settings_draw(&manager->wifi, now_us);
        } else if (event.key == 'N') {
            if (wifi_settings_go_back(&manager->wifi, now_us))
                wifi_settings_draw(&manager->wifi, now_us);
            else open_menu(manager, MENU_SETTINGS);
        }
        return;
    }
    if (manager->view == SYSTEM_VIEW_TIME) {
        if (event.key == 'U' || event.key == 'D') {
            if (time_settings_move(&manager->time,
                                   event.key == 'U' ? -1 : 1, now_us))
                time_settings_draw(&manager->time, now_us);
        } else if (event.key == 'Y') {
            time_settings_select(&manager->time, now_us);
            time_settings_draw(&manager->time, now_us);
        } else if (event.key == 'N') {
            if (time_settings_go_back(&manager->time, now_us))
                time_settings_draw(&manager->time, now_us);
            else open_menu(manager, MENU_SETTINGS);
        }
        return;
    }
    if (manager->view == SYSTEM_VIEW_FILES) {
        if (event.key == 'U' || event.key == 'D') {
            if (file_browser_move(&manager->files, event.key == 'U' ? -1 : 1, now_us))
                file_browser_draw(&manager->files, now_us);
        } else if (event.key == 'Y') {
            if (file_browser_open_selected(&manager->files, now_us)) {
                manager->last_file_render_us = now_us;
                file_browser_draw(&manager->files, now_us);
            }
        } else if (event.key == 'N') {
            if (file_browser_go_to_parent(&manager->files, now_us)) {
                manager->last_file_render_us = now_us;
                file_browser_draw(&manager->files, now_us);
            } else {
                file_browser_close(&manager->files);
                open_menu(manager, MENU_ROOT);
            }
        }
    }
}

void app_manager_handle_input(app_manager_t *manager, input_event_t event)
{
    if (event.type == INPUT_EVENT_NONE) {
        return;
    }

    if (manager->view == SYSTEM_VIEW_APPLICATION ||
        manager->view == SYSTEM_VIEW_CLOSING_APPLICATION) {
        warrior_app_set_key(&manager->warrior,
            event.type == INPUT_EVENT_RELEASED ? 0 : event.key);
        if (event.type == INPUT_EVENT_HELD && event.key == '#') {
            ESP_LOGI(TAG, "Closing Forgotten Warrior");
            if (warrior_app_stop(&manager->warrior))
                manager->view = SYSTEM_VIEW_CLOSING_APPLICATION;
        }
    } else {
        handle_native_input(manager, event);
    }
}

void app_manager_tick(app_manager_t *manager)
{
    wifi_service_poll();
    telegram_key_service_poll();
    clock_service_poll();
    if (manager->view == SYSTEM_VIEW_WIFI) {
        int64_t now_us = esp_timer_get_time();
        if (wifi_settings_sync(&manager->wifi, now_us))
            wifi_settings_draw(&manager->wifi, now_us);
    }
    if (manager->view == SYSTEM_VIEW_FILES) {
        file_browser_tick(&manager->files);
        int64_t now_us = esp_timer_get_time();
        if (now_us - manager->last_file_render_us > 250000) {
            file_browser_draw(&manager->files, now_us);
            manager->last_file_render_us = now_us;
        }
    }
    if (manager->view == SYSTEM_VIEW_TIME) {
        int64_t now_us = esp_timer_get_time();
        if (time_settings_sync(&manager->time, now_us))
            time_settings_draw(&manager->time, now_us);
    }
    if (manager->view == SYSTEM_VIEW_NOTES) {
        int64_t now_us = esp_timer_get_time();
        if (notes_app_tick(&manager->notes, now_us)) {
            notes_app_draw(&manager->notes, now_us);
        } else {
            /* Status animations keep running without repainting the editor. */
            chrome_tick();
        }
    }
    if (manager->view == SYSTEM_VIEW_TELEGRAM) {
        int64_t now_us = esp_timer_get_time();
        if (telegram_app_tick(&manager->telegram, now_us))
            telegram_app_draw(&manager->telegram, now_us);
        else chrome_tick();
    }
    if (manager->view == SYSTEM_VIEW_HOME || manager->view == SYSTEM_VIEW_MENU ||
        manager->view == SYSTEM_VIEW_GAMES || manager->view == SYSTEM_VIEW_SETTINGS ||
        manager->view == SYSTEM_VIEW_WIFI || manager->view == SYSTEM_VIEW_TIME) {
        chrome_tick();
    }
    if (warrior_app_take_exit(&manager->warrior)) {
        open_menu(manager, MENU_GAMES);
    }
}
