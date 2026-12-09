#include "telegram/telegram_key_service.h"
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "miniz.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "system/wifi_service.h"
#include "telegram/mtproto_handshake.h"
#include "telegram/telegram_rpc.h"
#include "telegram/telegram_media_dc.h"
#include "telegram/telegram_avatar.h"
#include "telegram/telegram_session.h"
#include "telegram/telegram_srp.h"
#include "telegram/tl_codec.h"

#define TL_AUTH_SEND_CODE 0xa677244fU
#define TL_CODE_SETTINGS 0xad253d78U
#define TL_AUTH_SENT_CODE 0x5e002502U
#define TL_AUTH_SIGN_IN 0x8d52a951U
#define TL_AUTH_AUTHORIZATION 0x2ea2c0d4U
#define TL_AUTH_SIGNUP_REQUIRED 0x44747e9aU
#define TL_ACCOUNT_GET_PASSWORD 0x548a30f5U
#define TL_ACCOUNT_PASSWORD 0x957b50fbU
#define TL_PASSWORD_KDF 0x3a912d4aU
#define TL_PASSWORD_KDF_UNKNOWN 0xd45ab096U
#define TL_SECURE_KDF_UNKNOWN 0x004a8537U
#define TL_SECURE_KDF_PBKDF2 0xbbf2dda0U
#define TL_SECURE_KDF_SHA512 0x86471d92U
#define TL_GZIP_PACKED 0x3072cfa1U
#define TL_AUTH_CHECK_PASSWORD 0xd18b4d16U
#define TL_INPUT_CHECK_PASSWORD_SRP 0xd27ff082U
#define TL_MESSAGES_GET_DIALOGS 0xa0f4cb4fU
#define TL_MESSAGES_GET_PINNED_DIALOGS 0xd6b94df2U
#define TL_MESSAGES_GET_HISTORY 0x4423e6c5U
#define TL_MESSAGES_SEND_MESSAGE 0x545cd15aU
#define TL_INPUT_PEER_EMPTY 0x7f3b18eaU
#define TL_INPUT_PEER_USER 0xdde8a54cU
#define TL_INPUT_PEER_CHAT 0x35a95cb9U
#define TL_INPUT_PEER_CHANNEL 0x27bcbbfcU
#define TL_VECTOR 0x1cb5c415U
#define TL_MESSAGES_DIALOGS 0x15ba6c40U
#define TL_MESSAGES_DIALOGS_SLICE 0x71e094f3U
#define TL_MESSAGES_DIALOGS_NOT_MODIFIED 0xf0e3e596U
#define TL_MESSAGES_PEER_DIALOGS 0x3371c354U
#define TL_DIALOG 0xfc89f7f3U
#define TL_PEER_USER 0x59511722U
#define TL_PEER_CHAT 0x36c6019aU
#define TL_PEER_CHANNEL 0xa2a5371eU
#define TL_USER 0x31774388U
#define TL_CHAT 0x41cbf256U
#define TL_CHANNEL 0x1c32b11cU
#define TL_CHANNEL_FORBIDDEN 0x17d493d5U
#define TL_USER_PROFILE_PHOTO_EMPTY 0x4f11bae1U
#define TL_USER_PROFILE_PHOTO 0x82d1f706U
#define TL_CHAT_PHOTO_EMPTY 0x37c1011cU
#define TL_CHAT_PHOTO 0x1c6e1c11U
#define TL_MESSAGE_EMPTY 0x90a6ca84U
#define TL_MESSAGE 0x95ef6f2bU
#define TL_MESSAGE_SERVICE 0x7a800e0aU
#define TL_MESSAGES_MESSAGES 0x1d73e7eaU
#define TL_MESSAGES_MESSAGES_SLICE 0x5f206716U
#define TL_MESSAGES_CHANNEL_MESSAGES 0xc776ba4eU

typedef enum { JOB_NONE, JOB_KEY, JOB_PHONE, JOB_CODE, JOB_PASSWORD, JOB_DIALOGS, JOB_HISTORY, JOB_SEND, JOB_AVATAR, JOB_LISTEN } job_t;
static const char *TAG = "TELEGRAM";
static telegram_session_t s_session;
static telegram_rpc_client_t s_rpc_client;
static telegram_status_t s_status;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_open, s_busy;
static job_t s_pending;
static job_t s_deferred;
static char s_phone[32], s_phone_hash[96], s_value[128];
static char s_outgoing[TELEGRAM_MESSAGE_TEXT_LENGTH];
static telegram_dialog_list_t s_dialogs;
static bool s_dialogs_ready;
static int s_dialog_folder;
static telegram_dialog_t s_history_dialog;
static telegram_message_list_t s_messages;
static bool s_messages_ready;
static bool s_updates_pending;
static int64_t s_last_listen_us;
static bool queue(job_t job);
static bool unpack_gzip_reply(const uint8_t *data, size_t length, uint8_t *out,
                              size_t capacity, const uint8_t **decoded, size_t *decoded_length);

static void on_telegram_update(const uint8_t *body, size_t length, void *context)
{
    (void)context;
    /* Updates commonly arrive inside updates/updatesCombined. Retain no TL object:
       detect the two message constructors and refresh the bounded current window. */
    for (size_t offset = 0; offset + 4 <= length; offset += 4) {
        uint32_t constructor; memcpy(&constructor, body + offset, sizeof(constructor));
        if (constructor == 0x1f2b0afdU || constructor == 0x62ba04d9U ||
            constructor == 0x313bc7f8U || constructor == 0x4d6deea5U) {
            ESP_LOGI(TAG, "Telegram realtime message update received");
            s_updates_pending = true;
            return;
        }
    }
    /* Telegram can wrap new data in several short/combined update constructors.
       Refreshing the bounded visible page is cheaper and avoids losing the first
       message of an unfamiliar wrapper. */
    s_updates_pending = true;
}

static const char *state_name(telegram_state_t state)
{
    switch (state) {
        case TELEGRAM_STATE_IDLE: return "IDLE";
        case TELEGRAM_STATE_WAITING_FOR_WIFI: return "WAITING_FOR_WIFI";
        case TELEGRAM_STATE_ESTABLISHING_KEY: return "ESTABLISHING_KEY";
        case TELEGRAM_STATE_NEED_PHONE: return "NEED_PHONE";
        case TELEGRAM_STATE_SENDING_CODE: return "SENDING_CODE";
        case TELEGRAM_STATE_WAITING_FOR_CODE: return "WAITING_FOR_CODE";
        case TELEGRAM_STATE_SIGNING_IN: return "SIGNING_IN";
        case TELEGRAM_STATE_NEED_PASSWORD: return "NEED_2FA";
        case TELEGRAM_STATE_CHECKING_PASSWORD: return "CHECKING_2FA";
        case TELEGRAM_STATE_AUTHORIZED: return "AUTHORIZED";
        case TELEGRAM_STATE_LOADING_CHATS: return "LOADING_CHATS";
        case TELEGRAM_STATE_CHATS_READY: return "CHATS_READY";
        case TELEGRAM_STATE_LOADING_HISTORY: return "LOADING_HISTORY";
        case TELEGRAM_STATE_CHAT_READY: return "CHAT_READY";
        case TELEGRAM_STATE_ERROR: return "ERROR";
        default: return "UNKNOWN";
    }
}

