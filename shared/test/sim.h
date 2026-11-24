/*
 * Simulated clock, pulse input, CAN controller and NVS for running a node sketch
 * on a PC. Include once, then #include the .ino.
 */
#pragma once
#include <deque>
#include <map>
#include <string>
#include <vector>
#include <Arduino.h>
#include "driver/twai.h"
#include "nvs.h"

uint64_t sim_us;
uint32_t sim_random;
void (*sim_isr)();
float sim_mv[64];
SimSerial Serial;

void loop();

/* ---------------------------- CAN controller ---------------------------- */
struct sent_t
{
    uint64_t t;
    twai_message_t m;
};
static std::deque<twai_message_t> can_txq, can_rxq;
static std::vector<sent_t> can_sent;
static twai_state_t can_state = TWAI_STATE_STOPPED;
static twai_general_config_t can_cfg;
static twai_filter_config_t can_filter;
static uint32_t can_tec, can_recoveries;
static bool can_acked = true; /* someone else is on the bus */
static uint64_t can_free_at, can_recover_at;
static size_t can_txq_max;

esp_err_t twai_driver_install(const twai_general_config_t *g, const twai_timing_config_t *, const twai_filter_config_t *f)
{
    can_cfg = *g;
    can_filter = *f;
    return ESP_OK;
}
esp_err_t twai_start()
{
    can_state = TWAI_STATE_RUNNING;
    can_tec = 0;
    return ESP_OK;
}
esp_err_t twai_initiate_recovery()
{
    if (can_state != TWAI_STATE_BUS_OFF)
        return ESP_FAIL;
    can_state = TWAI_STATE_RECOVERING;
    can_recover_at = sim_us + 3000;
    can_recoveries++;
    return ESP_OK;
}
esp_err_t twai_get_status_info(twai_status_info_t *s)
{
    s->state = can_state;
    s->msgs_to_tx = (uint32_t)can_txq.size();
    s->tx_error_counter = can_tec;
    return ESP_OK;
}
esp_err_t twai_transmit(const twai_message_t *m, uint32_t)
{
    if (can_state != TWAI_STATE_RUNNING || can_txq.size() >= can_cfg.tx_queue_len)
        return ESP_FAIL;
    can_txq.push_back(*m);
    if (can_txq.size() > can_txq_max)
        can_txq_max = can_txq.size();
    return ESP_OK;
}
esp_err_t twai_receive(twai_message_t *m, uint32_t)
{
    if (can_rxq.empty())
        return ESP_FAIL;
    *m = can_rxq.front();
    can_rxq.pop_front();
    return ESP_OK;
}
static void can_step()
{
    if (can_state == TWAI_STATE_RECOVERING && sim_us >= can_recover_at)
        can_state = TWAI_STATE_STOPPED;
    if (can_state != TWAI_STATE_RUNNING || can_txq.empty() || sim_us < can_free_at)
        return;
    can_free_at = sim_us + 270;
    if (!can_acked)
    {
        can_tec = can_tec >= 128 ? 128 : can_tec + 8; /* ACK errors stop at error-passive */
        return;
    }
    sent_t s = {sim_us, can_txq.front()};
    can_sent.push_back(s);
    can_txq.pop_front();
    if (can_tec)
        can_tec--;
}

/* ---------------------------- NVS --------------------------------------- */
static std::map<std::string, std::string> flash;
static bool flash_ok = true;
int nvs_open(const char *, int mode, nvs_handle_t *h)
{
    *h = 1;
    if (!flash_ok)
        return ESP_FAIL;
    return mode == NVS_READONLY && flash.empty() ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
}
int nvs_get_blob(nvs_handle_t, const char *key, void *buf, size_t *len)
{
    if (!flash.count(key))
        return ESP_ERR_NVS_NOT_FOUND;
    const std::string &s = flash[key];
    if (s.size() > *len)
        return ESP_FAIL;
    memcpy(buf, s.data(), s.size());
    *len = s.size();
    return ESP_OK;
}
int nvs_set_blob(nvs_handle_t, const char *key, const void *buf, size_t len)
{
    flash[key] = std::string((const char *)buf, len);
    return ESP_OK;
}
int nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}

/* ---------------------------- test helpers ------------------------------ */
static int g_checks, g_fails;
#define CHECK(c)                                        \
    do                                                  \
    {                                                   \
        g_checks++;                                     \
        if (!(c))                                       \
        {                                               \
            g_fails++;                                  \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
        }                                               \
    } while (0)

/* Run the sketch for a while with the pulse input at pulse_hz. */
static double pulse_hz, pulse_phase;
static void run_ms(uint32_t ms)
{
    const uint64_t end = sim_us + (uint64_t)ms * 1000;
    while (sim_us < end)
    {
        sim_us += 100;
        pulse_phase += pulse_hz * 100e-6;
        if (pulse_phase >= 1.0)
        {
            pulse_phase -= 1.0;
            sim_isr();
        }
        can_step();
        loop();
    }
}

static std::vector<sent_t> with_id(uint32_t id)
{
    std::vector<sent_t> v;
    for (size_t i = 0; i < can_sent.size(); i++)
        if (can_sent[i].m.identifier == id)
            v.push_back(can_sent[i]);
    return v;
}

/* A frame on the bus, through the sketch's hardware filter (mask 1 = don't care). */
static void rx(uint32_t id, const void *d, uint8_t len, bool ext = false)
{
    twai_message_t m = {};
    if ((((uint32_t)id << 21) ^ can_filter.acceptance_code) & ~can_filter.acceptance_mask)
        return;
    m.identifier = id;
    m.extd = ext;
    m.data_length_code = len;
    memcpy(m.data, d, len);
    can_rxq.push_back(m);
}

static std::string console(const std::string &cmd)
{
    Serial.out.clear();
    Serial.in = cmd + "\n";
    run_ms(1);
    return Serial.out;
}
