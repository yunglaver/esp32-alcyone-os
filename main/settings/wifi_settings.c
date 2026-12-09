#include "settings/wifi_settings.h"

#include <string.h>

#include "assets/theme_menu.h"
#include "screen.h"
#include "system/wifi_service.h"
#include "ui/chrome.h"

#define DEFAULT_WIFI_PASSWORD "A62vu4xetf"

static int network_item_count(void *context)
{
    (void)context;
    return 2 + (wifi_service_is_enabled() ? wifi_service_network_count() : 0);
}

static bool network_item(void *context, int index, list_item_t *item)
{
    (void)context;
    *item = (list_item_t){0};
    if (index == 0) {
        strncpy(item->title, "WiFi", sizeof(item->title) - 1);
        item->icon = UI_ICON_WIFI;
        item->style = LIST_ITEM_TOGGLE;
        item->toggle_on = wifi_service_is_enabled();
        return true;
    }
    if (index == 1) {
        strncpy(item->title, "Refresh", sizeof(item->title) - 1);
        item->icon = UI_ICON_REFRESH;
        item->style = LIST_ITEM_BUTTON;
        item->disabled = !wifi_service_is_enabled();
        return true;
    }
    if (!wifi_service_network_name(index - 2, item->title, sizeof(item->title)))
        return false;
    item->icon = UI_ICON_WIFI;
    return true;
}

static list_source_t network_source(wifi_settings_t *settings)
{
    return (list_source_t){network_item_count, network_item, settings};
}

static void reset_network_list(wifi_settings_t *settings, int64_t now_us)
{
    list_view_init(&settings->list, 40, 27, SCREEN_FONT_STANDARD);
    settings->list.focused_at_us = now_us;
}

void wifi_settings_init(wifi_settings_t *settings)
{
    *settings = (wifi_settings_t){0};
    reset_network_list(settings, 0);
}

bool wifi_settings_open(wifi_settings_t *settings, int64_t now_us)
{
    wifi_settings_init(settings);
    if (!wifi_service_init()) return false;
    settings->page = WIFI_SETTINGS_NETWORKS;
    settings->service_revision = wifi_service_revision();
    if (wifi_service_is_enabled()) wifi_service_start_scan();
    settings->service_revision = wifi_service_revision();
    reset_network_list(settings, now_us);
    return true;
}

bool wifi_settings_move(wifi_settings_t *settings, int direction, int64_t now_us)
{
    if (settings->page != WIFI_SETTINGS_NETWORKS) return false;
    list_source_t source = network_source(settings);
    return list_view_move(&settings->list, &source, direction, now_us);
}

void wifi_settings_select(wifi_settings_t *settings, int64_t now_us)
{
    if (settings->page == WIFI_SETTINGS_PASSWORD) {
        if (wifi_service_is_connected_to(settings->selected_ssid)) {
            settings->disconnected_by_user = wifi_service_disconnect();
            settings->connect_requested = false;
        } else {
            settings->connect_requested = wifi_service_connect(
                settings->selected_ssid, DEFAULT_WIFI_PASSWORD
            );
            settings->disconnected_by_user = false;
        }
        settings->service_revision = wifi_service_revision();
        return;
    }

    if (settings->list.selected == 0) {
        bool enable = !wifi_service_is_enabled();
        wifi_service_set_enabled(enable);
        settings->service_revision = wifi_service_revision();
        reset_network_list(settings, now_us);
        return;
    }

    if (settings->list.selected == 1) {
        if (wifi_service_is_enabled()) wifi_service_start_scan();
        settings->service_revision = wifi_service_revision();
        reset_network_list(settings, now_us);
        return;
    }

    if (wifi_service_network_name(settings->list.selected - 2,
                                  settings->selected_ssid,
                                  sizeof(settings->selected_ssid))) {
        settings->page = WIFI_SETTINGS_PASSWORD;
        settings->connect_requested = false;
        settings->disconnected_by_user = false;
    }
}

bool wifi_settings_go_back(wifi_settings_t *settings, int64_t now_us)
{
    if (settings->page != WIFI_SETTINGS_PASSWORD) return false;
    settings->page = WIFI_SETTINGS_NETWORKS;
    reset_network_list(settings, now_us);
    return true;
}

bool wifi_settings_sync(wifi_settings_t *settings, int64_t now_us)
{
    uint32_t revision = wifi_service_revision();
    if (revision == settings->service_revision) return false;
    settings->service_revision = revision;
    if (settings->page == WIFI_SETTINGS_NETWORKS)
        reset_network_list(settings, now_us);
    return true;
}

static const char *connection_message(const wifi_settings_t *settings)
{
    if (wifi_service_is_connected_to(settings->selected_ssid)) return "Connected";
    if (settings->disconnected_by_user) return "Disconnected";
    if (!settings->connect_requested) return "";
    switch (wifi_service_connection_state()) {
        case WIFI_CONNECTION_CONNECTING: return "Connecting...";
        case WIFI_CONNECTION_CONNECTED: return "Connected";
        case WIFI_CONNECTION_FAILED: return "Connection failed";
        case WIFI_CONNECTION_IDLE:
        default: return "Not connected";
    }
}

static void draw_password_page(wifi_settings_t *settings)
{
    screen_draw_text(SCREEN_FONT_COMPACT, 14, 31, "Network", SCREEN_COLOR_WHITE);
    screen_draw_text(SCREEN_FONT_STANDARD, 14, 55,
                     settings->selected_ssid, SCREEN_COLOR_WHITE);

    screen_draw_text(SCREEN_FONT_COMPACT, 14, 100, "Password", SCREEN_COLOR_WHITE);
    screen_blend_rect(10, 126, 220, 42, SCREEN_COLOR_WHITE, 4);
    screen_draw_text(SCREEN_FONT_STANDARD, 18, 129,
                     DEFAULT_WIFI_PASSWORD, SCREEN_COLOR_WHITE);

    screen_blend_rect(10, 190, 220, 46, SCREEN_COLOR_WHITE, 5);
    screen_blend_rect(10, 190, 3, 46, SCREEN_COLOR_WHITE, 11);
    const char *action = wifi_service_is_connected_to(settings->selected_ssid) ?
        "Disconnect" : "Connect";
    screen_draw_text(SCREEN_FONT_MENU, 26, 198, action, SCREEN_COLOR_WHITE);

    screen_draw_text(SCREEN_FONT_COMPACT, 14, 250,
                     connection_message(settings), SCREEN_COLOR_WHITE);
}

void wifi_settings_draw(wifi_settings_t *settings, int64_t now_us)
{
    const char *left_action = settings->page == WIFI_SETTINGS_NETWORKS &&
        wifi_service_is_scanning() ? "Scanning..." : "Select";
    chrome_draw(theme_menu_image, left_action, "Back");

    if (settings->page == WIFI_SETTINGS_NETWORKS) {
        list_source_t source = network_source(settings);
        list_view_draw(&settings->list, &source, now_us);
    } else {
        draw_password_page(settings);
    }
    screen_present();
}
