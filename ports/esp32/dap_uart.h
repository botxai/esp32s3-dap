/*
 * dap_uart - 通过 USB CDC 端口桥接目标 UART（见 dap_uart.c）。
 */
#ifndef MICROPY_INCLUDED_ESP32_DAP_UART_H
#define MICROPY_INCLUDED_ESP32_DAP_UART_H

#include <stdbool.h>

// 设置后，MicroPython 不再使用 CDC 接口做 stdio，改由 dap_uart 占用。
extern volatile bool g_dap_uart_active;

#endif // MICROPY_INCLUDED_ESP32_DAP_UART_H
