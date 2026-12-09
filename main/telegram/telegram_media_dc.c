#include "telegram/telegram_media_dc.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "telegram/mtproto_handshake.h"
#include "telegram/telegram_session.h"
#include "telegram/tl_codec.h"

#define TL_AUTH_EXPORT_AUTHORIZATION 0xe5bfffcdU
#define TL_AUTH_EXPORTED_AUTHORIZATION 0xdf969c2dU
#define TL_AUTH_IMPORT_AUTHORIZATION 0xa57a7dadU
#define TL_UPDATES_GET_STATE 0xedd4882aU

static const char *TAG = "MEDIA_DC";
static telegram_rpc_client_t *s_main_client;
static telegram_session_t s_media_session;
static telegram_rpc_client_t s_media_client;
static int s_ready_dc;

void telegram_media_dc_init(telegram_rpc_client_t *main_client)
{
    s_main_client = main_client;
    telegram_session_reset(&s_media_session);
    telegram_rpc_client_init(&s_media_client, &s_media_session);
    s_media_client.persist_session = false;
    s_ready_dc = 0;
}

void telegram_media_dc_close(void)
{
    telegram_rpc_client_disconnect(&s_media_client);
    telegram_session_reset(&s_media_session);
    mtproto_transport_init(&s_media_client.transport, &s_media_session);
    s_ready_dc = 0;
}

static esp_err_t export_authorization(int dc_id, uint64_t *id, uint8_t **bytes, size_t *bytes_length)
{
    uint8_t request[8]; uint8_t *reply = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_main_client || !reply) { free(reply); return ESP_ERR_NO_MEM; }
    tl_writer_t writer; tl_writer_init(&writer, request, sizeof(request));
    tl_put_u32(&writer, TL_AUTH_EXPORT_AUTHORIZATION); tl_put_u32(&writer, (uint32_t)dc_id);
    size_t reply_length = 0; telegram_rpc_error_t error = {0};
    bool ok = !writer.failed && telegram_rpc_call(s_main_client, "auth.exportAuthorization", request,
        writer.length, reply, 4096, &reply_length, &error);
    if (!ok) { ESP_LOGW(TAG, "exportAuthorization failed: %s", error.message); free(reply); return ESP_FAIL; }
    tl_reader_t reader; tl_reader_init(&reader, reply, reply_length);
    if (tl_get_u32(&reader) != TL_AUTH_EXPORTED_AUTHORIZATION || !(*id = tl_get_u64(&reader))) {
        free(reply); return ESP_ERR_INVALID_RESPONSE;
    }
    const uint8_t *raw = NULL; size_t length = 0;
    if (!tl_get_bytes(&reader, &raw, &length) || !length) { free(reply); return ESP_ERR_INVALID_RESPONSE; }
    *bytes = heap_caps_malloc(length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!*bytes) { free(reply); return ESP_ERR_NO_MEM; }
    memcpy(*bytes, raw, length); *bytes_length = length;
    free(reply);
    ESP_LOGI(TAG, "exportAuthorization OK");
    return ESP_OK;
}

esp_err_t telegram_media_dc_open(int dc_id)
{
    if (dc_id < 1 || dc_id > 5 || !s_main_client) return ESP_ERR_INVALID_ARG;
    if (s_ready_dc == dc_id) return ESP_OK;
    telegram_media_dc_close();
    ESP_LOGI(TAG, "opening dc=%d", dc_id);
    /* auth.exportAuthorization rejects the current DC with DC_ID_INVALID. An auth
       key belongs to a DC, not to one TCP connection, so a second connection to
       that same DC can safely reuse the key with its own transport/session_id. */
    if (dc_id == s_main_client->session->dc_id) {
        s_media_session = *s_main_client->session;
        mtproto_transport_init(&s_media_client.transport, &s_media_session);
        if (!mtproto_transport_connect(&s_media_client.transport, dc_id)) {
            telegram_media_dc_close();
            return ESP_FAIL;
        }
        s_media_client.connected = true;
        uint32_t state_request = TL_UPDATES_GET_STATE;
        uint8_t reply[1024]; size_t reply_length = 0; telegram_rpc_error_t error = {0};
        if (!telegram_rpc_call(&s_media_client, "updates.getState",
                               (uint8_t *)&state_request, sizeof(state_request),
                               reply, sizeof(reply), &reply_length, &error)) {
            ESP_LOGW(TAG, "same-DC authorization verification failed: %s", error.message);
            telegram_media_dc_close();
            return ESP_FAIL;
        }
        s_ready_dc = dc_id;
        ESP_LOGI(TAG, "reused main auth key dc=%d", dc_id);
        ESP_LOGI(TAG, "ready dc=%d", dc_id);
        return ESP_OK;
    }

    s_media_session.dc_id = dc_id;
    mtproto_transport_init(&s_media_client.transport, &s_media_session);
    char handshake_error[80] = {0};
    if (!mtproto_transport_connect(&s_media_client.transport, dc_id) ||
        !mtproto_create_auth_key_transient(&s_media_client.transport, dc_id,
                                           handshake_error, sizeof(handshake_error))) {
        ESP_LOGW(TAG, "auth key failed dc=%d", dc_id);
        telegram_media_dc_close(); return ESP_FAIL;
    }
    s_media_client.connected = true;
    ESP_LOGI(TAG, "auth key established dc=%d", dc_id);
    uint64_t export_id = 0; uint8_t *export_bytes = NULL; size_t export_length = 0;
    esp_err_t result = export_authorization(dc_id, &export_id, &export_bytes, &export_length);
    if (result != ESP_OK) { telegram_media_dc_close(); return result; }
    uint8_t *request = heap_caps_malloc(export_length + 32, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t reply[1024]; size_t reply_length = 0; telegram_rpc_error_t error = {0};
    if (!request) { free(export_bytes); telegram_media_dc_close(); return ESP_ERR_NO_MEM; }
    tl_writer_t writer; tl_writer_init(&writer, request, export_length + 32);
    tl_put_u32(&writer, TL_AUTH_IMPORT_AUTHORIZATION); tl_put_u64(&writer, export_id);
    tl_put_bytes(&writer, export_bytes, export_length);
    free(export_bytes);
    bool imported = !writer.failed && telegram_rpc_call(&s_media_client, "auth.importAuthorization",
        request, writer.length, reply, sizeof(reply), &reply_length, &error);
    free(request);
    if (!imported) { ESP_LOGW(TAG, "importAuthorization failed: %s", error.message); telegram_media_dc_close(); return ESP_FAIL; }
    ESP_LOGI(TAG, "importAuthorization OK");
    uint32_t state_request = TL_UPDATES_GET_STATE;
    if (!telegram_rpc_call(&s_media_client, "updates.getState", (uint8_t *)&state_request, 4,
                           reply, sizeof(reply), &reply_length, &error)) {
        ESP_LOGW(TAG, "authorization verification failed: %s", error.message);
        telegram_media_dc_close(); return ESP_FAIL;
    }
    s_ready_dc = dc_id;
    ESP_LOGI(TAG, "ready dc=%d", dc_id);
    return ESP_OK;
}

esp_err_t telegram_media_dc_rpc(const char *method, const uint8_t *query, size_t query_length,
                                uint8_t *result, size_t result_capacity, size_t *result_length,
                                telegram_rpc_error_t *error)
{
    if (!s_ready_dc) return ESP_ERR_INVALID_STATE;
    return telegram_rpc_call(&s_media_client, method, query, query_length, result,
                             result_capacity, result_length, error) ? ESP_OK : ESP_FAIL;
}
