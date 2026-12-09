#include "apps/warrior.h"

#include "esp_err.h"
#include "esp_log.h"
#include "forgotten_warrior_runtime.h"
#include "screen.h"

static const char *TAG = "WARRIOR";

static void present_frame(const uint8_t *framebuffer, size_t length, void *context)
{
    warrior_app_t *app = context;
    if (app->running) {
        screen_present_rgb565_be(framebuffer, length);
    }
}

static int poll_key(void *context)
{
    warrior_app_t *app = context;
    if (!app->running || app->block_key_delivery || app->active_key == 0) {
        return -1;
    }

    switch (app->active_key) {
        case 'U': return 'A';
        case 'D': return 'B';
        case 'Y': return 'C';
        case 'N': return 'D';
        default: return app->active_key;
    }
}

static void warrior_runtime_exited(int exit_code, void *context)
{
    warrior_app_t *app = context;
    ESP_LOGI(TAG, "Game ended with code %d", exit_code);
    app->exit_pending = true;
}

void warrior_app_init(warrior_app_t *app)
{
    *app = (warrior_app_t){0};
}

bool warrior_app_start(warrior_app_t *app)
{
    if (app->running) {
        return true;
    }

    if (!app->initialized) {
        const forgotten_warrior_config_t config = {
            .present = present_frame,
            .poll_key = poll_key,
            .on_exit = warrior_runtime_exited,
            .log_write = NULL,
            .user_ctx = app,
            .storage_partition_label = "storage",
        };

        if (forgotten_warrior_runtime_init(&config) != ESP_OK) {
            ESP_LOGE(TAG, "Could not initialize game runtime");
            return false;
        }
        app->initialized = true;
    }

    app->block_key_delivery = true;
    app->exit_pending = false;
    app->running = true;

    if (forgotten_warrior_start(FORGOTTEN_WARRIOR_DEFAULT_JAR) != ESP_OK) {
        ESP_LOGE(TAG, "Could not start game");
        app->running = false;
        return false;
    }
    return true;
}

bool warrior_app_stop(warrior_app_t *app)
{
    if (!app->running) {
        return false;
    }

    app->block_key_delivery = true;
    return forgotten_warrior_request_stop() == ESP_OK;
}

void warrior_app_set_key(warrior_app_t *app, char key)
{
    app->active_key = key;
    if (key == 0) {
        app->block_key_delivery = false;
    }
}

bool warrior_app_take_exit(warrior_app_t *app)
{
    if (!app->exit_pending) {
        return false;
    }

    app->exit_pending = false;
    app->running = false;
    app->active_key = 0;
    app->block_key_delivery = false;

    if (app->initialized) {
        forgotten_warrior_runtime_deinit();
        app->initialized = false;
    }
    return true;
}
