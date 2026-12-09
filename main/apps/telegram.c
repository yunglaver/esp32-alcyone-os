#include "apps/telegram.h"
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include <time.h>
#include "esp_log.h"
#include "assets/theme_menu.h"
#include "screen.h"
#include "telegram/telegram_avatar.h"
#include "ui/chrome.h"

#define CURSOR_BLINK_US 500000

static int utf8_size(unsigned char value);

static bool entry_state(telegram_state_t state)
{ return state == TELEGRAM_STATE_NEED_PHONE || state == TELEGRAM_STATE_WAITING_FOR_CODE || state == TELEGRAM_STATE_NEED_PASSWORD; }

static int chat_count(void *context)
{ telegram_app_t *app = context; return app->dialogs.count + (app->archive_open ? 0 : 1); }
static bool chat_item(void *context, int index, list_item_t *item)
{
    telegram_app_t *app = context;
    if (index < 0 || index >= chat_count(app)) return false;
    if (!app->archive_open && index == 0) {
        *item = (list_item_t){.icon = UI_ICON_FOLDER, .style = LIST_ITEM_NORMAL};
        snprintf(item->title, sizeof(item->title), "Archive"); return true;
    }
    if (!app->archive_open) --index;
    const telegram_dialog_t *dialog = &app->dialogs.items[index];
    telegram_avatar_request(dialog);
    *item = (list_item_t){.icon = UI_ICON_APP, .style = LIST_ITEM_NORMAL,
                          .image_rgb565 = telegram_avatar_get(dialog)};
    int first_size = utf8_size((unsigned char)dialog->title[0]);
    if (first_size > 0 && first_size < (int)sizeof(item->image_placeholder)) {
        memcpy(item->image_placeholder, dialog->title, first_size);
        item->image_placeholder[first_size] = '\0';
    }
    snprintf(item->title, sizeof(item->title), "%s", dialog->title);
    return true;
}

static void reset_input(telegram_app_t *app, telegram_state_t state, int64_t now_us)
{
    memset(app->text, 0, sizeof(app->text));
    multitap_init(&app->input, app->text, sizeof(app->text));
    if (state == TELEGRAM_STATE_NEED_PHONE) {
        app->text[0] = '+'; app->text[1] = '\0'; app->input.length = 1;
        app->input.case_mode = MULTITAP_CASE_NUMBER;
    } else if (state == TELEGRAM_STATE_WAITING_FOR_CODE) app->input.case_mode = MULTITAP_CASE_NUMBER;
    else app->input.case_mode = MULTITAP_CASE_SENTENCE;
    app->cursor_epoch_us = now_us; app->cursor_phase = 0;
}

void telegram_app_init(telegram_app_t *app)
{
    *app = (telegram_app_t){.shown_state = TELEGRAM_STATE_IDLE};
    multitap_init(&app->input, app->text, sizeof(app->text));
    list_view_init(&app->chats, 38, 32, SCREEN_FONT_COMPACT);
    app->chat_source = (list_source_t){.count = chat_count, .get_item = chat_item, .context = app};
}

void telegram_app_open(telegram_app_t *app, int64_t now_us)
{
    telegram_app_init(app); telegram_key_service_open();
    telegram_status_t status = telegram_key_service_status();
    app->shown_state = status.state; app->shown_revision = status.revision;
    if (entry_state(status.state)) reset_input(app, status.state, now_us);
}

