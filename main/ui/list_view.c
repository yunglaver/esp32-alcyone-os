#include "ui/list_view.h"

#include <string.h>

#include "screen.h"

#define CONTENT_TOP 28
#define CONTENT_BOTTOM 294
#define MARQUEE_DELAY_US 2000000
#define MARQUEE_STEP_US 180000

static const list_item_t *cached_item(list_view_t *view, const list_source_t *source,
                                      int index)
{
    if (index < 0 || index >= source->count(source->context)) return NULL;
    for (int slot = 0; slot < LIST_CACHE_SIZE; ++slot) {
        if (view->cache[slot].index == index) return &view->cache[slot].item;
    }

    int slot = index % LIST_CACHE_SIZE;
    if (!source->get_item(source->context, index, &view->cache[slot].item)) return NULL;
    view->cache[slot].index = index;
    return &view->cache[slot].item;
}

void list_view_init(list_view_t *view, int row_height, int icon_size,
                    screen_font_t font)
{
    *view = (list_view_t){.row_height = row_height, .icon_size = icon_size, .font = font};
    for (int slot = 0; slot < LIST_CACHE_SIZE; ++slot) view->cache[slot].index = -1;
}

void list_view_invalidate(list_view_t *view)
{
    for (int slot = 0; slot < LIST_CACHE_SIZE; ++slot) view->cache[slot].index = -1;
}

bool list_view_move(list_view_t *view, const list_source_t *source, int direction,
                    int64_t now_us)
{
    int count = source->count(source->context);
    if (count == 0) return false;
    int next = view->selected + direction;
    if (next < 0 || next >= count) return false;
    view->selected = next;
    int rows = (CONTENT_BOTTOM - CONTENT_TOP) / view->row_height;
    if (view->selected < view->first_visible) view->first_visible = view->selected;
    if (view->selected >= view->first_visible + rows)
        view->first_visible = view->selected - rows + 1;
    view->focused_at_us = now_us;
    return true;
}

const list_item_t *list_view_selected(list_view_t *view, const list_source_t *source)
{
    return cached_item(view, source, view->selected);
}

static void draw_item(list_view_t *view, const list_item_t *item, int index,
                      int y, int64_t now_us)
{
    bool focused = index == view->selected;
    if (focused) {
        /* A translucent white row gives the requested Nokia-like glass focus. */
        screen_blend_rect(4, y + 1, 232, view->row_height - 2, SCREEN_COLOR_WHITE, 5);
        screen_blend_rect(4, y + 1, 3, view->row_height - 2, SCREEN_COLOR_WHITE, 11);
    }
    if (item->style == LIST_ITEM_BUTTON) {
        uint16_t border = item->disabled ? screen_rgb(105, 110, 115) :
            screen_rgb(205, 215, 225);
        screen_draw_rect(8, y + 3, 224, 2, border);
        screen_draw_rect(8, y + view->row_height - 5, 224, 2, border);
        screen_draw_rect(8, y + 3, 2, view->row_height - 6, border);
        screen_draw_rect(230, y + 3, 2, view->row_height - 6, border);
    }

    int text_x = 12 + view->icon_size + 8;
    int text_width = screen_text_width(view->font, item->title);
    int offset = 0;
    if (focused && text_width > 224 - text_x &&
        now_us - view->focused_at_us > MARQUEE_DELAY_US) {
        offset = (now_us - view->focused_at_us - MARQUEE_DELAY_US) / MARQUEE_STEP_US;
        int distance = text_width + 24;
        offset %= distance;
    }

    uint16_t text_color = item->disabled ? screen_rgb(125, 130, 135) :
        SCREEN_COLOR_WHITE;
    screen_draw_text(view->font, text_x - offset, y - 1, item->title, text_color);
    int image_y = y + (view->row_height - view->icon_size) / 2;
    if (item->image_rgb565) {
        screen_draw_image(12, image_y, view->icon_size, view->icon_size, item->image_rgb565);
    } else if (item->image_placeholder[0]) {
        screen_draw_rect(12, image_y, view->icon_size, view->icon_size,
                         screen_rgb(53, 104, 145));
        int letter_width = screen_text_width(SCREEN_FONT_COMPACT, item->image_placeholder);
        screen_draw_text(SCREEN_FONT_COMPACT, 12 + (view->icon_size - letter_width) / 2,
                         image_y + (view->icon_size - 18) / 2,
                         item->image_placeholder, SCREEN_COLOR_WHITE);
    } else {
        ui_icon_draw(item->icon, 12, image_y, view->icon_size);
    }
    if (item->style == LIST_ITEM_TOGGLE) {
        uint16_t track = item->toggle_on ? screen_rgb(70, 185, 94) :
            screen_rgb(100, 105, 112);
        int switch_x = 188;
        int switch_y = y + (view->row_height - 18) / 2;
        screen_draw_rect(switch_x, switch_y, 40, 18, track);
        int knob_x = item->toggle_on ? switch_x + 23 : switch_x + 3;
        screen_draw_rect(knob_x, switch_y + 3, 14, 12, SCREEN_COLOR_WHITE);
    }
}

void list_view_draw(list_view_t *view, const list_source_t *source, int64_t now_us)
{
    int count = source->count(source->context);
    int rows = (CONTENT_BOTTOM - CONTENT_TOP) / view->row_height;
    if (view->selected >= count) view->selected = count > 0 ? count - 1 : 0;

    /* Warm the next rows. Old indices are overwritten in a fixed small cache. */
    for (int index = view->first_visible - 2;
         index < view->first_visible + rows + 3; ++index) cached_item(view, source, index);

    for (int row = 0; row < rows; ++row) {
        int index = view->first_visible + row;
        const list_item_t *item = cached_item(view, source, index);
        if (item == NULL) continue;
        draw_item(view, item, index, CONTENT_TOP + row * view->row_height, now_us);
    }
    if (count == 0) screen_draw_text(SCREEN_FONT_STANDARD, 20, 135,
                                     "No items", SCREEN_COLOR_WHITE);
}
