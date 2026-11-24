/*
 * STUB: WiFi log offload (component-05 §9), planned.
 *
 * Needs esp_wifi_remote + esp_hosted (the radio is the board's ESP32-C6, which
 * needs its own firmware), WiFi credentials under Settings → Network, and an
 * esp_http_server file browser for the SD card.
 */
#include "offload.h"

#include "esp_log.h"

void offload_start(void) { ESP_LOGI("offload", "not implemented yet"); }

bool offload_available(void) { return false; }