static void update_status(telegram_state_t state, const char *detail)
{
    telegram_state_t previous;
    portENTER_CRITICAL(&s_lock);
    previous = s_status.state;
    s_status.state = state;
    s_status.auth_key_valid = telegram_session_has_key(&s_session);
    s_status.user_authorized = s_status.auth_key_valid && s_session.authorized != 0;
    snprintf(s_status.detail, sizeof(s_status.detail), "%s", detail ? detail : "");
    s_status.revision++;
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "login FSM %s -> %s reason=%s", state_name(previous),
             state_name(state), detail && detail[0] ? detail : "state refresh");
}

static bool authorization_reply(const uint8_t *data, size_t length)
{ uint32_t c = 0; if (length >= 4) memcpy(&c, data, 4); return c == TL_AUTH_AUTHORIZATION; }

static bool session_invalid(const telegram_rpc_error_t *error)
{
    return strstr(error->message, "AUTH_KEY_UNREGISTERED") ||
           strstr(error->message, "SESSION_REVOKED") ||
           strstr(error->message, "SESSION_EXPIRED");
}

static int migration_dc(const char *message)
{
    if (!strstr(message, "PHONE_MIGRATE_") && !strstr(message, "NETWORK_MIGRATE_") &&
        !strstr(message, "USER_MIGRATE_")) return 0;
    const char *separator = strrchr(message, '_');
    int dc = separator ? atoi(separator + 1) : 0;
    return dc >= 1 && dc <= 5 ? dc : 0;
}

static void rpc_failed(const telegram_rpc_error_t *error)
{
    if (strstr(error->message, "AUTH_KEY_UNREGISTERED")) {
        telegram_session_reset(&s_session);
        telegram_session_save(&s_session);
        telegram_rpc_client_reset(&s_rpc_client);
    } else if (session_invalid(error)) {
        s_session.authorized = 0;
        telegram_session_save(&s_session);
    }
    update_status(TELEGRAM_STATE_ERROR, error->message[0] ? error->message : "Telegram request failed");
}

static bool establish_key(void)
{
    if (telegram_session_has_key(&s_session)) return true;
    update_status(TELEGRAM_STATE_ESTABLISHING_KEY, "Connecting to Telegram");
    mtproto_transport_t transport; mtproto_transport_init(&transport, &s_session);
    char error[96] = {0};
    bool ok = mtproto_transport_connect(&transport, s_session.dc_id) &&
              mtproto_create_auth_key(&transport, s_session.dc_id, error, sizeof(error));
    mtproto_transport_close(&transport);
    if (!ok) {
        ESP_LOGE(TAG, "MTProto auth key error: %s", error[0] ? error : "TCP connection failed");
        update_status(TELEGRAM_STATE_ERROR, error[0] ? error : "Telegram connection failed");
        return false;
    }
    ESP_LOGI(TAG, "MTProto auth key established");
    return true;
}

static bool skip_code_type(tl_reader_t *r)
{
    uint32_t type = tl_get_u32(r); const uint8_t *p; size_t n;
    switch (type) {
        case 0x3dbb5986U: case 0xc000bba2U: case 0x5353e5a7U:
            (void)tl_get_u32(r); return !r->failed;
        case 0xab03c6d9U: return tl_get_bytes(r, &p, &n);
        case 0x82006484U: case 0xd9565c39U:
            if (!tl_get_bytes(r, &p, &n)) return false;
            (void)tl_get_u32(r);
            return !r->failed;
        case 0xa416ac81U: case 0xb37794afU:
            { uint32_t flags = tl_get_u32(r); return !(flags & 1U) || tl_get_bytes(r, &p, &n); }
        default: return false;
    }
}

static void send_phone(void)
{
    if (!wifi_service_is_connected()) {
        update_status(TELEGRAM_STATE_WAITING_FOR_WIFI, "Waiting for WiFi");
        return;
    }
    if (CONFIG_TELEGRAM_API_ID == 0 || CONFIG_TELEGRAM_API_HASH[0] == '\0') {
        update_status(TELEGRAM_STATE_ERROR, "Set Telegram API ID/hash"); return;
    }
    update_status(TELEGRAM_STATE_SENDING_CODE, "Requesting login code");
    uint8_t request[256], response[1024]; size_t response_length = 0;
    tl_writer_t w; tl_writer_init(&w, request, sizeof(request));
    tl_put_u32(&w, TL_AUTH_SEND_CODE); tl_put_string(&w, s_phone);
    tl_put_u32(&w, CONFIG_TELEGRAM_API_ID); tl_put_string(&w, CONFIG_TELEGRAM_API_HASH);
    tl_put_u32(&w, TL_CODE_SETTINGS); tl_put_u32(&w, 0);
    telegram_rpc_error_t error = {0};
    if (w.failed || !telegram_rpc_call(&s_rpc_client, "auth.sendCode",
            request, w.length, response,
            sizeof(response), &response_length, &error)) {
        int target_dc = migration_dc(error.message);
        if (target_dc && target_dc != s_session.dc_id) {
            ESP_LOGI(TAG, "Migrating authorization to DC%d", target_dc);
            telegram_session_reset(&s_session);
            s_session.dc_id = target_dc;
            telegram_session_save(&s_session);
            telegram_rpc_client_reset(&s_rpc_client);
            if (establish_key()) send_phone();
            return;
        }
        rpc_failed(&error);
        return;
    }
    tl_reader_t r; tl_reader_init(&r, response, response_length);
    if (tl_get_u32(&r) != TL_AUTH_SENT_CODE) { update_status(TELEGRAM_STATE_ERROR, "Unexpected sendCode reply"); return; }
    (void)tl_get_u32(&r); /* flags */
    if (!skip_code_type(&r) || !tl_get_string(&r, s_phone_hash, sizeof(s_phone_hash))) {
        update_status(TELEGRAM_STATE_ERROR, "Invalid sendCode reply"); return;
    }
    ESP_LOGI(TAG, "Login code requested");
    update_status(TELEGRAM_STATE_WAITING_FOR_CODE, "Login code requested");
}

static bool read_dialog_peer(tl_reader_t *r, telegram_dialog_t *dialog)
{
    uint32_t peer = tl_get_u32(r);
    dialog->id = (int64_t)tl_get_u64(r);
    if (peer == TL_PEER_USER) dialog->type = TELEGRAM_PEER_USER;
    else if (peer == TL_PEER_CHAT) dialog->type = TELEGRAM_PEER_CHAT;
    else if (peer == TL_PEER_CHANNEL) dialog->type = TELEGRAM_PEER_CHANNEL;
    else return false;
    snprintf(dialog->title, sizeof(dialog->title), "Unknown chat");
    return !r->failed;
}

