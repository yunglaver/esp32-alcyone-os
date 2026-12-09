#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "telegram/telegram_session.h"

typedef struct {
    int socket;
    uint64_t session_id;
    uint64_t last_message_id;
    uint32_t sequence;
    telegram_session_t *session;
} mtproto_transport_t;

void mtproto_transport_init(mtproto_transport_t *transport, telegram_session_t *session);
bool mtproto_transport_connect(mtproto_transport_t *transport, int dc_id);
void mtproto_transport_close(mtproto_transport_t *transport);
bool mtproto_send_plain(mtproto_transport_t *transport, const uint8_t *body, size_t length);
bool mtproto_receive_plain(mtproto_transport_t *transport, uint8_t *body, size_t capacity,
                           size_t *length, uint64_t *message_id);
bool mtproto_send_encrypted(mtproto_transport_t *transport, const uint8_t *body,
                            size_t length, bool content, uint64_t *message_id);
bool mtproto_receive_encrypted(mtproto_transport_t *transport, uint8_t *body, size_t capacity,
                               size_t *length, uint64_t *message_id);
