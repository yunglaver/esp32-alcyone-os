get_filename_component(FW_WORKSPACE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(FW_J2ME_ROOT "${FW_WORKSPACE_ROOT}/ESP32-J2ME")

idf_component_register(
    SRCS
        "main.c"
        "screen.c"
        "keypad_matrix.c"
        "system/input.c"
        "system/app_manager.c"
        "system/wifi_service.c"
        "system/clock_service.c"
        "system/multitap.c"
        "telegram/tl_codec.c"
        "telegram/telegram_session.c"
        "telegram/mtproto_crypto.c"
        "telegram/mtproto_transport.c"
        "telegram/mtproto_handshake.c"
        "telegram/telegram_rpc.c"
        "telegram/telegram_media_dc.c"
        "telegram/telegram_avatar.c"
        "telegram/telegram_srp.c"
        "telegram/telegram_key_service.c"
        "apps/warrior.c"
        "apps/file_browser.c"
        "apps/notes.c"
        "apps/telegram.c"
        "settings/wifi_settings.c"
        "settings/time_settings.c"
        "ui/home.c"
        "ui/chrome.c"
        "ui/status_bar.c"
        "ui/icons.c"
        "ui/list_view.c"
        "ui/menu_screen.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        forgotten_warrior_runtime
        esp_driver_gpio
        esp_driver_spi
        esp_lcd
        esp_timer
        fatfs
        wear_levelling
        esp_wifi
        esp_event
        esp_netif
        nvs_flash
        mbedtls
        lwip
)

fatfs_create_spiflash_image(
    storage
    "${FW_J2ME_ROOT}/files"
    FLASH_IN_PROJECT
    PRESERVE_TIME
)