static void apply_title(telegram_dialog_list_t *list, telegram_peer_type_t type,
                        int64_t id, const char *title)
{
    if (!title || !title[0]) return;
    for (int i = 0; i < list->count; ++i)
        if (list->items[i].type == type && list->items[i].id == id)
            snprintf(list->items[i].title, sizeof(list->items[i].title), "%s", title);
}

static void apply_access_hash(telegram_dialog_list_t *list, telegram_peer_type_t type,
                              int64_t id, int64_t access_hash)
{
    for (int i = 0; i < list->count; ++i)
        if (list->items[i].type == type && list->items[i].id == id)
            list->items[i].access_hash = access_hash;
}

static void apply_photo(telegram_dialog_list_t *list, telegram_peer_type_t type,
                        int64_t id, int64_t photo_id, int32_t dc_id)
{
    if (!photo_id || dc_id <= 0) return;
    for (int i = 0; i < list->count; ++i) {
        if (list->items[i].type == type && list->items[i].id == id) {
            list->items[i].photo_id = photo_id;
            list->items[i].photo_dc_id = dc_id;
            list->items[i].has_photo = true;
        }
    }
}

static bool read_profile_photo(tl_reader_t *reader, bool user_photo,
                               int64_t *photo_id, int32_t *dc_id)
{
    uint32_t constructor = tl_get_u32(reader);
    if (constructor == (user_photo ? TL_USER_PROFILE_PHOTO_EMPTY : TL_CHAT_PHOTO_EMPTY)) return true;
    if (constructor != (user_photo ? TL_USER_PROFILE_PHOTO : TL_CHAT_PHOTO)) return false;
    uint32_t flags = tl_get_u32(reader);
    *photo_id = (int64_t)tl_get_u64(reader);
    if (flags & 2U) {
        const uint8_t *thumbnail = NULL;
        size_t thumbnail_length = 0;
        if (!tl_get_bytes(reader, &thumbnail, &thumbnail_length)) return false;
    }
    *dc_id = (int32_t)tl_get_u32(reader);
    return !reader->failed;
}

/* Objects are scanned independently: only the early, stable id/title fields are retained. */
static void scan_peer_titles(const uint8_t *data, size_t length, telegram_dialog_list_t *list,
                             unsigned *users, unsigned *chats, unsigned *messages)
{
    for (size_t offset = 0; offset + 16 <= length; offset += 4) {
        uint32_t constructor; memcpy(&constructor, data + offset, sizeof(constructor));
        tl_reader_t r; tl_reader_init(&r, data + offset + 4, length - offset - 4);
        char first[40] = {0}, last[40] = {0}, title[TELEGRAM_DIALOG_TITLE_LENGTH] = {0};
        int64_t id = 0;
        if (constructor == TL_USER) {
            ++*users;
            uint32_t flags = tl_get_u32(&r); (void)tl_get_u32(&r); id = (int64_t)tl_get_u64(&r);
            int64_t access_hash = (flags & 1U) ? (int64_t)tl_get_u64(&r) : 0;
            if ((flags & 2U) && !tl_get_string(&r, first, sizeof(first))) continue;
            if ((flags & 4U) && !tl_get_string(&r, last, sizeof(last))) continue;
            char ignored[1];
            if ((flags & 8U) && !tl_get_string(&r, ignored, sizeof(ignored))) continue;
            if ((flags & 16U) && !tl_get_string(&r, ignored, sizeof(ignored))) continue;
            snprintf(title, sizeof(title), "%s%s%s", first, first[0] && last[0] ? " " : "", last);
            apply_title(list, TELEGRAM_PEER_USER, id, title);
            apply_access_hash(list, TELEGRAM_PEER_USER, id, access_hash);
            if (flags & 32U) {
                int64_t photo_id = 0; int32_t dc_id = 0;
                if (read_profile_photo(&r, true, &photo_id, &dc_id))
                    apply_photo(list, TELEGRAM_PEER_USER, id, photo_id, dc_id);
            }
        } else if (constructor == TL_CHAT) {
            ++*chats;
            (void)tl_get_u32(&r); id = (int64_t)tl_get_u64(&r);
            if (tl_get_string(&r, title, sizeof(title))) {
                apply_title(list, TELEGRAM_PEER_CHAT, id, title);
                int64_t photo_id = 0; int32_t dc_id = 0;
                if (read_profile_photo(&r, false, &photo_id, &dc_id))
                    apply_photo(list, TELEGRAM_PEER_CHAT, id, photo_id, dc_id);
            }
        } else if (constructor == TL_CHANNEL) {
            ++*chats;
            uint32_t flags = tl_get_u32(&r); (void)tl_get_u32(&r); id = (int64_t)tl_get_u64(&r);
            int64_t access_hash = (flags & (1U << 13)) ? (int64_t)tl_get_u64(&r) : 0;
            if (tl_get_string(&r, title, sizeof(title))) {
                apply_title(list, TELEGRAM_PEER_CHANNEL, id, title);
                char ignored[1];
                if (!(flags & (1U << 6)) || tl_get_string(&r, ignored, sizeof(ignored))) {
                    int64_t photo_id = 0; int32_t dc_id = 0;
                    if (read_profile_photo(&r, false, &photo_id, &dc_id))
                        apply_photo(list, TELEGRAM_PEER_CHANNEL, id, photo_id, dc_id);
                }
            }
            apply_access_hash(list, TELEGRAM_PEER_CHANNEL, id, access_hash);
        } else if (constructor == TL_CHANNEL_FORBIDDEN) {
            ++*chats;
            (void)tl_get_u32(&r); id = (int64_t)tl_get_u64(&r); (void)tl_get_u64(&r);
            if (tl_get_string(&r, title, sizeof(title))) apply_title(list, TELEGRAM_PEER_CHANNEL, id, title);
        } else if (constructor == TL_MESSAGE || constructor == TL_MESSAGE_EMPTY || constructor == TL_MESSAGE_SERVICE) ++*messages;
    }
}

