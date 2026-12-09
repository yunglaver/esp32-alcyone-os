#pragma once

#include <stdbool.h>
#include "telegram/mtproto_transport.h"

bool mtproto_create_auth_key(mtproto_transport_t *transport, int dc_id,
                             char *error, size_t error_capacity);
bool mtproto_create_auth_key_transient(mtproto_transport_t *transport, int dc_id,
                                       char *error, size_t error_capacity);
