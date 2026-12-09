#include "telegram/telegram_rpc.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/select.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "telegram/tl_codec.h"

#define TL_INVOKE_WITH_LAYER 0xda9b0d0dU
#define TL_INIT_CONNECTION 0xc1cd5ea9U
#define TL_RPC_RESULT 0xf35c6d01U
#define TL_RPC_ERROR 0x2144ca19U
#define TL_MSG_CONTAINER 0x73f1f8dcU
#define TL_NEW_SESSION_CREATED 0x9ec20908U
#define TL_BAD_MSG_NOTIFICATION 0xa7eff811U
#define TL_BAD_SERVER_SALT 0xedab447bU
#define TL_PONG 0x347773c5U
#define TL_MSGS_ACK 0x62d6b459U
#define TL_VECTOR 0x1cb5c415U
#define TELEGRAM_LAYER 225
#define RPC_PACKET_CAPACITY 65536

static const char *TAG = "TG_RPC";

typedef enum {
    PARSE_CONTINUE,
    PARSE_FOUND,
    PARSE_RETRY,
    PARSE_RPC_ERROR,
    PARSE_INVALID,
} parse_result_t;

static void set_error(telegram_rpc_error_t *error, int code, const char *message)
{
    if (!error) return;
    error->code = code;
    snprintf(error->message, sizeof(error->message), "%s",
             message ? message : "RPC failed");
}

void telegram_rpc_client_init(telegram_rpc_client_t *client,
                              telegram_session_t *session)
{
    *client = (telegram_rpc_client_t){.session = session, .persist_session = true};
    mtproto_transport_init(&client->transport, session);
    ESP_LOGI(TAG, "local session_id changed: initialized");
}

void telegram_rpc_client_disconnect(telegram_rpc_client_t *client)
{
    mtproto_transport_close(&client->transport);
    client->connected = false;
}

void telegram_rpc_client_reset(telegram_rpc_client_t *client)
{
    telegram_session_t *session = client->session;
    telegram_rpc_client_disconnect(client);
    mtproto_transport_init(&client->transport, session);
    ESP_LOGI(TAG, "local session_id changed: auth key/DC reset");
}

static bool ensure_connected(telegram_rpc_client_t *client)
{
    if (client->connected && client->transport.socket >= 0) return true;
    client->connected = mtproto_transport_connect(&client->transport,
                                                   client->session->dc_id);
    return client->connected;
}

static bool send_ack(mtproto_transport_t *transport, uint64_t message_id)
{
    uint8_t body[24];
    tl_writer_t writer;
    tl_writer_init(&writer, body, sizeof(body));
    tl_put_u32(&writer, TL_MSGS_ACK);
    tl_put_u32(&writer, TL_VECTOR);
    tl_put_u32(&writer, 1);
    tl_put_u64(&writer, message_id);
    uint64_t ignored;
    return !writer.failed && mtproto_send_encrypted(
        transport, body, writer.length, false, &ignored);
}

