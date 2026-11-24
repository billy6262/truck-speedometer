/*
 * board.h  —  pins of the Waveshare ESP32-P4-WIFI6-Touch-LCD-3.4C.
 * ----------------------------------------------------------------------------
 * Panel, touch, SD and audio come from Waveshare's BSP component. The pins here
 * are on the 40-pin header J8 and were picked from a third-party reading of the
 * schematic, avoiding GPIO 2-5 (JTAG), 14-19 and 54 (WiFi) and 34-38 (strapping,
 * BOOT, UART0).
 *
 * *** NOT VERIFIED ON HARDWARE. *** The header is NOT Raspberry Pi compatible
 * (pin 4 is a GPIO, not 5 V) and which pins are 5 V / 3V3 / GND is not known:
 * measure with a meter before connecting anything.
 *
 * Set a pin to GPIO_NUM_NC to leave that function out.
 * ----------------------------------------------------------------------------
 */
#pragma once
#include "driver/gpio.h"

#define PIN_CAN_TX GPIO_NUM_20    /* J8 pin 29 */
#define PIN_CAN_RX GPIO_NUM_21    /* J8 pin 31 */
#define PIN_GPS_TX GPIO_NUM_22    /* J8 pin 32, to the GPS RX */
#define PIN_GPS_RX GPIO_NUM_28    /* J8 pin 27, from the GPS TX */
#define PIN_GPS_RST GPIO_NUM_29   /* J8 pin 35, active low */
#define PIN_GPS_PPS GPIO_NUM_30   /* J8 pin 4; reserved, not used yet */
#define PIN_HIGH_BEAM GPIO_NUM_31 /* J8 pin 8, high = on */
#define PIN_ACC GPIO_NUM_32       /* J8 pin 11, high = on */
#define PIN_IGN GPIO_NUM_46       /* J8 pin 6, high = on */
#define PIN_BATT GPIO_NUM_49      /* J8 pin 18 = ADC2 channel 0 */
#define PIN_PWR_HOLD GPIO_NUM_47  /* J8 pin 5, high = stay on (external pull-down) */
#define PIN_LIGHT_SDA GPIO_NUM_48 /* J8 pin 9 */
#define PIN_LIGHT_SCL GPIO_NUM_50 /* J8 pin 19 */
#define PIN_HL_OUT GPIO_NUM_51    /* J8 pin 13, high = lights on (external pull-down) */

/* Battery divider (1 k + 33 k) : 10 k */
#define BATT_DIVIDER 4.4f
#define BATT_LOW_V 9.0f
#define BATT_OK_V 10.0f
