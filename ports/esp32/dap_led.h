/*
 * CMSIS-DAP 探针的状态灯。
 *
 * 通过 ESP32 RMT 外设驱动一个 WS2812（GRB，800 kHz），因此可在 DAP 回调中
 * 更新。除非板级定义了 MICROPY_HW_DAP_LED_PIN，否则所有函数都是空操作。
 */
#ifndef MICROPY_INCLUDED_ESP32_DAP_LED_H
#define MICROPY_INCLUDED_ESP32_DAP_LED_H

#include <stdint.h>

#include "py/mpconfig.h"

#ifndef MICROPY_HW_DAP_LED_BRIGHTNESS
#define MICROPY_HW_DAP_LED_BRIGHTNESS   (32)
#endif

#if defined(MICROPY_HW_DAP_LED_PIN)

void dap_led_rgb(uint8_t r, uint8_t g, uint8_t b);
void dap_led_connected(int on);
void dap_led_running(int on);

#else

static inline void dap_led_rgb(uint8_t r, uint8_t g, uint8_t b) {
    (void)r; (void)g; (void)b;
}
static inline void dap_led_connected(int on) {
    (void)on;
}
static inline void dap_led_running(int on) {
    (void)on;
}

#endif // MICROPY_HW_DAP_LED_PIN

#endif // MICROPY_INCLUDED_ESP32_DAP_LED_H
