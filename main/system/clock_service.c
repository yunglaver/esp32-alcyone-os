#include "system/clock_service.h"

#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "system/wifi_service.h"

#define CLOCK_SYNC_TIMEOUT_US 20000000

static const char *TAG = "CLOCK";
static clock_sync_state_t s_sync_state = CLOCK_SYNC_IDLE;
static uint32_t s_revision;
static bool s_sntp_active;
static volatile bool s_sync_received;
static int64_t s_sync_started_us;

static bool leap_year(int year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static int days_in_month(int year, int month)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30,
                                   31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && leap_year(year)) return 29;
    return days[month - 1];
}

static void time_sync_received(struct timeval *time_value)
{
    (void)time_value;
    s_sync_received = true;
}

static void stop_sntp(void)
{
    if (!s_sntp_active) return;
    esp_netif_sntp_deinit();
    s_sntp_active = false;
}

void clock_service_init(void)
{
    /* Alcyone currently uses the Serbia/Central-European local time zone. */
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();

    time_t now = time(NULL);
    struct tm local = {0};
    localtime_r(&now, &local);
    if (local.tm_year + 1900 >= 2024) return;

    /* Safe fallback until the user sets the clock or requests internet sync. */
    struct tm fallback = {
        .tm_year = 2026 - 1900,
        .tm_mon = 0,
        .tm_mday = 1,
        .tm_hour = 1,
        .tm_min = 53,
        .tm_isdst = -1,
    };
    struct timeval value = {.tv_sec = mktime(&fallback)};
    settimeofday(&value, NULL);
}

void clock_service_get(clock_datetime_t *date_time)
{
    if (date_time == NULL) return;
    time_t now = time(NULL);
    struct tm local = {0};
    localtime_r(&now, &local);
    *date_time = (clock_datetime_t){
        .year = local.tm_year + 1900,
        .month = local.tm_mon + 1,
        .day = local.tm_mday,
        .hour = local.tm_hour,
        .minute = local.tm_min,
        .second = local.tm_sec,
    };
}

static bool set_local_time(const clock_datetime_t *date_time)
{
    struct tm local = {
        .tm_year = date_time->year - 1900,
        .tm_mon = date_time->month - 1,
        .tm_mday = date_time->day,
        .tm_hour = date_time->hour,
        .tm_min = date_time->minute,
        .tm_sec = date_time->second,
        .tm_isdst = -1,
    };
    time_t seconds = mktime(&local);
    if (seconds == (time_t)-1) return false;
    struct timeval value = {.tv_sec = seconds};
    if (settimeofday(&value, NULL) != 0) return false;
    s_sync_state = CLOCK_SYNC_IDLE;
    s_revision++;
    return true;
}

bool clock_service_set_date(int year, int month, int day)
{
    if (year < 2020 || year > 2099 || day < 1 ||
        day > days_in_month(year, month)) return false;
    clock_datetime_t date_time;
    clock_service_get(&date_time);
    date_time.year = year;
    date_time.month = month;
    date_time.day = day;
    return set_local_time(&date_time);
}

bool clock_service_set_time(int hour, int minute)
{
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) return false;
    clock_datetime_t date_time;
    clock_service_get(&date_time);
    date_time.hour = hour;
    date_time.minute = minute;
    date_time.second = 0;
    return set_local_time(&date_time);
}

bool clock_service_sync_from_internet(void)
{
    if (!wifi_service_is_connected()) {
        s_sync_state = CLOCK_SYNC_NO_NETWORK;
        s_revision++;
        return false;
    }

    stop_sntp();
    s_sync_received = false;
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.sync_cb = time_sync_received;
    if (esp_netif_sntp_init(&config) != ESP_OK) {
        s_sync_state = CLOCK_SYNC_FAILED;
        s_revision++;
        return false;
    }
    s_sntp_active = true;
    s_sync_started_us = esp_timer_get_time();
    s_sync_state = CLOCK_SYNC_IN_PROGRESS;
    s_revision++;
    ESP_LOGI(TAG, "Internet time synchronization started");
    return true;
}

void clock_service_poll(void)
{
    if (s_sync_state != CLOCK_SYNC_IN_PROGRESS) return;
    if (s_sync_received) {
        s_sync_received = false;
        stop_sntp();
        s_sync_state = CLOCK_SYNC_COMPLETE;
        s_revision++;
        ESP_LOGI(TAG, "Date and time synchronized");
    } else if (!wifi_service_is_connected() ||
               esp_timer_get_time() - s_sync_started_us >= CLOCK_SYNC_TIMEOUT_US) {
        stop_sntp();
        s_sync_state = wifi_service_is_connected() ?
            CLOCK_SYNC_FAILED : CLOCK_SYNC_NO_NETWORK;
        s_revision++;
    }
}

clock_sync_state_t clock_service_sync_state(void)
{
    return s_sync_state;
}

uint32_t clock_service_revision(void)
{
    return s_revision;
}

