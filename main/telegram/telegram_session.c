#include "telegram/telegram_session.h"

#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"

#define SESSION_VERSION 1
#define SESSION_NAMESPACE "telegram"
#define SESSION_KEY "session"

void telegram_session_reset(telegram_session_t *session)
{ memset(session, 0, sizeof(*session)); session->version = SESSION_VERSION; session->dc_id = 2; }

bool telegram_session_has_key(const telegram_session_t *session)
{
    uint8_t any = 0; for (size_t i = 0; i < sizeof(session->auth_key); ++i) any |= session->auth_key[i];
    return session->version == SESSION_VERSION && any != 0;
}

static esp_err_t open_storage(nvs_handle_t *handle, nvs_open_mode_t mode)
{
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK && error != ESP_ERR_NVS_NO_FREE_PAGES &&
        error != ESP_ERR_NVS_NEW_VERSION_FOUND) return error;
    return nvs_open(SESSION_NAMESPACE, mode, handle);
}

esp_err_t telegram_session_load(telegram_session_t *session)
{
    telegram_session_reset(session); nvs_handle_t handle;
    esp_err_t error = open_storage(&handle, NVS_READONLY); if (error != ESP_OK) return error;
    size_t length = sizeof(*session); error = nvs_get_blob(handle, SESSION_KEY, session, &length);
    nvs_close(handle);
    if (error != ESP_OK || length != sizeof(*session) || session->version != SESSION_VERSION) {
        telegram_session_reset(session); return error == ESP_OK ? ESP_ERR_INVALID_VERSION : error;
    }
    return ESP_OK;
}

esp_err_t telegram_session_save(const telegram_session_t *session)
{
    nvs_handle_t handle = 0; esp_err_t error = open_storage(&handle, NVS_READWRITE);
    if (error == ESP_OK) error = nvs_set_blob(handle, SESSION_KEY, session, sizeof(*session));
    if (error == ESP_OK) error = nvs_commit(handle);
    if (handle) nvs_close(handle);
    return error;
}

esp_err_t telegram_session_clear(void)
{
    nvs_handle_t handle = 0; esp_err_t error = open_storage(&handle, NVS_READWRITE);
    if (error == ESP_OK) error = nvs_erase_key(handle, SESSION_KEY);
    if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    if (error == ESP_OK) error = nvs_commit(handle);
    if (handle) nvs_close(handle);
    return error;
}
