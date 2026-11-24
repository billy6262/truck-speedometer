#pragma once
#include <stdint.h>
#include <string.h>

inline int esp_efuse_mac_get_default(uint8_t *m)
{
    static const uint8_t mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    memcpy(m, mac, 6);
    return 0;
}
