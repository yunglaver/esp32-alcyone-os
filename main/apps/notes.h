#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "system/input.h"
#include "system/multitap.h"

#define NOTES_TEXT_CAPACITY 512

typedef struct {
    char text[NOTES_TEXT_CAPACITY];
    multitap_t input;
    bool back_key_pressed;
    bool back_key_held;
    bool exit_pending;
    int64_t cursor_epoch_us;
    uint8_t cursor_phase;
} notes_app_t;

void notes_app_init(notes_app_t *notes);
void notes_app_open(notes_app_t *notes, int64_t now_us);
bool notes_app_handle_input(notes_app_t *notes, input_event_t event, int64_t now_us);
bool notes_app_tick(notes_app_t *notes, int64_t now_us);
bool notes_app_take_exit(notes_app_t *notes);
void notes_app_draw(notes_app_t *notes, int64_t now_us);
