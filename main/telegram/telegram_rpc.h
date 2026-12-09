#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "telegram/mtproto_transport.h"
#include "telegram/telegram_session.h"

typedef struct {
    int code;
    char message[64];
} telegram_rpc_error_t;

typedef void (*telegram_rpc_update_callback_t)(const uint8_t *body, size_t length, void *context);

typedef struct {
    mtproto_transport_t transport;
    telegram_session_t *session;
    bool connected;
    bool persist_session;
    telegram_rpc_update_callback_t update_callback;
    void *update_context;
} telegram_rpc_client_t;

void telegram_rpc_client_init(telegram_rpc_client_t *client,
                              telegram_session_t *session);
void telegram_rpc_client_reset(telegram_rpc_client_t *client);
void telegram_rpc_client_disconnect(telegram_rpc_client_t *client);
bool telegram_rpc_call(telegram_rpc_client_t *client, const char *method,
                       const uint8_t *query, size_t query_length,
                       uint8_t *result, size_t result_capacity,
                       size_t *result_length, telegram_rpc_error_t *error);
bool telegram_rpc_listen(telegram_rpc_client_t *client);
