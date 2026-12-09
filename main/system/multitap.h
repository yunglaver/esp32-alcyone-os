#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "system/input.h"

typedef enum {
    MULTITAP_CASE_SENTENCE,
    MULTITAP_CASE_LOWER,
    MULTITAP_CASE_UPPER,
    MULTITAP_CASE_NUMBER,
} multitap_case_t;

typedef struct {
    char *text;
    size_t capacity;
    size_t length;
    char active_key;
    uint8_t tap_index;
    int64_t deadline_us;
    multitap_case_t case_mode;
    multitap_case_t previous_case_mode;
    bool hash_pressed;
    bool hash_held;
    bool symbols_open;
    int symbol_index;
    char last_pressed_key;
    size_t last_pressed_position;
} multitap_t;

void multitap_init(multitap_t *input, char *text, size_t capacity);
bool multitap_handle_event(multitap_t *input, input_event_t event, int64_t now_us);
bool multitap_tick(multitap_t *input, int64_t now_us);
bool multitap_insert_newline(multitap_t *input);
bool multitap_backspace(multitap_t *input);

const char *multitap_text(const multitap_t *input);
size_t multitap_length(const multitap_t *input);
multitap_case_t multitap_case_mode(const multitap_t *input);
const char *multitap_case_label(const multitap_t *input);
bool multitap_has_pending_character(const multitap_t *input);
bool multitap_symbols_open(const multitap_t *input);
char multitap_selected_symbol(const multitap_t *input);
