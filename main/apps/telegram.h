#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "system/input.h"
#include "system/multitap.h"
#include "telegram/telegram_key_service.h"
#include "ui/list_view.h"

typedef struct {
    char text[128];
    multitap_t input;
    telegram_state_t shown_state;
    uint32_t shown_revision;
    uint32_t avatar_revision;
    bool back_pressed, back_held, exit_pending;
    int64_t cursor_epoch_us;
    uint8_t cursor_phase;
    list_view_t chats;
    list_source_t chat_source;
    telegram_dialog_list_t dialogs;
    telegram_dialog_t active_dialog;
    telegram_message_list_t messages;
    bool archive_open;
    bool chat_open;
} telegram_app_t;

void telegram_app_init(telegram_app_t *app);
void telegram_app_open(telegram_app_t *app, int64_t now_us);
bool telegram_app_handle_input(telegram_app_t *app, input_event_t event, int64_t now_us);
bool telegram_app_tick(telegram_app_t *app, int64_t now_us);
bool telegram_app_take_exit(telegram_app_t *app);
void telegram_app_draw(telegram_app_t *app, int64_t now_us);
