#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    INPUT_EVENT_NONE,
    INPUT_EVENT_PRESSED,
    INPUT_EVENT_RELEASED,
    INPUT_EVENT_HELD,
} input_event_type_t;

typedef struct {
    input_event_type_t type;
    char key;
} input_event_t;

typedef struct {
    char active_key;
    int64_t pressed_at_us;
    bool hold_reported;
} input_state_t;

void input_init(input_state_t *state);
input_event_t input_poll(input_state_t *state);

