#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "telegram/telegram_rpc.h"

void telegram_media_dc_init(telegram_rpc_client_t *main_client);
esp_err_t telegram_media_dc_open(int dc_id);
esp_err_t telegram_media_dc_rpc(const char *method, const uint8_t *query, size_t query_length,
                                uint8_t *result, size_t result_capacity, size_t *result_length,
                                telegram_rpc_error_t *error);
void telegram_media_dc_close(void);
