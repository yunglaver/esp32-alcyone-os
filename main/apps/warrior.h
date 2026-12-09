#pragma once

#include <stdbool.h>

typedef struct {
    bool initialized;
    bool running;
    bool exit_pending;
    char active_key;
    bool block_key_delivery;
} warrior_app_t;

void warrior_app_init(warrior_app_t *app);
bool warrior_app_start(warrior_app_t *app);
bool warrior_app_stop(warrior_app_t *app);
void warrior_app_set_key(warrior_app_t *app, char key);
bool warrior_app_take_exit(warrior_app_t *app);

