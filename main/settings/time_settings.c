#include "settings/time_settings.h"

#include <stdio.h>
#include <string.h>

#include "assets/theme_menu.h"
#include "screen.h"
#include "ui/chrome.h"

static int item_count(void *context)
{
    (void)context;
    return 3;
}

static bool get_item(void *context, int index, list_item_t *item)
{
    (void)context;
    clock_datetime_t current;
    clock_service_get(&current);
    *item = (list_item_t){.icon = UI_ICON_CLOCK};
    if (index == 0) {
        snprintf(item->title, sizeof(item->title), "Date  %04d-%02d-%02d",
                 current.year, current.month, current.day);
    } else if (index == 1) {
        snprintf(item->title, sizeof(item->title), "Time  %02d:%02d",
                 current.hour, current.minute);
    } else if (index == 2) {
        strncpy(item->title, "Sync from internet", sizeof(item->title) - 1);
        item->icon = UI_ICON_REFRESH;
        item->style = LIST_ITEM_BUTTON;
    } else {
        return false;
    }
    return true;
}

static list_source_t time_source(time_settings_t *settings)
{
    return (list_source_t){item_count, get_item, settings};
}

static int64_t minute_stamp(const clock_datetime_t *value)
{
    return (((((int64_t)value->year * 13 + value->month) * 32 + value->day) *
              24 + value->hour) * 60 + value->minute);
}

static void invalidate_list(time_settings_t *settings, int64_t now_us)
{
    for (int slot = 0; slot < LIST_CACHE_SIZE; ++slot)
        settings->list.cache[slot].index = -1;
    settings->list.focused_at_us = now_us;
    clock_datetime_t current;
    clock_service_get(&current);
    settings->displayed_minute = minute_stamp(&current);
}

static bool leap_year(int year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static int days_in_month(int year, int month)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30,
                                   31, 31, 30, 31, 30, 31};
    if (month == 2 && leap_year(year)) return 29;
    return days[month - 1];
}

static int wrapped(int value, int minimum, int maximum)
{
    if (value < minimum) return maximum;
    if (value > maximum) return minimum;
    return value;
}

void time_settings_init(time_settings_t *settings)
{
    *settings = (time_settings_t){0};
    list_view_init(&settings->list, 52, 28, SCREEN_FONT_STANDARD);
}

void time_settings_open(time_settings_t *settings, int64_t now_us)
{
    time_settings_init(settings);
    settings->service_revision = clock_service_revision();
    invalidate_list(settings, now_us);
}

bool time_settings_move(time_settings_t *settings, int direction, int64_t now_us)
{
    if (settings->page == TIME_SETTINGS_LIST) {
        list_source_t source = time_source(settings);
        return list_view_move(&settings->list, &source, direction, now_us);
    }

    if (settings->page == TIME_SETTINGS_EDIT_DATE) {
        if (settings->edit_field == 0)
            settings->draft.year = wrapped(settings->draft.year + direction, 2020, 2099);
        else if (settings->edit_field == 1)
            settings->draft.month = wrapped(settings->draft.month + direction, 1, 12);
        else {
            int maximum = days_in_month(settings->draft.year, settings->draft.month);
            settings->draft.day = wrapped(settings->draft.day + direction, 1, maximum);
        }
        int maximum = days_in_month(settings->draft.year, settings->draft.month);
        if (settings->draft.day > maximum) settings->draft.day = maximum;
    } else {
        if (settings->edit_field == 0)
            settings->draft.hour = wrapped(settings->draft.hour + direction, 0, 23);
        else settings->draft.minute = wrapped(settings->draft.minute + direction, 0, 59);
    }
    return true;
}

void time_settings_select(time_settings_t *settings, int64_t now_us)
{
    if (settings->page == TIME_SETTINGS_LIST) {
        if (settings->list.selected == 2) {
            clock_service_sync_from_internet();
            settings->service_revision = clock_service_revision();
            invalidate_list(settings, now_us);
            return;
        }
        clock_service_get(&settings->draft);
        settings->edit_field = 0;
        settings->page = settings->list.selected == 0 ?
            TIME_SETTINGS_EDIT_DATE : TIME_SETTINGS_EDIT_TIME;
        return;
    }

    int last_field = settings->page == TIME_SETTINGS_EDIT_DATE ? 2 : 1;
    if (settings->edit_field < last_field) {
        settings->edit_field++;
        return;
    }

    if (settings->page == TIME_SETTINGS_EDIT_DATE)
        clock_service_set_date(settings->draft.year, settings->draft.month,
                               settings->draft.day);
    else clock_service_set_time(settings->draft.hour, settings->draft.minute);
    settings->page = TIME_SETTINGS_LIST;
    settings->service_revision = clock_service_revision();
    invalidate_list(settings, now_us);
}

