/* Fake ESP-IDF CAN driver: only what node_svc.h uses. Implemented in sim.h. */
#pragma once
#include <stdint.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
typedef int gpio_num_t;

enum twai_state_t
{
    TWAI_STATE_STOPPED,
    TWAI_STATE_RUNNING,
    TWAI_STATE_BUS_OFF,
    TWAI_STATE_RECOVERING
};
enum
{
    TWAI_MODE_NORMAL
};

struct twai_general_config_t
{
    gpio_num_t tx, rx;
    uint32_t tx_queue_len, rx_queue_len;
};
struct twai_timing_config_t
{
    int tseg_1;
};
struct twai_filter_config_t
{
    uint32_t acceptance_code, acceptance_mask;
    bool single_filter;
};
struct twai_message_t
{
    uint32_t extd : 1, rtr : 1;
    uint32_t identifier;
    uint8_t data_length_code;
    uint8_t data[8];
};
struct twai_status_info_t
{
    twai_state_t state;
    uint32_t msgs_to_tx, tx_error_counter;
};

#define TWAI_GENERAL_CONFIG_DEFAULT(tx, rx, mode) {tx, rx, 5, 5}
#define TWAI_TIMING_CONFIG_500KBITS() {15}

esp_err_t twai_driver_install(const twai_general_config_t *, const twai_timing_config_t *, const twai_filter_config_t *);
esp_err_t twai_start();
esp_err_t twai_initiate_recovery();
esp_err_t twai_get_status_info(twai_status_info_t *);
esp_err_t twai_transmit(const twai_message_t *, uint32_t);
esp_err_t twai_receive(twai_message_t *, uint32_t);
