#include "system/input.h"

#include "esp_timer.h"
#include "keypad_matrix.h"

#define INPUT_HOLD_TIME_US 1500000

void input_init(input_state_t *state)
{
    state->active_key = 0;
    state->pressed_at_us = 0;
    state->hold_reported = false;
}

input_event_t input_poll(input_state_t *state)
{
    const char key = keypad_matrix_read();
    const int64_t now_us = esp_timer_get_time();

    if (key != state->active_key) {
        const char previous_key = state->active_key;
        state->active_key = key;
        state->hold_reported = false;

        if (key != 0) {
            state->pressed_at_us = now_us;
            return (input_event_t){.type = INPUT_EVENT_PRESSED, .key = key};
        }

        return (input_event_t){.type = INPUT_EVENT_RELEASED, .key = previous_key};
    }

    if (key != 0 && !state->hold_reported &&
        now_us - state->pressed_at_us >= INPUT_HOLD_TIME_US) {
        state->hold_reported = true;
        return (input_event_t){.type = INPUT_EVENT_HELD, .key = key};
    }

    return (input_event_t){.type = INPUT_EVENT_NONE, .key = 0};
}

