#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "telegram/telegram_key_service.h"

#define TELEGRAM_AVATAR_SIZE 32

void telegram_avatar_init(void);
void telegram_avatar_request(const telegram_dialog_t *dialog);
const uint16_t *telegram_avatar_get(const telegram_dialog_t *dialog);
bool telegram_avatar_has_pending(void);
void telegram_avatar_process_one(void);
uint32_t telegram_avatar_revision(void);
