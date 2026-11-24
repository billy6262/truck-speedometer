/* alarm.h  —  tone output through the board's ES8311 codec. */
#pragma once
#include <stdint.h>

void alarm_start(void);
void alarm_set(uint16_t hz, uint8_t volume); /* 0 Hz = silent */
