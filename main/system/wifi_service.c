#include "system/wifi_service.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "ui/status_bar.h"

static const char *TAG = "WIFI";

static bool s_initialized;
static bool s_enabled;
static volatile bool s_scan_done;
static volatile bool s_got_ip;
static volatile bool s_disconnected;
static volatile bool s_ignore_next_disconnect;
static bool s_scanning;
static wifi_connection_state_t s_connection = WIFI_CONNECTION_IDLE;
static wifi_ap_record_t s_networks[WIFI_SERVICE_MAX_NETWORKS];
static int s_network_count;
static uint32_t s_revision;
static char s_connecting_ssid[WIFI_SERVICE_SSID_LENGTH];
static char s_connected_ssid[WIFI_SERVICE_SSID_LENGTH];

static void wifi_event(void *context, esp_event_base_t base,
                       int32_t event_id, void *event_data)
{
    (void)context;
    (void)event_data;
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
        s_scan_done = true;
    } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_ignore_next_disconnect) s_ignore_next_disconnect = false;
        else s_disconnected = true;
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        s_got_ip = true;
    }
}

static bool initialize_nvs(void)
{
    esp_err_t result = nvs_flash_init();
    if (result == ESP_ERR_NVS_NO_FREE_PAGES || result == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        result = nvs_flash_init();
    }
    return result == ESP_OK;
}

bool wifi_service_init(void)
{
    if (s_initialized) return true;
    if (!initialize_nvs()) return false;

    esp_err_t result = esp_netif_init();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) return false;
    result = esp_event_loop_create_default();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) return false;
    if (esp_netif_create_default_wifi_sta() == NULL) return false;

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&config) != ESP_OK) return false;
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                wifi_event, NULL));
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) return false;

    s_initialized = true;
    /* Radios stay off after boot. The user explicitly enables WiFi in Settings. */
    s_enabled = false;
    s_revision++;
    ESP_LOGI(TAG, "WiFi station service ready (radio off)");
    return true;
}

bool wifi_service_start_scan(void)
{
    if (!wifi_service_init() || !s_enabled || s_scanning) return false;
    s_network_count = 0;
    memset(s_networks, 0, sizeof(s_networks));
    esp_err_t result = esp_wifi_scan_start(NULL, false);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Could not start scan: %s", esp_err_to_name(result));
        return false;
    }
    s_scanning = true;
    s_revision++;
    return true;
}

bool wifi_service_set_enabled(bool enabled)
{
    if (!wifi_service_init()) return false;
    if (enabled == s_enabled) return true;

    if (enabled) {
        if (esp_wifi_start() != ESP_OK) return false;
        s_enabled = true;
    } else {
        if (esp_wifi_stop() != ESP_OK) {
            return false;
        }
        s_ignore_next_disconnect = false;
        s_enabled = false;
        s_scanning = false;
        s_scan_done = false;
        s_got_ip = false;
        s_disconnected = false;
        s_network_count = 0;
        s_connection = WIFI_CONNECTION_IDLE;
        s_connecting_ssid[0] = '\0';
        s_connected_ssid[0] = '\0';
        status_bar_set_network_connected(false);
    }
    s_revision++;
    /* Enabling WiFi immediately populates the network list. */
    if (enabled) wifi_service_start_scan();
    return true;
}

bool wifi_service_is_enabled(void)
{
    return s_enabled;
}

bool wifi_service_connect(const char *ssid, const char *password)
{
    if (!wifi_service_init() || !s_enabled || ssid == NULL || ssid[0] == '\0')
        return false;

    wifi_config_t config = {0};
    size_t ssid_length = strnlen(ssid, sizeof(config.sta.ssid));
    size_t password_length = strnlen(password, sizeof(config.sta.password));
    memcpy(config.sta.ssid, ssid, ssid_length);
    memcpy(config.sta.password, password, password_length);
    config.sta.threshold.authmode = WIFI_AUTH_OPEN;

    esp_err_t disconnect_result = esp_wifi_disconnect();
    s_ignore_next_disconnect = disconnect_result == ESP_OK;
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK) return false;
    if (esp_wifi_connect() != ESP_OK) return false;

    s_connection = WIFI_CONNECTION_CONNECTING;
    strncpy(s_connecting_ssid, ssid, sizeof(s_connecting_ssid) - 1);
    s_connecting_ssid[sizeof(s_connecting_ssid) - 1] = '\0';
    s_connected_ssid[0] = '\0';
    status_bar_set_network_connected(false);
    s_revision++;
    ESP_LOGI(TAG, "Connecting to %s", ssid);
    return true;
}

bool wifi_service_disconnect(void)
{
    if (!s_initialized || !s_enabled || s_connection == WIFI_CONNECTION_IDLE)
        return false;
    s_ignore_next_disconnect = true;
    if (esp_wifi_disconnect() != ESP_OK) {
        s_ignore_next_disconnect = false;
        return false;
    }
    s_connection = WIFI_CONNECTION_IDLE;
    s_connecting_ssid[0] = '\0';
    s_connected_ssid[0] = '\0';
    status_bar_set_network_connected(false);
    s_revision++;
    return true;
}

bool wifi_service_is_connected_to(const char *ssid)
{
    return ssid != NULL && s_connection == WIFI_CONNECTION_CONNECTED &&
        strcmp(ssid, s_connected_ssid) == 0;
}

bool wifi_service_is_connected(void)
{
    return s_connection == WIFI_CONNECTION_CONNECTED;
}

bool wifi_service_poll(void)
{
    bool changed = false;
    if (s_scan_done) {
        s_scan_done = false;
        uint16_t count = WIFI_SERVICE_MAX_NETWORKS;
        if (esp_wifi_scan_get_ap_records(&count, s_networks) == ESP_OK)
            s_network_count = count;
        else s_network_count = 0;
        s_scanning = false;
        s_revision++;
        changed = true;
    }
    if (s_got_ip) {
        s_got_ip = false;
        s_connection = WIFI_CONNECTION_CONNECTED;
        strncpy(s_connected_ssid, s_connecting_ssid, sizeof(s_connected_ssid) - 1);
        s_connected_ssid[sizeof(s_connected_ssid) - 1] = '\0';
        status_bar_set_network_connected(true);
        s_revision++;
        changed = true;
    }
    if (s_disconnected) {
        s_disconnected = false;
        s_connection = s_connection == WIFI_CONNECTION_CONNECTING ?
            WIFI_CONNECTION_FAILED : WIFI_CONNECTION_IDLE;
        s_connected_ssid[0] = '\0';
        status_bar_set_network_connected(false);
        s_revision++;
        changed = true;
    }
    return changed;
}

bool wifi_service_is_scanning(void)
{
    return s_scanning;
}

int wifi_service_network_count(void)
{
    return s_network_count;
}

bool wifi_service_network_name(int index, char *name, size_t name_size)
{
    if (index < 0 || index >= s_network_count || name == NULL || name_size == 0)
        return false;
    const char *ssid = (const char *)s_networks[index].ssid;
    if (ssid[0] == '\0') ssid = "<hidden network>";
    strncpy(name, ssid, name_size - 1);
    name[name_size - 1] = '\0';
    return true;
}

wifi_connection_state_t wifi_service_connection_state(void)
{
    return s_connection;
}

uint32_t wifi_service_revision(void)
{
    return s_revision;
}
