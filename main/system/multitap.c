#include "system/multitap.h"

#include <ctype.h>
#include <string.h>

/* Nokia-style pause before a letter on the same key becomes final. */
#define MULTITAP_TIMEOUT_US 1500000

static const char *s_key_characters[10] = {
    " ",
    ".,?!'\"1-()@/:_",
    "abc2",
    "def3",
    "ghi4",
    "jkl5",
    "mno6",
    "pqrs7",
    "tuv8",
    "wxyz9",
};

static const char s_special_characters[] =
    ".,?!'\"-()@/:_;+&%$#=[]{}<>\\|~^`";

static bool append_character(multitap_t *input, char character)
{
    if (input->length + 1 >= input->capacity) return false;
    input->text[input->length++] = character;
    input->text[input->length] = '\0';
    return true;
}

static void commit_pending(multitap_t *input)
{
    input->active_key = 0;
    input->tap_index = 0;
    input->deadline_us = 0;
}

static bool at_sentence_start(const multitap_t *input, size_t length)
{
    if (length == 0) return true;
    for (size_t index = length; index > 0; --index) {
        char character = input->text[index - 1];
        if (character == ' ' || character == '\n' || character == '\t') {
            if (character == '\n') return true;
            continue;
        }
        return character == '.' || character == '!' || character == '?';
    }
    return true;
}

static char apply_case(const multitap_t *input, char character, size_t prior_length)
{
    if (!isalpha((unsigned char)character)) return character;
    if (input->case_mode == MULTITAP_CASE_UPPER ||
        (input->case_mode == MULTITAP_CASE_SENTENCE &&
         at_sentence_start(input, prior_length)))
        return (char)toupper((unsigned char)character);
    return (char)tolower((unsigned char)character);
}

static bool press_number_key(multitap_t *input, char key, int64_t now_us)
{
    int number = key - '0';
    input->last_pressed_key = key;

    if (input->case_mode == MULTITAP_CASE_NUMBER) {
        commit_pending(input);
        input->last_pressed_position = input->length;
        return append_character(input, key);
    }

    if (key == '0') {
        commit_pending(input);
        input->last_pressed_position = input->length;
        return append_character(input, ' ');
    }

    const char *characters = s_key_characters[number];
    size_t count = strlen(characters);
    if (input->active_key == key && now_us < input->deadline_us && input->length > 0) {
        input->tap_index = (input->tap_index + 1) % count;
        char candidate = characters[input->tap_index];
        input->text[input->length - 1] = apply_case(input, candidate,
                                                     input->length - 1);
        input->deadline_us = now_us + MULTITAP_TIMEOUT_US;
        input->last_pressed_position = input->length - 1;
        return true;
    }

    commit_pending(input);
    input->tap_index = 0;
    char candidate = apply_case(input, characters[0], input->length);
    if (!append_character(input, candidate)) return false;
    input->active_key = key;
    input->deadline_us = now_us + MULTITAP_TIMEOUT_US;
    input->last_pressed_position = input->length - 1;
    return true;
}

static bool hold_number_key(multitap_t *input, char key)
{
    if (input->last_pressed_key != key || input->length == 0 ||
        input->last_pressed_position != input->length - 1) return false;
    input->text[input->length - 1] = key;
    commit_pending(input);
    return true;
}

static void cycle_case(multitap_t *input)
{
    commit_pending(input);
    if (input->case_mode == MULTITAP_CASE_NUMBER) {
        input->case_mode = input->previous_case_mode;
    } else if (input->case_mode == MULTITAP_CASE_SENTENCE) {
        input->case_mode = MULTITAP_CASE_LOWER;
    } else if (input->case_mode == MULTITAP_CASE_LOWER) {
        input->case_mode = MULTITAP_CASE_UPPER;
    } else {
        input->case_mode = MULTITAP_CASE_SENTENCE;
    }
}

static void toggle_number_mode(multitap_t *input)
{
    commit_pending(input);
    if (input->case_mode == MULTITAP_CASE_NUMBER) {
        input->case_mode = input->previous_case_mode;
    } else {
        input->previous_case_mode = input->case_mode;
        input->case_mode = MULTITAP_CASE_NUMBER;
    }
}

void multitap_init(multitap_t *input, char *text, size_t capacity)
{
    *input = (multitap_t){
        .text = text,
        .capacity = capacity,
        .case_mode = MULTITAP_CASE_SENTENCE,
        .previous_case_mode = MULTITAP_CASE_SENTENCE,
    };
    if (capacity > 0) text[0] = '\0';
}

bool multitap_handle_event(multitap_t *input, input_event_t event, int64_t now_us)
{
    if (event.type == INPUT_EVENT_NONE) return false;

    if (input->symbols_open) {
        int count = sizeof(s_special_characters) - 1;
        if (event.type != INPUT_EVENT_PRESSED) return true;
        if (event.key == 'U') input->symbol_index = (input->symbol_index + count - 1) % count;
        else if (event.key == 'D' || event.key == '*')
            input->symbol_index = (input->symbol_index + 1) % count;
        else if (event.key == 'Y') {
            append_character(input, s_special_characters[input->symbol_index]);
            input->symbols_open = false;
        } else if (event.key == 'N') input->symbols_open = false;
        return true;
    }

    if (event.key >= '0' && event.key <= '9') {
        if (event.type == INPUT_EVENT_PRESSED)
            return press_number_key(input, event.key, now_us);
        if (event.type == INPUT_EVENT_HELD)
            return hold_number_key(input, event.key);
        return false;
    }

    if (event.key == '#') {
        if (event.type == INPUT_EVENT_PRESSED) {
            input->hash_pressed = true;
            input->hash_held = false;
            return true;
        }
        if (event.type == INPUT_EVENT_HELD) {
            input->hash_held = true;
            toggle_number_mode(input);
            return true;
        }
        if (event.type == INPUT_EVENT_RELEASED && input->hash_pressed) {
            if (!input->hash_held) cycle_case(input);
            input->hash_pressed = false;
            return true;
        }
    }

    if (event.key == '*' && event.type == INPUT_EVENT_PRESSED) {
        commit_pending(input);
        input->symbols_open = true;
        input->symbol_index = 0;
        return true;
    }
    return false;
}

bool multitap_tick(multitap_t *input, int64_t now_us)
{
    if (input->active_key == 0 || now_us < input->deadline_us) return false;
    commit_pending(input);
    return true;
}

bool multitap_insert_newline(multitap_t *input)
{
    commit_pending(input);
    return append_character(input, '\n');
}

bool multitap_backspace(multitap_t *input)
{
    if (input->length == 0) return false;
    commit_pending(input);
    input->length--;
    input->text[input->length] = '\0';
    return true;
}

const char *multitap_text(const multitap_t *input) { return input->text; }
size_t multitap_length(const multitap_t *input) { return input->length; }
multitap_case_t multitap_case_mode(const multitap_t *input) { return input->case_mode; }
bool multitap_has_pending_character(const multitap_t *input) { return input->active_key != 0; }
bool multitap_symbols_open(const multitap_t *input) { return input->symbols_open; }
char multitap_selected_symbol(const multitap_t *input)
{
    return s_special_characters[input->symbol_index];
}

const char *multitap_case_label(const multitap_t *input)
{
    switch (input->case_mode) {
        case MULTITAP_CASE_LOWER: return "abc";
        case MULTITAP_CASE_UPPER: return "ABC";
        case MULTITAP_CASE_NUMBER: return "123";
        case MULTITAP_CASE_SENTENCE:
        default: return "Abc";
    }
}
