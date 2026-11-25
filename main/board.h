#pragma once
/* Pin map for an ESP32-S3 devkit + two RS485 transceivers.
 * DE and /RE of each transceiver are tied together and driven by the UART's RTS pin
 * (hardware half-duplex), so the receiver is off while the bridge transmits.
 * ESP32-C3 only has UART0/UART1: use UART0 for one bus and move the console to USB-JTAG. */
#include "driver/uart.h"

/* Bus 1: faces the pool controller (master) */
#define BR_M_UART   UART_NUM_1
#define BR_M_TX     17
#define BR_M_RX     18
#define BR_M_DE     8

/* Bus 2: faces the VSP */
#define BR_V_UART   UART_NUM_2
#define BR_V_TX     15
#define BR_V_RX     16
#define BR_V_DE     7
