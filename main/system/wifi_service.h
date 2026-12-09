#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_SERVICE_MAX_NETWORKS 20
#define WIFI_SERVICE_SSID_LENGTH 33

typedef enum {
    WIFI_CONNECTION_IDLE,
    WIFI_CONNECTION_CONNECTING,
    WIFI_CONNECTION_CONNECTED,
    WIFI_CONNECTION_FAILED,
} wifi_connection_state_t;

bool wifi_service_init(void);
bool wifi_service_start_scan(void);
bool wifi_service_set_enabled(bool enabled);
bool wifi_service_is_enabled(void);
bool wifi_service_connect(const char *ssid, const char *password);
bool wifi_service_disconnect(void);
bool wifi_service_is_connected_to(const char *ssid);
bool wifi_service_is_connected(void);
bool wifi_service_poll(void);

bool wifi_service_is_scanning(void);
int wifi_service_network_count(void);
bool wifi_service_network_name(int index, char *name, size_t name_size);
wifi_connection_state_t wifi_service_connection_state(void);
uint32_t wifi_service_revision(void);
