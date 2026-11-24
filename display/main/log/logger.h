/*
 * logger.h  —  microSD logger (component-05 §9). One directory per session.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOG_CAN_EXT 0x80000000u
#define LOG_CAN_RTR 0x40000000u
#define LOG_CAN_TX 0x20000000u

void logger_start(void);

/* Never block; data is dropped (and counted) if the card can't keep up. */
void logger_can(uint64_t ts_us, uint32_t id_flags, uint8_t dlc, const uint8_t *data);
void logger_ubx(const uint8_t *data, size_t n);
void logger_event(void *ctx, const char *text);

void logger_flush(void);  /* power going away: get everything onto the card */
void logger_close(void);  /* shutdown or safe eject; waits until done */
void logger_open(void);   /* after a safe eject */
void logger_status(bool *sd_ok, bool *logging, uint64_t *free_bytes);
uint32_t logger_dropped(void);
