#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    STATUS_BATTERY_DISCHARGING,
    STATUS_BATTERY_CHARGING,
} status_battery_mode_t;

void status_bar_set_battery_mode(status_battery_mode_t mode);
void status_bar_set_battery_level(uint8_t level);
void status_bar_set_network_connected(bool connected);
bool status_bar_changed(void);
void status_bar_draw(void);
