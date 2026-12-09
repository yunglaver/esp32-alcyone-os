#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
} clock_datetime_t;

typedef enum {
    CLOCK_SYNC_IDLE,
    CLOCK_SYNC_IN_PROGRESS,
    CLOCK_SYNC_COMPLETE,
    CLOCK_SYNC_NO_NETWORK,
    CLOCK_SYNC_FAILED,
} clock_sync_state_t;

void clock_service_init(void);
void clock_service_poll(void);
void clock_service_get(clock_datetime_t *date_time);
bool clock_service_set_date(int year, int month, int day);
bool clock_service_set_time(int hour, int minute);
bool clock_service_sync_from_internet(void);
clock_sync_state_t clock_service_sync_state(void);
uint32_t clock_service_revision(void);

