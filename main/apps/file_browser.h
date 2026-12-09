#pragma once

#include <stdbool.h>

#include "ui/list_view.h"

#define FILE_BROWSER_PATH_LENGTH 512

typedef struct {
    bool mounted;
    bool scan_finished;
    int item_count;
    void *wear_level_handle;
    void *scan_directory;
    char current_path[FILE_BROWSER_PATH_LENGTH];
    list_view_t list;
} file_browser_t;

void file_browser_init(file_browser_t *browser);
bool file_browser_open(file_browser_t *browser);
void file_browser_close(file_browser_t *browser);
void file_browser_tick(file_browser_t *browser);
bool file_browser_move(file_browser_t *browser, int direction, int64_t now_us);
bool file_browser_open_selected(file_browser_t *browser, int64_t now_us);
bool file_browser_go_to_parent(file_browser_t *browser, int64_t now_us);
void file_browser_draw(file_browser_t *browser, int64_t now_us);