bool telegram_app_handle_input(telegram_app_t *app, input_event_t event, int64_t now_us)
{
    telegram_status_t status = telegram_key_service_status();
    if (app->chat_open) {
        if (event.key == 'Y' && event.type == INPUT_EVENT_PRESSED && app->text[0]) {
            if (telegram_key_service_send_message(app->text)) {
                memset(app->text, 0, sizeof(app->text)); app->input.length = 0;
                app->cursor_epoch_us = now_us;
                return true;
            }
            return false;
        }
        if (event.key == 'N') {
            if (event.type == INPUT_EVENT_PRESSED) { app->back_pressed = true; app->back_held = false; return true; }
            if (event.type == INPUT_EVENT_HELD) {
                app->back_held = true; app->back_pressed = false; app->chat_open = false;
                return telegram_key_service_load_folder(app->archive_open ? 1 : 0);
            }
            if (event.type == INPUT_EVENT_RELEASED && app->back_pressed) {
                app->back_pressed = false;
                bool changed = !app->back_held && multitap_backspace(&app->input);
                app->cursor_epoch_us = now_us;
                return changed;
            }
        }
        bool changed = multitap_handle_event(&app->input, event, now_us);
        if (changed) app->cursor_epoch_us = now_us;
        return changed;
    }
    if (status.state == TELEGRAM_STATE_CHATS_READY && event.type == INPUT_EVENT_PRESSED) {
        if (event.key == 'U' || event.key == 'D')
            return list_view_move(&app->chats, &app->chat_source, event.key == 'U' ? -1 : 1, now_us);
        if (event.key == 'Y') {
            const list_item_t *item = list_view_selected(&app->chats, &app->chat_source);
            if (item && !app->archive_open && app->chats.selected == 0) {
                app->archive_open = true;
                return telegram_key_service_load_folder(1);
            }
            int dialog_index = app->chats.selected - (app->archive_open ? 0 : 1);
            if (item && dialog_index >= 0 && dialog_index < app->dialogs.count) {
                app->active_dialog = app->dialogs.items[dialog_index];
                app->chat_open = telegram_key_service_load_history(&app->active_dialog);
                memset(app->text, 0, sizeof(app->text));
                multitap_init(&app->input, app->text, sizeof(app->text));
                app->cursor_epoch_us = now_us;
                ESP_LOGI("TELEGRAM", "Chat opening id=%" PRId64 " title=%s",
                         app->active_dialog.id, item->title);
            }
            return item != NULL;
        }
    }
    if (!entry_state(status.state)) {
        if (event.key == 'N' && event.type == INPUT_EVENT_PRESSED) {
            if (app->archive_open) { app->archive_open = false; return telegram_key_service_load_folder(0); }
            app->exit_pending = true;
        }
        return app->exit_pending;
    }
    if (event.key == 'Y' && event.type == INPUT_EVENT_PRESSED) {
        bool accepted = status.state == TELEGRAM_STATE_NEED_PHONE ? telegram_key_service_submit_phone(app->text) :
                        status.state == TELEGRAM_STATE_WAITING_FOR_CODE ? telegram_key_service_submit_code(app->text) :
                        telegram_key_service_submit_password(app->text);
        if (accepted) { memset(app->text, 0, sizeof(app->text)); app->input.length = 0; }
        return accepted;
    }
    if (event.key == 'N') {
        if (event.type == INPUT_EVENT_PRESSED) { app->back_pressed = true; app->back_held = false; return true; }
        if (event.type == INPUT_EVENT_HELD) { app->back_held = true; app->exit_pending = true; return true; }
        if (event.type == INPUT_EVENT_RELEASED && app->back_pressed) {
            bool changed = false;
            if (!app->back_held) {
                if (status.state == TELEGRAM_STATE_NEED_PHONE && app->input.length <= 1) changed = false;
                else changed = multitap_backspace(&app->input);
            }
            app->back_pressed = false; app->cursor_epoch_us = now_us; return changed;
        }
    }
    bool changed = multitap_handle_event(&app->input, event, now_us);
    if (changed) app->cursor_epoch_us = now_us;
    return changed;
}

bool telegram_app_tick(telegram_app_t *app, int64_t now_us)
{
    telegram_status_t status = telegram_key_service_status(); bool redraw = false;
    if (status.revision != app->shown_revision) {
        telegram_state_t old = app->shown_state;
        app->shown_revision = status.revision; app->shown_state = status.state; redraw = true;
        if (entry_state(status.state) && status.state != old) reset_input(app, status.state, now_us);
        if (status.state == TELEGRAM_STATE_CHATS_READY && telegram_key_service_dialogs(&app->dialogs)) {
            list_view_init(&app->chats, 38, 32, SCREEN_FONT_COMPACT);
            app->chats.focused_at_us = now_us;
        }
        if (status.state == TELEGRAM_STATE_CHAT_READY)
            (void)telegram_key_service_messages(&app->messages);
    }
    if (entry_state(status.state) || app->chat_open) {
        if (multitap_tick(&app->input, now_us)) redraw = true;
        uint8_t phase = ((now_us - app->cursor_epoch_us) / CURSOR_BLINK_US) & 1;
        if (phase != app->cursor_phase) { app->cursor_phase = phase; redraw = true; }
    }
    uint32_t avatar_revision = telegram_avatar_revision();
    if (avatar_revision != app->avatar_revision) {
        app->avatar_revision = avatar_revision;
        list_view_invalidate(&app->chats);
        redraw = true;
    }
    return redraw;
}

bool telegram_app_take_exit(telegram_app_t *app)
{ if (!app->exit_pending) return false; app->exit_pending = false; telegram_key_service_close(); return true; }

static const char *title_for(telegram_state_t state)
{
    if (state == TELEGRAM_STATE_NEED_PHONE) return "Phone number";
    if (state == TELEGRAM_STATE_WAITING_FOR_CODE) return "Login code";
    if (state == TELEGRAM_STATE_NEED_PASSWORD) return "2FA password";
    if (state == TELEGRAM_STATE_LOADING_CHATS || state == TELEGRAM_STATE_CHATS_READY) return "Chats";
    return "Telegram";
}

