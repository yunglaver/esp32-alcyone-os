#include "apps/file_browser.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"
#include "assets/file_manager_background.h"
#include "ui/chrome.h"

#define STORAGE_PATH "/storage"
#define SCAN_PER_TICK 4
#define INITIAL_SCAN_COUNT 10

static const char *TAG = "FILES";

static int item_count(void *context)
{
    return ((file_browser_t *)context)->item_count;
}

static struct dirent *next_item(DIR *directory)
{
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            return entry;
    }
    return NULL;
}

static bool get_item(void *context, int index, list_item_t *item)
{
    file_browser_t *browser = context;
    DIR *directory = opendir(browser->current_path);
    if (directory == NULL) return false;

    struct dirent *entry = NULL;
    for (int current = 0; current <= index; ++current) {
        entry = next_item(directory);
        if (entry == NULL) {
            closedir(directory);
            return false;
        }
    }

    *item = (list_item_t){0};
    strncpy(item->title, entry->d_name, sizeof(item->title) - 1);
    if (entry->d_type == DT_DIR) {
        item->icon = UI_ICON_FOLDER;
    } else {
        item->icon = UI_ICON_FILE;
    }
    closedir(directory);
    return true;
}

static bool begin_directory(file_browser_t *browser, const char *path, int64_t now_us)
{
    DIR *directory = opendir(path);
    if (directory == NULL) return false;

    if (browser->scan_directory != NULL) closedir((DIR *)browser->scan_directory);
    browser->scan_directory = directory;
    browser->scan_finished = false;
    browser->item_count = 0;
    strncpy(browser->current_path, path, sizeof(browser->current_path) - 1);
    browser->current_path[sizeof(browser->current_path) - 1] = '\0';
    list_view_init(&browser->list, 31, 22, SCREEN_FONT_COMPACT);
    browser->list.focused_at_us = now_us;
    return true;
}

static void scan_more(file_browser_t *browser, int limit)
{
    if (!browser->mounted || browser->scan_finished) return;
    for (int step = 0; step < limit; ++step) {
        if (next_item((DIR *)browser->scan_directory) == NULL) {
            closedir((DIR *)browser->scan_directory);
            browser->scan_directory = NULL;
            browser->scan_finished = true;
            break;
        }
        browser->item_count++;
    }
}

void file_browser_init(file_browser_t *browser)
{
    *browser = (file_browser_t){0};
    list_view_init(&browser->list, 31, 22, SCREEN_FONT_COMPACT);
}

bool file_browser_open(file_browser_t *browser)
{
    if (browser->mounted) return true;

    esp_vfs_fat_mount_config_t config = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 4096,
    };
    wl_handle_t handle = WL_INVALID_HANDLE;
    esp_err_t result = esp_vfs_fat_spiflash_mount_rw_wl(
        STORAGE_PATH, "storage", &config, &handle
    );
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Could not mount storage: %s", esp_err_to_name(result));
        return false;
    }

    browser->mounted = true;
    browser->wear_level_handle = (void *)(intptr_t)handle;
    if (!begin_directory(browser, STORAGE_PATH, 0)) {
        esp_vfs_fat_spiflash_unmount_rw_wl(STORAGE_PATH, handle);
        browser->mounted = false;
        return false;
    }
    /* Fill the visible window before the first frame. The rest stays incremental. */
    scan_more(browser, INITIAL_SCAN_COUNT);
    return true;
}

void file_browser_close(file_browser_t *browser)
{
    if (!browser->mounted) return;
    if (browser->scan_directory != NULL) closedir((DIR *)browser->scan_directory);
    esp_vfs_fat_spiflash_unmount_rw_wl(
        STORAGE_PATH, (wl_handle_t)(intptr_t)browser->wear_level_handle
    );
    *browser = (file_browser_t){0};
    list_view_init(&browser->list, 31, 22, SCREEN_FONT_COMPACT);
}

void file_browser_tick(file_browser_t *browser)
{
    scan_more(browser, SCAN_PER_TICK);
}

bool file_browser_open_selected(file_browser_t *browser, int64_t now_us)
{
    const list_source_t source = {item_count, get_item, browser};
    const list_item_t *item = list_view_selected(&browser->list, &source);
    if (item == NULL || item->icon != UI_ICON_FOLDER) return false;

    char path[FILE_BROWSER_PATH_LENGTH];
    int written = snprintf(path, sizeof(path), "%s/%s",
                           browser->current_path, item->title);
    if (written < 0 || written >= (int)sizeof(path)) return false;
    if (!begin_directory(browser, path, now_us)) return false;
    scan_more(browser, INITIAL_SCAN_COUNT);
    return true;
}

bool file_browser_go_to_parent(file_browser_t *browser, int64_t now_us)
{
    if (strcmp(browser->current_path, STORAGE_PATH) == 0) return false;

    char parent[FILE_BROWSER_PATH_LENGTH];
    strncpy(parent, browser->current_path, sizeof(parent) - 1);
    parent[sizeof(parent) - 1] = '\0';
    char *separator = strrchr(parent, '/');
    if (separator == NULL || separator < parent + strlen(STORAGE_PATH)) return false;
    *separator = '\0';
    if (!begin_directory(browser, parent, now_us)) return false;
    scan_more(browser, INITIAL_SCAN_COUNT);
    return true;
}

bool file_browser_move(file_browser_t *browser, int direction, int64_t now_us)
{
    const list_source_t source = {item_count, get_item, browser};
    return list_view_move(&browser->list, &source, direction, now_us);
}

void file_browser_draw(file_browser_t *browser, int64_t now_us)
{
    const list_source_t source = {item_count, get_item, browser};
    chrome_draw(file_manager_background_image, "Open", "Back");
    if (browser->item_count > 0 || browser->scan_finished)
        list_view_draw(&browser->list, &source, now_us);
    screen_present();
}
