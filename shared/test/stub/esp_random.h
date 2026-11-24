#pragma once
#include <stdint.h>

extern uint32_t sim_random;
inline uint32_t esp_random() { return sim_random; }