static int utf8_size(unsigned char value)
{ return value < 0x80 ? 1 : (value & 0xe0) == 0xc0 ? 2 : (value & 0xf0) == 0xe0 ? 3 : 4; }

static int wrapped_lines(const char *text, int width)
{
    char line[TELEGRAM_MESSAGE_TEXT_LENGTH] = {0}; size_t used = 0; int lines = 1;
    for (size_t at = 0; text[at];) {
        int bytes = utf8_size((unsigned char)text[at]);
        if (used + bytes >= sizeof(line)) { ++lines; used = 0; line[0] = '\0'; }
        memcpy(line + used, text + at, bytes); line[used + bytes] = '\0';
        if (screen_text_width(SCREEN_FONT_COMPACT, line) > width && used) {
            ++lines; used = 0; memcpy(line, text + at, bytes); line[bytes] = '\0';
        } else used += bytes;
        at += bytes;
    }
    return lines;
}

static void draw_wrapped_text(int x, int y, const char *text, int width)
{
    char line[TELEGRAM_MESSAGE_TEXT_LENGTH] = {0}; size_t used = 0;
    for (size_t at = 0; text[at];) {
        int bytes = utf8_size((unsigned char)text[at]);
        memcpy(line + used, text + at, bytes); line[used + bytes] = '\0';
        if (screen_text_width(SCREEN_FONT_COMPACT, line) > width && used) {
            screen_draw_text(SCREEN_FONT_COMPACT, x, y, line, SCREEN_COLOR_WHITE);
            y += 16; used = 0; memcpy(line, text + at, bytes); line[bytes] = '\0';
        } else used += bytes;
        at += bytes;
    }
    if (used) screen_draw_text(SCREEN_FONT_COMPACT, x, y, line, SCREEN_COLOR_WHITE);
}

