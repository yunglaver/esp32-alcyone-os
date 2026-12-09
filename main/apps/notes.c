#include "apps/notes.h"

#include <string.h>

#include "assets/theme_menu.h"
#include "screen.h"
#include "ui/chrome.h"

#define TEXT_LEFT 12
#define TEXT_RIGHT 228
#define TEXT_TOP 29
#define TEXT_LINE_HEIGHT 29
#define TEXT_VISIBLE_LINES 9
#define CURSOR_BLINK_US 500000

static void restart_cursor_blink(notes_app_t *notes, int64_t now_us)
{
    notes->cursor_epoch_us = now_us;
    notes->cursor_phase = 0;
}

typedef struct {
    int cursor_x;
    int cursor_line;
    int last_x;
    int last_line;
    int last_width;
    int total_lines;
} text_layout_t;

static int character_width(char character)
{
    char text[2] = {character, '\0'};
    return screen_text_width(SCREEN_FONT_STANDARD, text);
}

static text_layout_t measure_text(const char *text)
{
    text_layout_t layout = {
        .cursor_x = TEXT_LEFT,
        .last_x = TEXT_LEFT,
        .last_line = -1,
        .total_lines = 1,
    };

    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor == '\n') {
            layout.cursor_line++;
            layout.cursor_x = TEXT_LEFT;
            layout.total_lines = layout.cursor_line + 1;
            continue;
        }
        int width = character_width(*cursor);
        if (layout.cursor_x + width > TEXT_RIGHT) {
            layout.cursor_line++;
            layout.cursor_x = TEXT_LEFT;
            layout.total_lines = layout.cursor_line + 1;
        }
        layout.last_x = layout.cursor_x;
        layout.last_line = layout.cursor_line;
        layout.last_width = width;
        layout.cursor_x += width;
    }
    return layout;
}

static void draw_text_content(const notes_app_t *notes, int64_t now_us)
{
    const char *text = multitap_text(&notes->input);
    text_layout_t layout = measure_text(text);
    int first_line = layout.total_lines > TEXT_VISIBLE_LINES ?
        layout.total_lines - TEXT_VISIBLE_LINES : 0;
    int x = TEXT_LEFT;
    int line = 0;

    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor == '\n') {
            line++;
            x = TEXT_LEFT;
            continue;
        }
        int width = character_width(*cursor);
        if (x + width > TEXT_RIGHT) {
            line++;
            x = TEXT_LEFT;
        }
        if (line >= first_line) {
            char character[2] = {*cursor, '\0'};
            screen_draw_text(SCREEN_FONT_STANDARD, x,
                             TEXT_TOP + (line - first_line) * TEXT_LINE_HEIGHT,
                             character, SCREEN_COLOR_WHITE);
        }
        x += width;
    }

    if (multitap_has_pending_character(&notes->input) && layout.last_line >= first_line) {
        int y = TEXT_TOP + (layout.last_line - first_line) * TEXT_LINE_HEIGHT + 25;
        screen_draw_rect(layout.last_x, y, layout.last_width, 2, SCREEN_COLOR_WHITE);
    }

    if ((((now_us - notes->cursor_epoch_us) / CURSOR_BLINK_US) & 1) == 0 &&
        layout.cursor_line >= first_line) {
        int y = TEXT_TOP + (layout.cursor_line - first_line) * TEXT_LINE_HEIGHT + 3;
        /* Dark edge keeps the caret visible on both light and dark wallpapers. */
        screen_draw_rect(layout.cursor_x, y, 4, 23, SCREEN_COLOR_BLACK);
        screen_draw_rect(layout.cursor_x + 1, y, 2, 22, SCREEN_COLOR_WHITE);
    }
}

static void draw_symbol_picker(const notes_app_t *notes)
{
    screen_blend_rect(18, 70, 204, 174, SCREEN_COLOR_BLACK, 13);
    screen_draw_rect(18, 70, 204, 2, SCREEN_COLOR_WHITE);
    screen_draw_rect(18, 242, 204, 2, SCREEN_COLOR_WHITE);
    screen_draw_rect(18, 70, 2, 174, SCREEN_COLOR_WHITE);
    screen_draw_rect(220, 70, 2, 174, SCREEN_COLOR_WHITE);
    screen_draw_text(SCREEN_FONT_COMPACT, 36, 82,
                     "Special character", SCREEN_COLOR_WHITE);
    char selected[2] = {multitap_selected_symbol(&notes->input), '\0'};
    int width = screen_text_width(SCREEN_FONT_MENU, selected);
    screen_draw_text(SCREEN_FONT_MENU, (SCREEN_WIDTH - width) / 2, 132,
                     selected, SCREEN_COLOR_WHITE);
    screen_draw_text(SCREEN_FONT_COMPACT, 44, 194,
                     "U/D choose", SCREEN_COLOR_WHITE);
}

void notes_app_init(notes_app_t *notes)
{
    *notes = (notes_app_t){0};
    multitap_init(&notes->input, notes->text, sizeof(notes->text));
}

void notes_app_open(notes_app_t *notes, int64_t now_us)
{
    notes_app_init(notes);
    restart_cursor_blink(notes, now_us);
}

bool notes_app_handle_input(notes_app_t *notes, input_event_t event, int64_t now_us)
{
    if (multitap_symbols_open(&notes->input)) {
        bool changed = multitap_handle_event(&notes->input, event, now_us);
        if (changed) restart_cursor_blink(notes, now_us);
        return changed;
    }

    if (event.key == 'N') {
        if (event.type == INPUT_EVENT_PRESSED) {
            notes->back_key_pressed = true;
            notes->back_key_held = false;
            restart_cursor_blink(notes, now_us);
            return true;
        }
        if (event.type == INPUT_EVENT_HELD) {
            notes->back_key_held = true;
            notes->exit_pending = true;
            return true;
        }
        if (event.type == INPUT_EVENT_RELEASED && notes->back_key_pressed) {
            bool changed = false;
            if (!notes->back_key_held) changed = multitap_backspace(&notes->input);
            notes->back_key_pressed = false;
            if (changed) restart_cursor_blink(notes, now_us);
            return changed;
        }
    }

    bool changed;
    if (event.key == 'Y' && event.type == INPUT_EVENT_PRESSED)
        changed = multitap_insert_newline(&notes->input);
    else changed = multitap_handle_event(&notes->input, event, now_us);
    if (changed) restart_cursor_blink(notes, now_us);
    return changed;
}

bool notes_app_tick(notes_app_t *notes, int64_t now_us)
{
    bool needs_redraw = multitap_tick(&notes->input, now_us);
    if (needs_redraw) restart_cursor_blink(notes, now_us);

    uint8_t phase = (uint8_t)(((now_us - notes->cursor_epoch_us) /
                               CURSOR_BLINK_US) & 1);
    if (phase != notes->cursor_phase) {
        notes->cursor_phase = phase;
        needs_redraw = true;
    }
    return needs_redraw;
}

bool notes_app_take_exit(notes_app_t *notes)
{
    if (!notes->exit_pending) return false;
    notes->exit_pending = false;
    return true;
}

void notes_app_draw(notes_app_t *notes, int64_t now_us)
{
    bool symbols = multitap_symbols_open(&notes->input);
    chrome_draw(theme_menu_image, symbols ? "Insert" : multitap_case_label(&notes->input),
                symbols ? "Cancel" : "Clear");
    draw_text_content(notes, now_us);
    if (symbols) draw_symbol_picker(notes);
    screen_present();
}
