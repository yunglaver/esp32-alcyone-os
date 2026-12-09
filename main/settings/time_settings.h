#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "system/clock_service.h"
#include "ui/list_view.h"

typedef enum {
    TIME_SETTINGS_LIST,
    TIME_SETTINGS_EDIT_DATE,
    TIME_SETTINGS_EDIT_TIME,
} time_settings_page_t;

typedef struct {
    time_settings_page_t page;
    list_view_t list;
    clock_datetime_t draft;
    int edit_field;
    int64_t displayed_minute;
    uint32_t service_revision;
} time_settings_t;

void time_settings_init(time_settings_t *settings);
void time_settings_open(time_settings_t *settings, int64_t now_us);
bool time_settings_move(time_settings_t *settings, int direction, int64_t now_us);
void time_settings_select(time_settings_t *settings, int64_t now_us);
bool time_settings_go_back(time_settings_t *settings, int64_t now_us);
bool time_settings_sync(time_settings_t *settings, int64_t now_us);
void time_settings_draw(time_settings_t *settings, int64_t now_us);

