#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TELEGRAM_STATE_IDLE, TELEGRAM_STATE_WAITING_FOR_WIFI,
    TELEGRAM_STATE_ESTABLISHING_KEY, TELEGRAM_STATE_NEED_PHONE,
    TELEGRAM_STATE_SENDING_CODE, TELEGRAM_STATE_WAITING_FOR_CODE,
    TELEGRAM_STATE_SIGNING_IN, TELEGRAM_STATE_NEED_PASSWORD,
    TELEGRAM_STATE_CHECKING_PASSWORD, TELEGRAM_STATE_AUTHORIZED,
    TELEGRAM_STATE_LOADING_CHATS, TELEGRAM_STATE_CHATS_READY,
    TELEGRAM_STATE_LOADING_HISTORY, TELEGRAM_STATE_CHAT_READY,
    TELEGRAM_STATE_ERROR,
} telegram_state_t;

#define TELEGRAM_DIALOG_LIMIT 20
#define TELEGRAM_DIALOG_TITLE_LENGTH 80
typedef enum { TELEGRAM_PEER_USER, TELEGRAM_PEER_CHAT, TELEGRAM_PEER_CHANNEL } telegram_peer_type_t;
typedef struct {
    int64_t id;
    int64_t access_hash;
    int64_t photo_id;
    int32_t photo_dc_id;
    telegram_peer_type_t type;
    bool has_photo;
    char title[TELEGRAM_DIALOG_TITLE_LENGTH];
} telegram_dialog_t;
typedef struct { uint8_t count; telegram_dialog_t items[TELEGRAM_DIALOG_LIMIT]; } telegram_dialog_list_t;

#define TELEGRAM_MESSAGE_LIMIT 20
#define TELEGRAM_MESSAGE_TEXT_LENGTH 144
typedef struct {
    int32_t id;
    uint32_t date;
    bool outgoing;
    bool supported_text;
    uint8_t delivery; /* 0 incoming, 1 accepted by server, 2 read */
    char text[TELEGRAM_MESSAGE_TEXT_LENGTH];
} telegram_message_t;
typedef struct { uint8_t count; telegram_message_t items[TELEGRAM_MESSAGE_LIMIT]; } telegram_message_list_t;

typedef struct {
    telegram_state_t state;
    bool auth_key_valid;
    bool user_authorized;
    uint32_t revision;
    char detail[72];
} telegram_status_t;

void telegram_key_service_init(void);
void telegram_key_service_poll(void);
void telegram_key_service_open(void);
void telegram_key_service_close(void);
telegram_status_t telegram_key_service_status(void);
bool telegram_key_service_submit_phone(const char *phone);
bool telegram_key_service_submit_code(const char *code);
bool telegram_key_service_submit_password(const char *password);
bool telegram_key_service_dialogs(telegram_dialog_list_t *out);
bool telegram_key_service_load_folder(int folder_id);
bool telegram_key_service_load_history(const telegram_dialog_t *dialog);
bool telegram_key_service_messages(telegram_message_list_t *out);
bool telegram_key_service_send_message(const char *text);
