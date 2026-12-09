#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui/icons.h"

#define LIST_CACHE_SIZE 12
#define LIST_LABEL_LENGTH 256

typedef enum {
    LIST_ITEM_NORMAL,
    LIST_ITEM_BUTTON,
    LIST_ITEM_TOGGLE,
} list_item_style_t;

typedef struct {
    char title[LIST_LABEL_LENGTH];
    ui_icon_t icon;
    const uint16_t *image_rgb565;
    char image_placeholder[5];
    list_item_style_t style;
    bool toggle_on;
    bool disabled;
} list_item_t;

typedef int (*list_count_fn)(void *context);
typedef bool (*list_get_item_fn)(void *context, int index, list_item_t *item);

typedef struct {
    list_count_fn count;
    list_get_item_fn get_item;
    void *context;
} list_source_t;

typedef struct {
    int index;
    list_item_t item;
} list_cache_entry_t;

typedef struct {
    int selected;
    int first_visible;
    int row_height;
    int icon_size;
    screen_font_t font;
    int64_t focused_at_us;
    list_cache_entry_t cache[LIST_CACHE_SIZE];
} list_view_t;

void list_view_init(list_view_t *view, int row_height, int icon_size,
                    screen_font_t font);
void list_view_invalidate(list_view_t *view);
bool list_view_move(list_view_t *view, const list_source_t *source, int direction,
                    int64_t now_us);
const list_item_t *list_view_selected(list_view_t *view, const list_source_t *source);
void list_view_draw(list_view_t *view, const list_source_t *source, int64_t now_us);
