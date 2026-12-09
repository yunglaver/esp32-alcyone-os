#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    uint32_t version;
    int32_t dc_id;
    uint8_t auth_key[256];
    uint8_t auth_key_id[8];
    uint8_t server_salt[8];
    int32_t time_offset;
    uint8_t authorized;
} telegram_session_t;

void telegram_session_reset(telegram_session_t *session);
bool telegram_session_has_key(const telegram_session_t *session);
esp_err_t telegram_session_load(telegram_session_t *session);
esp_err_t telegram_session_save(const telegram_session_t *session);
esp_err_t telegram_session_clear(void);