static bool parse_dialogs(const uint8_t *data, size_t length, telegram_dialog_list_t *list)
{
    tl_reader_t r; tl_reader_init(&r, data, length);
    uint32_t result = tl_get_u32(&r);
    if (result == TL_MESSAGES_DIALOGS_SLICE) {
        ESP_LOGI(TAG, "messages.Dialogs variant=dialogsSlice"); (void)tl_get_u32(&r);
    } else if (result == TL_MESSAGES_DIALOGS) ESP_LOGI(TAG, "messages.Dialogs variant=dialogs");
    else if (result == TL_MESSAGES_PEER_DIALOGS) {
        /* messages.getPinnedDialogs: the same four vectors, followed by updates.State. */
        ESP_LOGI(TAG, "messages.Dialogs variant=peerDialogs");
    }
    else if (result == TL_MESSAGES_DIALOGS_NOT_MODIFIED) {
        ESP_LOGI(TAG, "messages.Dialogs variant=dialogsNotModified"); *list = (telegram_dialog_list_t){0}; return true;
    } else return false;
    if (tl_get_u32(&r) != TL_VECTOR) return false;
    uint32_t count = tl_get_u32(&r);
    *list = (telegram_dialog_list_t){0};
    /* The rest of Dialog contains evolving notify/draft objects. Their constructor is
       unique, so extract the stable peer prefix without retaining those objects. */
    for (size_t offset = r.offset; offset + 20 <= length && list->count < count &&
         list->count < TELEGRAM_DIALOG_LIMIT; offset += 4) {
        uint32_t constructor; memcpy(&constructor, data + offset, sizeof(constructor));
        if (constructor != TL_DIALOG) continue;
        tl_reader_t dialog_reader;
        tl_reader_init(&dialog_reader, data + offset + 4, length - offset - 4);
        (void)tl_get_u32(&dialog_reader); /* flags */
        telegram_dialog_t dialog;
        if (!read_dialog_peer(&dialog_reader, &dialog)) continue;
        list->items[list->count++] = dialog;
    }
    if (list->count == 0 && count != 0) { ESP_LOGW(TAG, "dialogs peer prefix not found"); return false; }
    unsigned users = 0, chats = 0, messages = 0;
    scan_peer_titles(data, length, list, &users, &chats, &messages);
    ESP_LOGI(TAG, "dialogs count=%u users=%u chats=%u messages=%u", (unsigned)count,
             users, chats, messages);
    return true;
}

static bool rpc_dialogs(const char *method, const uint8_t *request, size_t request_length,
                        telegram_dialog_list_t *parsed, telegram_rpc_error_t *error)
{
    uint8_t *response = heap_caps_malloc(65536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *unpacked = heap_caps_malloc(65536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t response_length = 0;
    bool ok = response && unpacked && telegram_rpc_call(&s_rpc_client, method, request,
                                                        request_length, response, 65536,
                                                        &response_length, error);
    if (!ok) {
        free(unpacked); free(response);
        return false;
    }
    const uint8_t *reply = response;
    size_t reply_length = response_length;
    ok = unpack_gzip_reply(response, response_length, unpacked, 65536, &reply, &reply_length) &&
         parse_dialogs(reply, reply_length, parsed);
    if (!ok && !error->message[0]) snprintf(error->message, sizeof(error->message), "Invalid dialogs reply");
    free(unpacked); free(response);
    return ok;
}

static void append_dialogs(telegram_dialog_list_t *destination, const telegram_dialog_list_t *source)
{
    for (uint8_t index = 0; index < source->count && destination->count < TELEGRAM_DIALOG_LIMIT; ++index)
        destination->items[destination->count++] = source->items[index];
}

static void load_dialogs(void)
{
    const int folder_id = s_dialog_folder;
    uint8_t request[40];
    telegram_rpc_error_t error = {0};
    telegram_dialog_list_t pinned = {0};
    telegram_dialog_list_t normal = {0};
    telegram_dialog_list_t parsed = {0};
    tl_writer_t w; tl_writer_init(&w, request, sizeof(request));
    /* Archive has its own pinned list. Fetch it separately; otherwise Telegram may
       prepend pinned dialogs from the main folder to the archive response. */
    if (folder_id) {
        tl_put_u32(&w, TL_MESSAGES_GET_PINNED_DIALOGS);
        tl_put_u32(&w, (uint32_t)folder_id);
        ESP_LOGI(TAG, "messages.getPinnedDialogs folder_id=%d", folder_id);
        if (w.failed || !rpc_dialogs("messages.getPinnedDialogs", request, w.length, &pinned, &error)) {
            rpc_failed(&error);
            return;
        }
    }
    tl_writer_init(&w, request, sizeof(request));
    tl_put_u32(&w, TL_MESSAGES_GET_DIALOGS);
    /* An omitted folder_id means Telegram's aggregate/default list. Send 0 explicitly
       for the main view, otherwise archived dialogs leak back into it. */
    tl_put_u32(&w, folder_id ? 3 : 2);
    tl_put_u32(&w, (uint32_t)folder_id);
    tl_put_u32(&w, 0);
    tl_put_u32(&w, 0); tl_put_u32(&w, TL_INPUT_PEER_EMPTY); tl_put_u32(&w, 20); tl_put_u64(&w, 0);
    update_status(TELEGRAM_STATE_LOADING_CHATS, "Loading chats");
    portENTER_CRITICAL(&s_lock); s_dialogs = (telegram_dialog_list_t){0}; s_dialogs_ready = false; portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "messages.getDialogs folder_id=%d", folder_id);
    if (w.failed || !rpc_dialogs("messages.getDialogs", request, w.length, &normal, &error)) {
        rpc_failed(&error);
        return;
    }
    append_dialogs(&parsed, &pinned);
    append_dialogs(&parsed, &normal);
    portENTER_CRITICAL(&s_lock); s_dialogs = parsed; s_dialogs_ready = true; portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "Telegram chats loaded: %u folder=%d pinned=%u", parsed.count, folder_id,
             pinned.count);
    update_status(TELEGRAM_STATE_CHATS_READY, folder_id ? "Archive" : "Chats");
}

static void sign_in(void)
{
    if (!wifi_service_is_connected()) {
        update_status(TELEGRAM_STATE_WAITING_FOR_WIFI, "Waiting for WiFi");
        return;
    }
    update_status(TELEGRAM_STATE_SIGNING_IN, "Checking login code");
    uint8_t request[256], response[2048]; size_t response_length = 0;
    tl_writer_t w; tl_writer_init(&w, request, sizeof(request));
    tl_put_u32(&w, TL_AUTH_SIGN_IN); tl_put_u32(&w, 1);
    tl_put_string(&w, s_phone); tl_put_string(&w, s_phone_hash); tl_put_string(&w, s_value);
    telegram_rpc_error_t error = {0}; mbedtls_platform_zeroize(s_value, sizeof(s_value));
    if (w.failed || !telegram_rpc_call(&s_rpc_client, "auth.signIn",
            request, w.length, response,
            sizeof(response), &response_length, &error)) {
        if (strstr(error.message, "SESSION_PASSWORD_NEEDED")) {
            ESP_LOGI(TAG, "SESSION_PASSWORD_NEEDED");
            update_status(TELEGRAM_STATE_NEED_PASSWORD, "Enter 2FA password"); return;
        }
        rpc_failed(&error); return;
    }
    if (!authorization_reply(response, response_length)) {
        uint32_t c = 0; if (response_length >= 4) memcpy(&c, response, 4);
        update_status(TELEGRAM_STATE_ERROR, c == TL_AUTH_SIGNUP_REQUIRED ?
                      "Account sign-up is not supported" : "Unexpected signIn reply"); return;
    }
    s_session.authorized = 1; telegram_session_save(&s_session);
    ESP_LOGI(TAG, "Telegram user authorized");
    update_status(TELEGRAM_STATE_AUTHORIZED, "Telegram authorized");
    load_dialogs();
}