static parse_result_t parse_body(telegram_rpc_client_t *client,
                                 const char *method, uint64_t wanted_id,
                                 uint64_t server_message_id,
                                 const uint8_t *body, size_t length,
                                 uint8_t *output, size_t capacity,
                                 size_t *output_length,
                                 telegram_rpc_error_t *error)
{
    tl_reader_t reader;
    tl_reader_init(&reader, body, length);
    uint32_t constructor = tl_get_u32(&reader);
    if (reader.failed) return PARSE_INVALID;
    ESP_LOGI(TAG, "incoming constructor=0x%08" PRIx32 " waiting=%s",
             constructor, method);

    if (constructor == TL_RPC_RESULT) {
        ESP_LOGI(TAG, "service message: rpc_result waiting=%s", method);
        uint64_t request_id = tl_get_u64(&reader);
        if (reader.failed || request_id != wanted_id) return PARSE_CONTINUE;
        if (reader.offset + 4 <= reader.length) {
            uint32_t result_constructor;
            memcpy(&result_constructor, reader.data + reader.offset, 4);
            ESP_LOGI(TAG, "rpc_result constructor=0x%08" PRIx32
                     " waiting=%s", result_constructor, method);
            if (result_constructor == TL_RPC_ERROR) {
                ESP_LOGW(TAG, "service message: rpc_error waiting=%s", method);
                reader.offset += 4;
                int code = (int32_t)tl_get_u32(&reader);
                char message[64] = {0};
                tl_get_string(&reader, message, sizeof(message));
                set_error(error, code, message);
                return PARSE_RPC_ERROR;
            }
        }
        size_t available = reader.length - reader.offset;
        if (available > capacity) {
            set_error(error, -2, "RPC response too large");
            return PARSE_INVALID;
        }
        memcpy(output, reader.data + reader.offset, available);
        *output_length = available;
        return PARSE_FOUND;
    }

    if (constructor == TL_MSG_CONTAINER) {
        uint32_t count = tl_get_u32(&reader);
        if (reader.failed || count > 64) return PARSE_INVALID;
        parse_result_t aggregate = PARSE_CONTINUE;
        for (uint32_t i = 0; i < count; ++i) {
            uint64_t inner_id = tl_get_u64(&reader);
            (void)tl_get_u32(&reader);
            uint32_t inner_length = tl_get_u32(&reader);
            if (reader.failed || inner_length > reader.length - reader.offset)
                return PARSE_INVALID;
            parse_result_t parsed = parse_body(client, method, wanted_id,
                inner_id, reader.data + reader.offset, inner_length,
                output, capacity, output_length, error);
            reader.offset += inner_length;
            if (parsed != PARSE_CONTINUE) aggregate = parsed;
            if (parsed == PARSE_FOUND || parsed == PARSE_RPC_ERROR ||
                parsed == PARSE_INVALID) return parsed;
        }
        return aggregate;
    }

    if (constructor == TL_NEW_SESSION_CREATED) {
        ESP_LOGI(TAG, "service message: new_session_created");
        (void)tl_get_u64(&reader);
        (void)tl_get_u64(&reader);
        uint64_t salt = tl_get_u64(&reader);
        if (reader.failed) return PARSE_INVALID;
        memcpy(client->session->server_salt, &salt, sizeof(salt));
        if (client->persist_session) telegram_session_save(client->session);
        return PARSE_CONTINUE;
    }

    if (constructor == TL_BAD_SERVER_SALT) {
        ESP_LOGW(TAG, "service message: bad_server_salt");
        (void)tl_get_u64(&reader);
        (void)tl_get_u32(&reader);
        (void)tl_get_u32(&reader);
        uint64_t salt = tl_get_u64(&reader);
        if (reader.failed) return PARSE_INVALID;
        memcpy(client->session->server_salt, &salt, sizeof(salt));
        if (client->persist_session) telegram_session_save(client->session);
        return PARSE_RETRY;
    }

    if (constructor == TL_PONG) {
        ESP_LOGI(TAG, "service message: pong");
        return PARSE_CONTINUE;
    }

    if (constructor == TL_BAD_MSG_NOTIFICATION) {
        (void)tl_get_u64(&reader);
        (void)tl_get_u32(&reader);
        int code = (int32_t)tl_get_u32(&reader);
        if (reader.failed) return PARSE_INVALID;
        if (code == 16 || code == 17) {
            struct timeval now;
            gettimeofday(&now, NULL);
            client->session->time_offset =
                (int32_t)(server_message_id >> 32) - (int32_t)now.tv_sec;
            if (client->persist_session) telegram_session_save(client->session);
            ESP_LOGW(TAG, "service message: bad_msg clock corrected");
            return PARSE_RETRY;
        }
        set_error(error, code, "bad_msg_notification");
        return PARSE_INVALID;
    }

    return PARSE_CONTINUE;
}

static bool wrap_query(const uint8_t *query, size_t query_length,
                       uint8_t *body, size_t capacity, size_t *length)
{
    tl_writer_t writer;
    tl_writer_init(&writer, body, capacity);
    tl_put_u32(&writer, TL_INVOKE_WITH_LAYER);
    tl_put_u32(&writer, TELEGRAM_LAYER);
    tl_put_u32(&writer, TL_INIT_CONNECTION);
    tl_put_u32(&writer, 0);
    tl_put_u32(&writer, CONFIG_TELEGRAM_API_ID);
    tl_put_string(&writer, "Alcyone");
    tl_put_string(&writer, "ESP32-S3");
    tl_put_string(&writer, "1.0");
    tl_put_string(&writer, "en");
    tl_put_string(&writer, "");
    tl_put_string(&writer, "en");
    tl_put_raw(&writer, query, query_length);
    *length = writer.length;
    return !writer.failed;
}

