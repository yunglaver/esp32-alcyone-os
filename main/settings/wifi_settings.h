#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui/list_view.h"

typedef enum {
    WIFI_SETTINGS_NETWORKS,
    WIFI_SETTINGS_PASSWORD,
} wifi_settings_page_t;

typedef struct {
    wifi_settings_page_t page;
    list_view_t list;
    char selected_ssid[33];
    uint32_t service_revision;
    bool connect_requested;
    bool disconnected_by_user;
} wifi_settings_t;

void wifi_settings_init(wifi_settings_t *settings);
bool wifi_settings_open(wifi_settings_t *settings, int64_t now_us);
bool wifi_settings_move(wifi_settings_t *settings, int direction, int64_t now_us);
void wifi_settings_select(wifi_settings_t *settings, int64_t now_us);
bool wifi_settings_go_back(wifi_settings_t *settings, int64_t now_us);
bool wifi_settings_sync(wifi_settings_t *settings, int64_t now_us);
void wifi_settings_draw(wifi_settings_t *settings, int64_t now_us);
