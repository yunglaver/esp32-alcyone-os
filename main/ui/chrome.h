#pragma once

#include <stdint.h>

void chrome_draw(const uint16_t *background,
                 const char *left_action, const char *right_action);
void chrome_tick(void);