bool telegram_rpc_call(telegram_rpc_client_t *client, const char *method,
                       const uint8_t *query, size_t query_length,
                       uint8_t *result, size_t result_capacity,
                       size_t *result_length, telegram_rpc_error_t *error)
{
    if (error) *error = (telegram_rpc_error_t){0};
    *result_length = 0;
    uint8_t *packet = heap_caps_malloc(RPC_PACKET_CAPACITY,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *wrapped = heap_caps_malloc(query_length + 160,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!packet || !wrapped) {
        free(packet); free(wrapped);
        set_error(error, -1, "Out of memory");
        return false;
    }
    size_t wrapped_length = 0;
    if (!wrap_query(query, query_length, wrapped, query_length + 160,
                    &wrapped_length)) {
        free(packet); free(wrapped);
        set_error(error, -2, "Query serialization failed");
        return false;
    }

    bool success = false;
    bool terminal_error = false;
    for (int attempt = 0; attempt < 3 && !success && !terminal_error; ++attempt) {
        ESP_LOGI(TAG, "RPC send method=%s attempt=%d", method, attempt + 1);
        if (!ensure_connected(client)) {
            set_error(error, -3, "Telegram TCP connection failed");
            continue;
        }
        uint64_t request_id = 0;
        if (!mtproto_send_encrypted(&client->transport, wrapped,
                                    wrapped_length, true, &request_id)) {
            set_error(error, -4, "Encrypted request failed");
            telegram_rpc_client_disconnect(client);
            continue;
        }
        bool retry = false;
        for (int received = 0; received < 8; ++received) {
            size_t packet_length = 0;
            uint64_t server_id = 0;
            if (!mtproto_receive_encrypted(&client->transport, packet,
                    RPC_PACKET_CAPACITY, &packet_length, &server_id)) {
                set_error(error, -5, "Encrypted response failed");
                telegram_rpc_client_disconnect(client);
                retry = true;
                break;
            }
            send_ack(&client->transport, server_id);
            parse_result_t parsed = parse_body(client, method, request_id,
                server_id, packet, packet_length, result, result_capacity,
                result_length, error);
            if (parsed == PARSE_FOUND) { success = true; break; }
            if (parsed == PARSE_RETRY) { retry = true; break; }
            if (parsed == PARSE_RPC_ERROR || parsed == PARSE_INVALID) {
                terminal_error = true;
                break;
            }
        }
        if (!retry && !success && !terminal_error) {
            set_error(error, -6, "Expected RPC result not received");
            terminal_error = true;
        }
    }
    free(packet); free(wrapped);
    return success;
}

static void dispatch_update(telegram_rpc_client_t *client, uint64_t server_id,
                            const uint8_t *body, size_t length)
{
    tl_reader_t r; tl_reader_init(&r, body, length);
    uint32_t constructor = tl_get_u32(&r);
    if (constructor == TL_MSG_CONTAINER) {
        uint32_t count = tl_get_u32(&r);
        for (uint32_t i = 0; !r.failed && i < count; ++i) {
            uint64_t inner = tl_get_u64(&r); (void)tl_get_u32(&r);
            uint32_t size = tl_get_u32(&r);
            if (r.failed || size > r.length - r.offset) break;
            dispatch_update(client, inner, r.data + r.offset, size); r.offset += size;
        }
        return;
    }
    /* Service bodies must still update salt/time, but are not application updates. */
    if (constructor == TL_NEW_SESSION_CREATED || constructor == TL_BAD_SERVER_SALT ||
        constructor == TL_PONG || constructor == TL_MSGS_ACK || constructor == TL_BAD_MSG_NOTIFICATION) {
        uint8_t ignored[1]; size_t ignored_length = 0; telegram_rpc_error_t error = {0};
        (void)parse_body(client, "updates", 0, server_id, body, length, ignored, 0, &ignored_length, &error);
        return;
    }
    ESP_LOGI(TAG, "unsolicited update constructor=0x%08" PRIx32, constructor);
    if (client->update_callback) client->update_callback(body, length, client->update_context);
}

bool telegram_rpc_listen(telegram_rpc_client_t *client)
{
    if (!ensure_connected(client)) return false;
    fd_set readable; FD_ZERO(&readable); FD_SET(client->transport.socket, &readable);
    struct timeval timeout = {0};
    int ready = select(client->transport.socket + 1, &readable, NULL, NULL, &timeout);
    if (ready <= 0 || !FD_ISSET(client->transport.socket, &readable)) return ready == 0;
    uint8_t *packet = heap_caps_malloc(RPC_PACKET_CAPACITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!packet) return false;
    size_t length = 0; uint64_t server_id = 0;
    bool ok = mtproto_receive_encrypted(&client->transport, packet, RPC_PACKET_CAPACITY, &length, &server_id);
    if (ok) { send_ack(&client->transport, server_id); dispatch_update(client, server_id, packet, length); }
    free(packet);
    return ok;
}
