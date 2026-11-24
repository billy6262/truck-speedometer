/* ui.h  —  LVGL user interface. */
#pragma once
#include <stdint.h>

void ui_start(void);
void ui_brightness(uint8_t percent); /* safe from any task */
