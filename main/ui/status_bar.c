#include "ui/status_bar.h"

#include "esp_timer.h"
#include "screen.h"
#include "system/clock_service.h"

#define BATTERY_FRAME_COUNT 5
#define CHARGE_FRAME_TIME_US 400000
#define STATUS_TIME_X 169

/*
 * Temporary product decision: until battery sensing is implemented, the UI
 * deliberately stays in charging mode. Later the power service will call the
 * setters below with the detected mode and level; no detection is done here.
 */
static status_battery_mode_t s_battery_mode = STATUS_BATTERY_CHARGING;
static uint8_t s_battery_level = BATTERY_FRAME_COUNT - 1;
static int s_last_frame = -1;
static int s_last_clock_minute = -1;
static bool s_network_connected;
static int s_last_network_state = -1;

static int battery_frame(int64_t now_us)
{
    if (s_battery_mode == STATUS_BATTERY_CHARGING)
        return (now_us / CHARGE_FRAME_TIME_US) % BATTERY_FRAME_COUNT;
    return s_battery_level;
}

static int clock_minute_key(void)
{
    clock_datetime_t value;
    clock_service_get(&value);
    return (((value.year * 13 + value.month) * 32 + value.day) * 24 +
            value.hour) * 60 + value.minute;
}

void status_bar_set_battery_mode(status_battery_mode_t mode)
{
    s_battery_mode = mode;
    s_last_frame = -1;
}

void status_bar_set_battery_level(uint8_t level)
{
    s_battery_level = level >= BATTERY_FRAME_COUNT ? BATTERY_FRAME_COUNT - 1 : level;
    s_last_frame = -1;
}

void status_bar_set_network_connected(bool connected)
{
    s_network_connected = connected;
    s_last_network_state = -1;
}

bool status_bar_changed(void)
{
    int64_t now_us = esp_timer_get_time();
    int frame = battery_frame(now_us);
    int minute = clock_minute_key();
    if (frame == s_last_frame && minute == s_last_clock_minute &&
        s_last_network_state == (int)s_network_connected) return false;
    s_last_frame = frame;
    s_last_clock_minute = minute;
    s_last_network_state = s_network_connected;
    return true;
}

static void draw_wifi_connected(int x, int y)
{
    uint16_t color = screen_rgb(230, 235, 240);
    screen_draw_rect(x, y, 15, 2, color);
    screen_draw_rect(x + 2, y + 4, 11, 2, color);
    screen_draw_rect(x + 5, y + 8, 5, 2, color);
    screen_draw_rect(x + 7, y + 12, 2, 2, color);
}

static void draw_no_network(int x, int y)
{
    uint16_t inactive = screen_rgb(110, 118, 126);
    uint16_t warning = screen_rgb(235, 72, 72);
    for (int bar = 0; bar < 4; ++bar) {
        int height = 3 + bar * 3;
        screen_draw_rect(x + bar * 4, y + 12 - height, 2, height, inactive);
    }
    for (int pixel = 0; pixel < 13; ++pixel) {
        screen_draw_pixel(x + pixel, y + 1 + pixel * 10 / 12, warning);
        if (pixel + 1 < 13)
            screen_draw_pixel(x + pixel, y + 2 + pixel * 10 / 12, warning);
    }
}

static void draw_battery(int x, int y, int frame)
{
    uint16_t outline = screen_rgb(230, 235, 240);
    uint16_t fill = screen_rgb(105, 220, 118);
    screen_draw_rect(x, y, 22, 12, outline);
    screen_draw_rect(x + 2, y + 2, 18, 8, screen_rgb(28, 31, 36));
    screen_draw_rect(x + 22, y + 3, 2, 6, outline);

    /* Five Nokia-style frames: empty, quarter, half, three-quarter, full. */
    for (int segment = 0; segment < frame; ++segment)
        screen_draw_rect(x + 3 + segment * 4, y + 3, 3, 6, fill);
}

void status_bar_draw(void)
{
    int64_t now_us = esp_timer_get_time();
    clock_datetime_t date_time;
    clock_service_get(&date_time);
    int hours = date_time.hour;
    int minutes = date_time.minute;
    char time_text[6] = {
        (char)('0' + hours / 10),
        (char)('0' + hours % 10),
        ':',
        (char)('0' + minutes / 10),
        (char)('0' + minutes % 10),
        '\0',
    };

    if (s_network_connected) draw_wifi_connected(7, 5);
    else draw_no_network(7, 6);
    draw_battery(210, 6, battery_frame(now_us));
    screen_draw_text(SCREEN_FONT_COMPACT, STATUS_TIME_X, 0,
                     time_text, SCREEN_COLOR_WHITE);
}