static bool skip_password_kdf(tl_reader_t *r, const char *field)
{
    uint32_t constructor = tl_get_u32(r); const uint8_t *bytes; size_t length;
    if (constructor == TL_PASSWORD_KDF_UNKNOWN) return !r->failed;
    if (constructor != TL_PASSWORD_KDF) {
        ESP_LOGW(TAG, "%s unknown constructor=0x%08lx", field, (unsigned long)constructor);
        return false;
    }
    return tl_get_bytes(r, &bytes, &length) && tl_get_bytes(r, &bytes, &length) &&
           !r->failed && ((void)tl_get_u32(r), true) && tl_get_bytes(r, &bytes, &length);
}

static bool skip_secure_password_kdf(tl_reader_t *r)
{
    uint32_t constructor = tl_get_u32(r); const uint8_t *bytes; size_t length;
    if (constructor == TL_SECURE_KDF_UNKNOWN) return !r->failed;
    if (constructor == TL_SECURE_KDF_PBKDF2 || constructor == TL_SECURE_KDF_SHA512)
        return tl_get_bytes(r, &bytes, &length);
    ESP_LOGW(TAG, "new_secure_algo unknown constructor=0x%08lx", (unsigned long)constructor);
    return false;
}

static bool parse_current_password_kdf(tl_reader_t *r, telegram_srp_params_t *p)
{
    uint32_t constructor = tl_get_u32(r); const uint8_t *bytes; size_t length;
    ESP_LOGI(TAG, "current_algo constructor=0x%08lx", (unsigned long)constructor);
    if (constructor != TL_PASSWORD_KDF) return false;
    if (!tl_get_bytes(r, &bytes, &length) || length == 0 || length > sizeof(p->salt1)) return false;
    memcpy(p->salt1, bytes, length); p->salt1_length = length;
    ESP_LOGI(TAG, "salt1_len=%u", (unsigned)length);
    if (!tl_get_bytes(r, &bytes, &length) || length == 0 || length > sizeof(p->salt2)) return false;
    memcpy(p->salt2, bytes, length); p->salt2_length = length;
    ESP_LOGI(TAG, "salt2_len=%u", (unsigned)length);
    p->generator = tl_get_u32(r);
    if (!tl_get_bytes(r, &bytes, &length) || length != sizeof(p->prime)) return false;
    memcpy(p->prime, bytes, sizeof(p->prime));
    ESP_LOGI(TAG, "p_len=%u", (unsigned)length);
    return !r->failed;
}

static bool parse_password(const uint8_t *data, size_t length, telegram_srp_params_t *p)
{
    tl_reader_t r; tl_reader_init(&r, data, length);
    uint32_t constructor = tl_get_u32(&r);
    if (constructor != TL_ACCOUNT_PASSWORD) {
        ESP_LOGW(TAG, "account.password unknown constructor=0x%08lx", (unsigned long)constructor);
        return false;
    }
    uint32_t flags = tl_get_u32(&r); const uint8_t *bytes; size_t value_length; char ignored[2];
    ESP_LOGI(TAG, "account.getPassword flags=0x%08lx", (unsigned long)flags);
    ESP_LOGI(TAG, "has_password=%s", (flags & (1U << 2)) ? "yes" : "no");
    if (!(flags & (1U << 2)) || !parse_current_password_kdf(&r, p)) return false;
    if (!tl_get_bytes(&r, &bytes, &value_length) || value_length == 0 || value_length > sizeof(p->server_b)) return false;
    memset(p->server_b, 0, sizeof(p->server_b));
    memcpy(p->server_b + sizeof(p->server_b) - value_length, bytes, value_length);
    ESP_LOGI(TAG, "srp_B_len=%u", (unsigned)value_length);
    p->srp_id = tl_get_u64(&r); if (r.failed) return false;
    ESP_LOGI(TAG, "srp_id present=yes");
    if ((flags & (1U << 3)) && !tl_get_string(&r, ignored, sizeof(ignored))) return false;
    if ((flags & (1U << 4)) && !tl_get_string(&r, ignored, sizeof(ignored))) return false;
    if (!skip_password_kdf(&r, "new_algo") || !skip_secure_password_kdf(&r) ||
        !tl_get_bytes(&r, &bytes, &value_length)) return false;
    if ((flags & (1U << 5)) != 0) (void)tl_get_u32(&r);
    if ((flags & (1U << 6)) && !tl_get_string(&r, ignored, sizeof(ignored))) return false;
    if (!r.failed) ESP_LOGI(TAG, "2FA parameters accepted");
    return !r.failed;
}

