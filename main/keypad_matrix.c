#include "keypad_matrix.h"

#include "driver/gpio.h"
#include "esp_rom_sys.h"

static const gpio_num_t rows[4] = {
    GPIO_NUM_18,
    GPIO_NUM_17,
    GPIO_NUM_16,
    GPIO_NUM_15,
};

static const gpio_num_t columns[4] = {
    GPIO_NUM_7,
    GPIO_NUM_6,
    GPIO_NUM_5,
    GPIO_NUM_4,
};

static const char keys[4][4] = {
    {'1', '2', '3', 'U'},
    {'4', '5', '6', 'D'},
    {'7', '8', '9', 'Y'},
    {'*', '0', '#', 'N'},
};

void keypad_matrix_init(void)
{
    for (int row = 0; row < 4; ++row) {
        gpio_set_direction(rows[row], GPIO_MODE_OUTPUT);
        gpio_set_level(rows[row], 1);
    }

    for (int column = 0; column < 4; ++column) {
        gpio_set_direction(columns[column], GPIO_MODE_INPUT);
        gpio_set_pull_mode(columns[column], GPIO_PULLUP_ONLY);
    }
}

char keypad_matrix_read(void)
{
    for (int row = 0; row < 4; ++row) {
        for (int index = 0; index < 4; ++index) {
            gpio_set_level(rows[index], 1);
        }

        gpio_set_level(rows[row], 0);
        esp_rom_delay_us(10);

        for (int column = 0; column < 4; ++column) {
            if (gpio_get_level(columns[column]) == 0) {
                gpio_set_level(rows[row], 1);
                return keys[row][column];
            }
        }

        gpio_set_level(rows[row], 1);
    }

    return 0;
}