static void tiny_glyph(int x, int y, char character, uint16_t color)
{
    static const uint8_t glyphs[][5] = {
        {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
        {7,4,7,1,7}, {7,4,7,5,7}, {7,1,2,2,2}, {7,5,7,5,7}, {7,5,7,1,7},
        {0,2,0,2,0}
    };
    int index = character == ':' ? 10 : character >= '0' && character <= '9' ? character - '0' : -1;
    if (index < 0) return;
    for (int row = 0; row < 5; ++row) for (int col = 0; col < 3; ++col)
        if (glyphs[index][row] & (1 << (2 - col))) screen_draw_pixel(x + col, y + row, color);
}

static void draw_message_meta(const telegram_message_t *message, int right, int baseline)
{
    if (!message->date) return;
    time_t stamp = (time_t)message->date;
    struct tm local = {0}; localtime_r(&stamp, &local);
    char meta[6]; snprintf(meta, sizeof(meta), "%02d:%02d", local.tm_hour, local.tm_min);
    uint16_t color = screen_rgb(140, 150, 160);
    int marks = message->outgoing ? (message->delivery == 2 ? 2 : 1) : 0;
    int x = right - 6 - 19 - marks * 4;
    for (int i = 0; meta[i]; ++i) { tiny_glyph(x, baseline, meta[i], color); x += 4; }
    for (int mark = 0; mark < marks; ++mark) {
        screen_draw_pixel(x + mark * 3, baseline + 3, color);
        screen_draw_pixel(x + 1 + mark * 3, baseline + 4, color);
        screen_draw_pixel(x + 2 + mark * 3, baseline + 2, color);
        screen_draw_pixel(x + 3 + mark * 3, baseline + 1, color);
    }
}

static void draw_bubble(int x, int y, int width, int height, uint16_t color, bool outgoing)
{
    /* Per-row insets approximate a quarter circle; unlike overlapping rectangles,
       this leaves no square/stepped corners on the low-resolution LCD. */
    static const uint8_t inset[] = {7, 4, 3, 2, 1, 1, 0, 0};
    const int radius = (int)(sizeof(inset) / sizeof(inset[0]));
    for (int row = 0; row < height; ++row) {
        int curve_row = row < radius ? row : height - 1 - row;
        int side = curve_row >= 0 && curve_row < radius ? inset[curve_row] : 0;
        screen_draw_rect(x + side, y + row, width - 2 * side, 1, color);
    }
    /* Make the sender-facing lower corner a true filled triangular tail. */
    if (outgoing) {
        for (int row = 0; row < 7; ++row)
            screen_draw_rect(x + width - 1 + row, y + height - 9 + row, 1, 2, color);
    } else {
        for (int row = 0; row < 7; ++row)
            screen_draw_rect(x - row, y + height - 9 + row, 1, 2, color);
    }
}

static void draw_chat(telegram_app_t *app)
{
    telegram_avatar_request(&app->active_dialog);
    const uint16_t *avatar = telegram_avatar_get(&app->active_dialog);
    screen_draw_rect(0, 24, 240, 40, screen_rgb(25, 31, 40));
    if (avatar) {
        screen_draw_image(5, 28, TELEGRAM_AVATAR_SIZE, TELEGRAM_AVATAR_SIZE, avatar);
    } else {
        char initial[5] = {0};
        int bytes = utf8_size((unsigned char)app->active_dialog.title[0]);
        if (bytes > 0 && bytes < (int)sizeof(initial)) memcpy(initial, app->active_dialog.title, bytes);
        screen_draw_rect(5, 28, TELEGRAM_AVATAR_SIZE, TELEGRAM_AVATAR_SIZE, screen_rgb(53, 104, 145));
        screen_draw_text(SCREEN_FONT_COMPACT, 15, 34, initial, SCREEN_COLOR_WHITE);
    }
    screen_draw_text(SCREEN_FONT_STANDARD, 43, 34, app->active_dialog.title, SCREEN_COLOR_WHITE);
    int y = 244;
    /* Telegram returns newest first. The newest must rest immediately above input. */
    for (int i = 0; i < app->messages.count && y > 64; ++i) {
        const telegram_message_t *message = &app->messages.items[i];
        int width = 190, text_width = width - 14;
        int height = wrapped_lines(message->text, text_width) * 16 + 24;
        int x = message->outgoing ? 40 : 10;
        if (y - height < 66) break;
        draw_bubble(x, y - height, width, height,
                    message->outgoing ? screen_rgb(35, 110, 92) : screen_rgb(50, 57, 70),
                    message->outgoing);
        draw_wrapped_text(x + 7, y - height + 5, message->text, text_width);
        draw_message_meta(message, x + width, y - 11);
        y -= height + 4;
    }
    screen_blend_rect(5, 250, 230, 35, SCREEN_COLOR_BLACK, 10);
    screen_draw_text(SCREEN_FONT_COMPACT, 12, 258, app->text, SCREEN_COLOR_WHITE);
    if (app->cursor_phase == 0) {
        int x = 12 + screen_text_width(SCREEN_FONT_COMPACT, app->text);
        screen_draw_rect(x, 258, 2, 18, SCREEN_COLOR_WHITE);
    }
}

void telegram_app_draw(telegram_app_t *app, int64_t now_us)
{
    telegram_status_t status = telegram_key_service_status();
    chrome_draw(theme_menu_image, (entry_state(status.state) || app->chat_open) ? "Send" : "", "Back");
    if (status.state != TELEGRAM_STATE_CHATS_READY && !app->chat_open)
        screen_draw_text(SCREEN_FONT_MENU, 14, 39, title_for(status.state), SCREEN_COLOR_WHITE);
    if (entry_state(status.state)) {
        screen_blend_rect(10, 82, 220, 48, SCREEN_COLOR_WHITE, 4);
        /* Temporarily show the 2FA entry verbatim while its multitap input is tested. */
        char display[128];
        snprintf(display, sizeof(display), "%s", app->text);
        screen_draw_text(SCREEN_FONT_STANDARD, 18, 92, display, SCREEN_COLOR_WHITE);
        if (app->cursor_phase == 0) {
            int x = 18 + screen_text_width(SCREEN_FONT_STANDARD, display);
            screen_draw_rect(x, 94, 2, 24, SCREEN_COLOR_WHITE);
        }
        screen_draw_text(SCREEN_FONT_COMPACT, 14, 150,
                         status.state == TELEGRAM_STATE_NEED_PHONE ? "Country code and number" :
                         status.state == TELEGRAM_STATE_WAITING_FOR_CODE ? "Code sent by Telegram" :
                         "Password is never saved", SCREEN_COLOR_WHITE);
        screen_draw_text(SCREEN_FONT_COMPACT, 14, 226, "Hold Back to exit", SCREEN_COLOR_WHITE);
    } else if (app->chat_open && status.state == TELEGRAM_STATE_CHAT_READY) {
        draw_chat(app);
    } else if (status.state == TELEGRAM_STATE_CHATS_READY) {
        list_view_draw(&app->chats, &app->chat_source, now_us);
    } else {
        const char *message = status.detail[0] ? status.detail :
                              status.state == TELEGRAM_STATE_AUTHORIZED ? "Telegram authorized" : "Ready";
        screen_draw_text(SCREEN_FONT_STANDARD, 14, 90, message, SCREEN_COLOR_WHITE);
        if (status.state == TELEGRAM_STATE_WAITING_FOR_WIFI)
            screen_draw_text(SCREEN_FONT_COMPACT, 14, 132, "Enable WiFi in Settings", SCREEN_COLOR_WHITE);
    }
    screen_present(); (void)now_us;
}