/* Telegram may return account.password inside MTProto gzip_packed. */
static bool unpack_gzip_reply(const uint8_t *data, size_t length, uint8_t *out,
                              size_t capacity, const uint8_t **decoded, size_t *decoded_length)
{
    tl_reader_t r; tl_reader_init(&r, data, length);
    if (tl_get_u32(&r) != TL_GZIP_PACKED) { *decoded = data; *decoded_length = length; return true; }
    const uint8_t *packed; size_t packed_length;
    if (!tl_get_bytes(&r, &packed, &packed_length) || packed_length < 18 ||
        packed[0] != 0x1f || packed[1] != 0x8b || packed[2] != 8) return false;
    size_t offset = 10; uint8_t flags = packed[3];
    if (flags & 4U) {
        if (offset + 2 > packed_length) return false;
        size_t extra = packed[offset] | ((size_t)packed[offset + 1] << 8); offset += 2 + extra;
    }
    for (int bit = 3; bit <= 4; ++bit) if (flags & (1U << bit)) {
        while (offset < packed_length && packed[offset++]) {}
    }
    if (flags & 2U) offset += 2;
    if (offset + 8 > packed_length) return false;
    size_t written = tinfl_decompress_mem_to_mem(out, capacity, packed + offset,
        packed_length - offset - 8, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (written == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) return false;
    *decoded = out; *decoded_length = written; return true;
}

static void check_password(void)
{
    if (!wifi_service_is_connected()) {
        update_status(TELEGRAM_STATE_WAITING_FOR_WIFI, "Waiting for WiFi");
        return;
    }
    update_status(TELEGRAM_STATE_CHECKING_PASSWORD, "Checking 2FA password");
    uint8_t request[600], response[2048]; size_t response_length = 0;
    telegram_rpc_error_t error = {0}; uint32_t get_password = TL_ACCOUNT_GET_PASSWORD;
    if (!telegram_rpc_call(&s_rpc_client, "account.getPassword",
                           (uint8_t *)&get_password, 4, response, sizeof(response),
                           &response_length, &error)) {
        ESP_LOGW(TAG, "account.getPassword RPC error: %s", error.message[0] ? error.message : "unknown");
        mbedtls_platform_zeroize(s_value, sizeof(s_value)); rpc_failed(&error); return;
    }
    ESP_LOGI(TAG, "account.getPassword OK");
    uint8_t *unpacked = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const uint8_t *password_reply = response; size_t password_reply_length = response_length;
    if (!unpacked || !unpack_gzip_reply(response, response_length, unpacked, 8192,
                                             &password_reply, &password_reply_length)) {
        free(unpacked); mbedtls_platform_zeroize(s_value, sizeof(s_value));
        update_status(TELEGRAM_STATE_ERROR, "Cannot unpack 2FA parameters"); return;
    }
    telegram_srp_params_t params = {0}; uint8_t A[256], M1[32];
    if (!parse_password(password_reply, password_reply_length, &params) ||
        !telegram_srp_proof(&params, s_value, A, M1)) {
        free(unpacked);
        mbedtls_platform_zeroize(s_value, sizeof(s_value));
        update_status(TELEGRAM_STATE_ERROR, "2FA parameters rejected"); return;
    }
    free(unpacked);
    mbedtls_platform_zeroize(s_value, sizeof(s_value));
    tl_writer_t w; tl_writer_init(&w, request, sizeof(request));
    tl_put_u32(&w, TL_AUTH_CHECK_PASSWORD); tl_put_u32(&w, TL_INPUT_CHECK_PASSWORD_SRP);
    tl_put_u64(&w, params.srp_id); tl_put_bytes(&w, A, sizeof(A)); tl_put_bytes(&w, M1, sizeof(M1));
    mbedtls_platform_zeroize(&params, sizeof(params)); mbedtls_platform_zeroize(A, sizeof(A));
    mbedtls_platform_zeroize(M1, sizeof(M1));
    if (w.failed) { update_status(TELEGRAM_STATE_ERROR, "2FA request serialization failed"); return; }
    ESP_LOGI(TAG, "auth.checkPassword sent");
    if (!telegram_rpc_call(&s_rpc_client, "auth.checkPassword",
            request, w.length, response, sizeof(response), &response_length, &error)) {
        ESP_LOGW(TAG, "auth.checkPassword RPC error: %s", error.message[0] ? error.message : "unknown");
        if (strstr(error.message, "PASSWORD_HASH_INVALID") ||
            strstr(error.message, "SRP_ID_INVALID") || strstr(error.message, "SRP_PASSWORD_CHANGED")) {
            update_status(TELEGRAM_STATE_NEED_PASSWORD, "2FA password was not accepted");
        } else rpc_failed(&error);
        return;
    }
    if (!authorization_reply(response, response_length)) {
        update_status(TELEGRAM_STATE_ERROR, "Unexpected 2FA reply"); return;
    }
    s_session.authorized = 1; telegram_session_save(&s_session);
    ESP_LOGI(TAG, "Telegram user authorized");
    update_status(TELEGRAM_STATE_AUTHORIZED, "Telegram authorized");
    load_dialogs();
}

static bool skip_peer(tl_reader_t *r)
{
    uint32_t constructor = tl_get_u32(r);
    if (constructor != TL_PEER_USER && constructor != TL_PEER_CHAT && constructor != TL_PEER_CHANNEL) return false;
    (void)tl_get_u64(r);
    return !r->failed;
}

/* Keep only the common text-message prefix. Messages with a complex optional header
   stay visible as a compact placeholder instead of retaining their full TL object. */
static bool read_compact_message(const uint8_t *data, size_t length, telegram_message_t *message)
{
    tl_reader_t r; tl_reader_init(&r, data, length);
    uint32_t flags = tl_get_u32(&r);
    uint32_t flags2 = tl_get_u32(&r);
    message->id = (int32_t)tl_get_u32(&r);
    message->outgoing = (flags & (1U << 1)) != 0;
    message->supported_text = false;
    snprintf(message->text, sizeof(message->text), "[Unsupported message]");
    /* Forward/reply/business headers precede date and need their own constructors. */
    if (flags & ((1U << 2) | (1U << 3) | (1U << 28) | (1U << 29)) ||
        flags2 & ((1U << 0) | (1U << 12) | (1U << 19))) return !r.failed;
    if ((flags & (1U << 8)) && !skip_peer(&r)) return false;
    if (!skip_peer(&r)) return false;
    message->date = tl_get_u32(&r);
    if (!tl_get_string(&r, message->text, sizeof(message->text))) return false;
    message->supported_text = (flags & (1U << 9)) == 0;
    if (!message->supported_text) snprintf(message->text, sizeof(message->text), "[Media message]");
    return !r.failed;
}

static bool parse_history(const uint8_t *data, size_t length, telegram_message_list_t *list)
{
    tl_reader_t r; tl_reader_init(&r, data, length);
    uint32_t constructor = tl_get_u32(&r);
    if (constructor == TL_MESSAGES_MESSAGES_SLICE) {
        uint32_t flags = tl_get_u32(&r); (void)tl_get_u32(&r);
        if (flags & 1U) (void)tl_get_u32(&r);
        if (flags & 4U) (void)tl_get_u32(&r);
        if (flags & 8U) return false; /* uncommon complex search_flood object */
    } else if (constructor == TL_MESSAGES_CHANNEL_MESSAGES) {
        uint32_t flags = tl_get_u32(&r); (void)tl_get_u32(&r); (void)tl_get_u32(&r);
        if (flags & 4U) (void)tl_get_u32(&r);
    } else if (constructor != TL_MESSAGES_MESSAGES) return false;
    if (tl_get_u32(&r) != TL_VECTOR) return false;
    uint32_t count = tl_get_u32(&r);
    *list = (telegram_message_list_t){0};
    for (size_t offset = r.offset; offset + 16 <= length && list->count < TELEGRAM_MESSAGE_LIMIT; offset += 4) {
        uint32_t item; memcpy(&item, data + offset, sizeof(item));
        telegram_message_t message = {0};
        if (item == TL_MESSAGE && read_compact_message(data + offset + 4, length - offset - 4, &message))
            list->items[list->count++] = message;
        else if (item == TL_MESSAGE_SERVICE || item == TL_MESSAGE_EMPTY) {
            message.supported_text = false;
            snprintf(message.text, sizeof(message.text), "[Service message]");
            list->items[list->count++] = message;
        }
    }
    ESP_LOGI(TAG, "Telegram history parsed: %u/%u", list->count, (unsigned)count);
    return count == 0 || list->count != 0;
}

static bool write_input_peer(tl_writer_t *w, const telegram_dialog_t *dialog)
{
    if (dialog->type == TELEGRAM_PEER_CHAT) {
        tl_put_u32(w, TL_INPUT_PEER_CHAT); tl_put_u64(w, (uint64_t)dialog->id);
    } else if (dialog->type == TELEGRAM_PEER_USER && dialog->access_hash) {
        tl_put_u32(w, TL_INPUT_PEER_USER); tl_put_u64(w, (uint64_t)dialog->id); tl_put_u64(w, (uint64_t)dialog->access_hash);
    } else if (dialog->type == TELEGRAM_PEER_CHANNEL && dialog->access_hash) {
        tl_put_u32(w, TL_INPUT_PEER_CHANNEL); tl_put_u64(w, (uint64_t)dialog->id); tl_put_u64(w, (uint64_t)dialog->access_hash);
    } else return false;
    return !w->failed;
}

static void load_history(bool show_loading)
{
    uint8_t request[64];
    tl_writer_t w; tl_writer_init(&w, request, sizeof(request));
    tl_put_u32(&w, TL_MESSAGES_GET_HISTORY);
    if (!write_input_peer(&w, &s_history_dialog)) {
        update_status(TELEGRAM_STATE_ERROR, "Chat peer is unavailable"); return;
    }
    tl_put_u32(&w, 0); tl_put_u32(&w, 0); tl_put_u32(&w, 0); tl_put_u32(&w, TELEGRAM_MESSAGE_LIMIT);
    tl_put_u32(&w, 0); tl_put_u32(&w, 0); tl_put_u64(&w, 0);
    telegram_rpc_error_t error = {0};
    uint8_t *response = heap_caps_malloc(65536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *unpacked = heap_caps_malloc(65536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t response_length = 0;
    if (show_loading) update_status(TELEGRAM_STATE_LOADING_HISTORY, "Loading messages");
    if (!response || !unpacked || w.failed || !telegram_rpc_call(&s_rpc_client, "messages.getHistory",
            request, w.length, response, 65536, &response_length, &error)) {
        free(unpacked); free(response); rpc_failed(&error); return;
    }
    const uint8_t *reply = response; size_t reply_length = response_length;
    telegram_message_list_t parsed = {0};
    bool ok = unpack_gzip_reply(response, response_length, unpacked, 65536, &reply, &reply_length) &&
              parse_history(reply, reply_length, &parsed);
    free(unpacked); free(response);
    if (!ok) { update_status(TELEGRAM_STATE_ERROR, "Unsupported history reply"); return; }
    portENTER_CRITICAL(&s_lock); s_messages = parsed; s_messages_ready = true; portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "Telegram history loaded: %u", parsed.count);
    if (show_loading) update_status(TELEGRAM_STATE_CHAT_READY, "Chat ready");
    else update_status(TELEGRAM_STATE_CHAT_READY, "");
}

static void send_message(void)
{
    uint8_t request[256], response[8192]; size_t response_length = 0;
    tl_writer_t w; tl_writer_init(&w, request, sizeof(request));
    tl_put_u32(&w, TL_MESSAGES_SEND_MESSAGE);
    tl_put_u32(&w, 0); /* plain text, no reply/entities/media */
    if (!write_input_peer(&w, &s_history_dialog)) {
        update_status(TELEGRAM_STATE_ERROR, "Chat peer is unavailable"); return;
    }
    tl_put_string(&w, s_outgoing);
    uint64_t random_id = ((uint64_t)esp_random() << 32) | esp_random();
    if (random_id == 0) random_id = 1;
    tl_put_u64(&w, random_id);
    telegram_rpc_error_t error = {0};
    if (w.failed || !telegram_rpc_call(&s_rpc_client, "messages.sendMessage", request, w.length,
            response, sizeof(response), &response_length, &error)) {
        ESP_LOGW(TAG, "messages.sendMessage failed: %s", error.message[0] ? error.message : "unknown");
        update_status(TELEGRAM_STATE_CHAT_READY, "Message not sent");
        return;
    }
    portENTER_CRITICAL(&s_lock);
    if (s_messages.count < TELEGRAM_MESSAGE_LIMIT) {
        memmove(&s_messages.items[1], &s_messages.items[0],
                s_messages.count * sizeof(s_messages.items[0]));
        ++s_messages.count;
    } else {
        memmove(&s_messages.items[1], &s_messages.items[0],
                (TELEGRAM_MESSAGE_LIMIT - 1) * sizeof(s_messages.items[0]));
    }
    s_messages.items[0] = (telegram_message_t){.outgoing = true, .supported_text = true};
    struct timeval now; gettimeofday(&now, NULL);
    s_messages.items[0].date = (uint32_t)((int64_t)now.tv_sec + s_session.time_offset);
    s_messages.items[0].delivery = 1;
    snprintf(s_messages.items[0].text, sizeof(s_messages.items[0].text), "%s", s_outgoing);
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "Telegram text message sent");
    update_status(TELEGRAM_STATE_CHAT_READY, "Message sent");
}

static void worker(void *argument)
{
    job_t job = (job_t)(intptr_t)argument;
    if (job == JOB_KEY && establish_key())
        update_status(s_session.authorized ? TELEGRAM_STATE_AUTHORIZED : TELEGRAM_STATE_NEED_PHONE,
                      s_session.authorized ? "Telegram authorized" : "Enter phone number");
    else if (job == JOB_PHONE) send_phone();
    else if (job == JOB_CODE) sign_in();
    else if (job == JOB_PASSWORD) check_password();
    else if (job == JOB_DIALOGS) load_dialogs();
    else if (job == JOB_HISTORY) load_history(telegram_key_service_status().state != TELEGRAM_STATE_CHAT_READY);
    else if (job == JOB_SEND) send_message();
    else if (job == JOB_AVATAR) telegram_avatar_process_one();
    else if (job == JOB_LISTEN) (void)telegram_rpc_listen(&s_rpc_client);
    portENTER_CRITICAL(&s_lock); s_busy = false; portEXIT_CRITICAL(&s_lock);
    vTaskDelete(NULL);
}

void telegram_key_service_init(void)
{
    telegram_session_load(&s_session);
    telegram_rpc_client_init(&s_rpc_client, &s_session);
    telegram_media_dc_init(&s_rpc_client);
    telegram_avatar_init();
    s_rpc_client.update_callback = on_telegram_update;
    s_rpc_client.update_context = NULL;
    update_status(TELEGRAM_STATE_IDLE, "service initialized");
    if (telegram_session_has_key(&s_session)) ESP_LOGI(TAG, "MTProto auth key loaded from NVS");
    if (s_session.authorized && telegram_session_has_key(&s_session)) ESP_LOGI(TAG, "Telegram session restored");
}

void telegram_key_service_open(void)
{
    s_open = true;
    telegram_status_t current = telegram_key_service_status();
    portENTER_CRITICAL(&s_lock);
    bool busy = s_busy;
    portEXIT_CRITICAL(&s_lock);
    if (busy || current.state == TELEGRAM_STATE_WAITING_FOR_CODE ||
        current.state == TELEGRAM_STATE_NEED_PASSWORD ||
        current.state == TELEGRAM_STATE_SENDING_CODE ||
        current.state == TELEGRAM_STATE_SIGNING_IN ||
        current.state == TELEGRAM_STATE_CHECKING_PASSWORD) {
        ESP_LOGI(TAG, "login FSM retained on app open: %s",
                 state_name(current.state));
        return;
    }
    if (s_session.authorized && telegram_session_has_key(&s_session)) {
        s_dialog_folder = 0;
        if (wifi_service_is_connected()) {
            update_status(TELEGRAM_STATE_LOADING_CHATS, "Loading chats");
            queue(JOB_DIALOGS);
        } else update_status(TELEGRAM_STATE_WAITING_FOR_WIFI, "Waiting for WiFi");
    }
    else if (telegram_session_has_key(&s_session)) {
        if (wifi_service_is_connected()) update_status(TELEGRAM_STATE_NEED_PHONE, "Enter phone number");
        else update_status(TELEGRAM_STATE_WAITING_FOR_WIFI, "Waiting for WiFi");
    }
    else update_status(TELEGRAM_STATE_WAITING_FOR_WIFI, "Waiting for WiFi");
}
void telegram_key_service_close(void)
{
    s_open = false;
    portENTER_CRITICAL(&s_lock);
    s_dialogs = (telegram_dialog_list_t){0}; s_dialogs_ready = false;
    s_messages = (telegram_message_list_t){0}; s_messages_ready = false;
    portEXIT_CRITICAL(&s_lock);
}
telegram_status_t telegram_key_service_status(void)
{ telegram_status_t value; portENTER_CRITICAL(&s_lock); value = s_status; portEXIT_CRITICAL(&s_lock); return value; }

static bool queue(job_t job)
{
    portENTER_CRITICAL(&s_lock);
    bool ok = true;
    if (!s_busy) {
        s_busy = true;
        s_pending = job;
    } else if (job != JOB_AVATAR && job != JOB_LISTEN) {
        /* Foreground actions must not be lost while a background avatar RPC is
           finishing. Only one deferred network action is retained. */
        s_deferred = job;
    } else {
        ok = false;
    }
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

void telegram_key_service_poll(void)
{
    if (!s_open) return;
    portENTER_CRITICAL(&s_lock);
    bool idle = !s_busy;
    job_t deferred = idle ? s_deferred : JOB_NONE;
    if (deferred != JOB_NONE) s_deferred = JOB_NONE;
    portEXIT_CRITICAL(&s_lock);
    if (deferred != JOB_NONE) (void)queue(deferred);
    if (telegram_key_service_status().state == TELEGRAM_STATE_WAITING_FOR_WIFI &&
        wifi_service_is_connected()) queue(s_session.authorized ? JOB_DIALOGS : JOB_KEY);
    telegram_state_t state = telegram_key_service_status().state;
    if (s_updates_pending && !s_busy) {
        s_updates_pending = false;
        (void)queue(state == TELEGRAM_STATE_CHAT_READY ? JOB_HISTORY : JOB_DIALOGS);
    } else if (telegram_avatar_has_pending() && !s_busy) {
        (void)queue(JOB_AVATAR);
    } else if ((state == TELEGRAM_STATE_CHATS_READY || state == TELEGRAM_STATE_CHAT_READY) &&
               !s_busy && esp_timer_get_time() - s_last_listen_us >= 250000) {
        s_last_listen_us = esp_timer_get_time();
        (void)queue(JOB_LISTEN);
    }
    job_t job = JOB_NONE;
    portENTER_CRITICAL(&s_lock); if (s_pending != JOB_NONE) { job = s_pending; s_pending = JOB_NONE; } portEXIT_CRITICAL(&s_lock);
    if (job != JOB_NONE && xTaskCreate(worker, "telegram", 24576, (void *)(intptr_t)job, 3, NULL) != pdPASS) {
        portENTER_CRITICAL(&s_lock); s_busy = false; portEXIT_CRITICAL(&s_lock);
        update_status(TELEGRAM_STATE_ERROR, "Cannot start Telegram worker");
    }
}

bool telegram_key_service_submit_phone(const char *phone)
{
    if (telegram_key_service_status().state != TELEGRAM_STATE_NEED_PHONE ||
        !wifi_service_is_connected() || !phone || strlen(phone) >= sizeof(s_phone)) return false;
    snprintf(s_phone, sizeof(s_phone), "%s", phone); return queue(JOB_PHONE);
}
bool telegram_key_service_submit_code(const char *code)
{
    if (telegram_key_service_status().state != TELEGRAM_STATE_WAITING_FOR_CODE ||
        !wifi_service_is_connected() || !code || strlen(code) >= sizeof(s_value)) return false;
    snprintf(s_value, sizeof(s_value), "%s", code); return queue(JOB_CODE);
}
bool telegram_key_service_submit_password(const char *password)
{
    if (telegram_key_service_status().state != TELEGRAM_STATE_NEED_PASSWORD ||
        !wifi_service_is_connected() || !password || strlen(password) >= sizeof(s_value)) return false;
    snprintf(s_value, sizeof(s_value), "%s", password); return queue(JOB_PASSWORD);
}

bool telegram_key_service_dialogs(telegram_dialog_list_t *out)
{
    if (!out) return false;
    portENTER_CRITICAL(&s_lock); *out = s_dialogs; bool ready = s_dialogs_ready; portEXIT_CRITICAL(&s_lock);
    return ready;
}

bool telegram_key_service_load_folder(int folder_id)
{
    if (folder_id < 0 || folder_id > 1 || !s_session.authorized || !wifi_service_is_connected()) return false;
    s_dialog_folder = folder_id;
    return queue(JOB_DIALOGS);
}

bool telegram_key_service_load_history(const telegram_dialog_t *dialog)
{
    if (!dialog || !s_session.authorized || !wifi_service_is_connected()) return false;
    s_history_dialog = *dialog;
    portENTER_CRITICAL(&s_lock); s_messages = (telegram_message_list_t){0}; s_messages_ready = false; portEXIT_CRITICAL(&s_lock);
    return queue(JOB_HISTORY);
}

bool telegram_key_service_messages(telegram_message_list_t *out)
{
    if (!out) return false;
    portENTER_CRITICAL(&s_lock); *out = s_messages; bool ready = s_messages_ready; portEXIT_CRITICAL(&s_lock);
    return ready;
}

bool telegram_key_service_send_message(const char *text)
{
    if (!text || !text[0] || strlen(text) >= sizeof(s_outgoing) ||
        telegram_key_service_status().state != TELEGRAM_STATE_CHAT_READY) return false;
    snprintf(s_outgoing, sizeof(s_outgoing), "%s", text);
    return queue(JOB_SEND);
}
