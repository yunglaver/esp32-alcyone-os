#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "keypad_matrix.h"
#include "screen.h"
#include "system/app_manager.h"
#include "system/input.h"

/*
 * These objects live for the lifetime of the OS. Keeping them in static
 * storage avoids placing the list caches on the FreeRTOS main-task stack.
 */
static input_state_t s_input;
static app_manager_t s_apps;

void app_main(void)
{
    keypad_matrix_init();
    screen_init();

    input_init(&s_input);
    app_manager_init(&s_apps);

    while (true) {
        app_manager_handle_input(&s_apps, input_poll(&s_input));
        app_manager_tick(&s_apps);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