bool time_settings_go_back(time_settings_t *settings, int64_t now_us)
{
    if (settings->page == TIME_SETTINGS_LIST) return false;
    settings->page = TIME_SETTINGS_LIST;
    invalidate_list(settings, now_us);
    return true;
}

bool time_settings_sync(time_settings_t *settings, int64_t now_us)
{
    clock_datetime_t current;
    clock_service_get(&current);
    int64_t stamp = minute_stamp(&current);
    uint32_t revision = clock_service_revision();
    if (revision == settings->service_revision && stamp == settings->displayed_minute)
        return false;
    settings->service_revision = revision;
    if (settings->page == TIME_SETTINGS_LIST) invalidate_list(settings, now_us);
    return settings->page == TIME_SETTINGS_LIST;
}

static const char *sync_message(void)
{
    switch (clock_service_sync_state()) {
        case CLOCK_SYNC_IN_PROGRESS: return "Getting internet time...";
        case CLOCK_SYNC_COMPLETE: return "Date and time updated";
        case CLOCK_SYNC_NO_NETWORK: return "Connect to WiFi first";
        case CLOCK_SYNC_FAILED: return "Time update failed";
        case CLOCK_SYNC_IDLE:
        default: return "";
    }
}

static void draw_field(int x, int y, const char *text, bool selected)
{
    if (selected) {
        screen_blend_rect(x - 6, y - 2, 66, 38, SCREEN_COLOR_WHITE, 5);
        screen_blend_rect(x - 6, y - 2, 3, 38, SCREEN_COLOR_WHITE, 11);
    }
    screen_draw_text(SCREEN_FONT_MENU, x, y, text, SCREEN_COLOR_WHITE);
}

static void draw_editor(const time_settings_t *settings)
{
    char value[8];
    if (settings->page == TIME_SETTINGS_EDIT_DATE) {
        screen_draw_text(SCREEN_FONT_STANDARD, 18, 55,
                         "Set date", SCREEN_COLOR_WHITE);
        snprintf(value, sizeof(value), "%04d", settings->draft.year);
        draw_field(18, 112, value, settings->edit_field == 0);
        snprintf(value, sizeof(value), "%02d", settings->draft.month);
        draw_field(108, 112, value, settings->edit_field == 1);
        snprintf(value, sizeof(value), "%02d", settings->draft.day);
        draw_field(178, 112, value, settings->edit_field == 2);
        screen_draw_text(SCREEN_FONT_MENU, 87, 112, "-", SCREEN_COLOR_WHITE);
        screen_draw_text(SCREEN_FONT_MENU, 157, 112, "-", SCREEN_COLOR_WHITE);
        screen_draw_text(SCREEN_FONT_COMPACT, 18, 178,
                         "Year       Month      Day", SCREEN_COLOR_WHITE);
    } else {
        screen_draw_text(SCREEN_FONT_STANDARD, 18, 55,
                         "Set time", SCREEN_COLOR_WHITE);
        snprintf(value, sizeof(value), "%02d", settings->draft.hour);
        draw_field(58, 112, value, settings->edit_field == 0);
        snprintf(value, sizeof(value), "%02d", settings->draft.minute);
        draw_field(142, 112, value, settings->edit_field == 1);
        screen_draw_text(SCREEN_FONT_MENU, 116, 112, ":", SCREEN_COLOR_WHITE);
        screen_draw_text(SCREEN_FONT_COMPACT, 55, 178,
                         "Hour          Minute", SCREEN_COLOR_WHITE);
    }
    screen_draw_text(SCREEN_FONT_COMPACT, 18, 226,
                     "U/D changes the selected value", SCREEN_COLOR_WHITE);
}

void time_settings_draw(time_settings_t *settings, int64_t now_us)
{
    bool editing = settings->page != TIME_SETTINGS_LIST;
    int last_field = settings->page == TIME_SETTINGS_EDIT_DATE ? 2 : 1;
    const char *left = editing ?
        (settings->edit_field == last_field ? "Save" : "Next") : "Select";
    chrome_draw(theme_menu_image, left, editing ? "Cancel" : "Back");
    if (editing) {
        draw_editor(settings);
    } else {
        list_source_t source = time_source(settings);
        list_view_draw(&settings->list, &source, now_us);
        screen_draw_text(SCREEN_FONT_COMPACT, 14, 226,
                         sync_message(), SCREEN_COLOR_WHITE);
    }
    screen_present();
}

