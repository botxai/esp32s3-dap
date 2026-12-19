/*
 * SPDX-FileCopyrightText: 2020-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <driver/gpio.h>
#include <driver/dedic_gpio.h>
#include <hal/dedic_gpio_cpu_ll.h>
#include "hal/gpio_ll.h"
#include "compiler.h"

/* Runtime-configurable debug pins (set by the MicroPython dap module). */
extern int g_dap_swclk_pin;
extern int g_dap_swdio_pin;
/* Optional target nRESET pin, -1 when not connected.  Driven as an open-drain
   output with pull-up: 0 asserts reset, 1 releases it (high-Z). */
extern int g_dap_reset_pin;

/* Debug pins - JTAG */
#define GPIO_TDI        0
#define GPIO_TDO        0
#define GPIO_TCK        g_dap_swclk_pin
#define GPIO_TMS        g_dap_swdio_pin

/* Debug pins - SWD */
#define GPIO_SWCLK      g_dap_swclk_pin
#define GPIO_SWDIO      g_dap_swdio_pin

/* GPIO bundle mask values for high-speed operations */
/* SWD io pin mask values */
#define GPIO_SWDIO_MASK         0x01    /* bundle_io_gpios[0] */ /* input/output */
#define GPIO_SWDIO_MAX_MASK     0x02    /* will be used as io array size */

/* SWD out pin mask values */
#define GPIO_SWCLK_MASK         0x01    /* bundle_out_gpios[0] */
#define GPIO_SWD_BLINK_MASK     0x02    /* bundle_out_gpios[1] */
#define GPIO_SWD_OUT_MAX_MASK   0x04    /* will be used as out array size */
#define GPIO_SWDIO_OUT_MASK     0x04    /* will not be in the out array, but it should follow the previous pin mask */

/* JTAG out pin mask values */
#define GPIO_TCK_MASK           0x01
#define GPIO_TDI_MASK           0x02
#define GPIO_TMS_MASK           0x04
#define GPIO_TMS_TDI_MASK       0x06

/* JTAG input pin mask values */
#define GPIO_TDO_MASK           0x01

/* Debug pins - JTAG */
#define GPIO_TDI        0
#define GPIO_TDO        0
#define GPIO_TCK        g_dap_swclk_pin
#define GPIO_TMS        g_dap_swdio_pin

/* Debug pins - SWD */
#define GPIO_SWCLK      g_dap_swclk_pin
#define GPIO_SWDIO      g_dap_swdio_pin

/* GPIO bundle mask values for high-speed operations */
/* SWD io pin mask values */
#define GPIO_SWDIO_MASK         0x01    /* bundle_io_gpios[0] */ /* input/output */
#define GPIO_SWDIO_MAX_MASK     0x02    /* will be used as io array size */

/* SWD out pin mask values */
#define GPIO_SWCLK_MASK         0x01    /* bundle_out_gpios[0] */
#define GPIO_SWD_BLINK_MASK     0x02    /* bundle_out_gpios[1] */
#define GPIO_SWD_OUT_MAX_MASK   0x04    /* will be used as out array size */
#define GPIO_SWDIO_OUT_MASK     0x04    /* will not be in the out array, but it should follow the previous pin mask */

/* JTAG out pin mask values */
#define GPIO_TCK_MASK           0x01
#define GPIO_TDI_MASK           0x02
#define GPIO_TMS_MASK           0x04
#define GPIO_TMS_TDI_MASK       0x06

/* JTAG input pin mask values */
#define GPIO_TDO_MASK           0x01

extern dedic_gpio_bundle_handle_t dedic_gpio_out_bundle;
extern dedic_gpio_bundle_handle_t dedic_gpio_io_bundle;
extern gpio_dev_t *const dedic_gpio_dev;
extern uint32_t dedic_gpio_conf;

/**
 * @brief Initialize debug GPIO pins for JTAG mode
 */
void debug_probe_init_jtag_pins(void);

/**
 * @brief Initialize debug GPIO pins for SWD mode
 */
void debug_probe_init_swd_pins(void);

/**
 * @brief Release the SWD dedicated-GPIO bundles so the pins can be re-assigned
 *
 * Unlike debug_probe_reset_pins(), this only touches the pins that are
 * currently configured as SWD (GPIO_SWDIO/GPIO_SWCLK) and never the JTAG
 * placeholders (GPIO_TDI/GPIO_TDO are 0 in this SWD-only build, so resetting
 * them would clobber GPIO0, the BOOT strapping pin).
 *
 * The next debug_probe_init_swd_pins() call rebuilds the bundles using the
 * current g_dap_swdio_pin/g_dap_swclk_pin values.
 */
void debug_probe_deinit_swd_pins(void);

/**
 * @brief (Re)configure the optional nRESET pin
 *
 * No-op when g_dap_reset_pin is -1.  If the pin moved, the previous one is
 * released first.  The pin is configured as open-drain input/output with a
 * pull-up and left in the released state.
 */
void debug_probe_init_nreset_pin(void);

/**
 * @brief Reset and cleanup debug GPIO pins
 */
void debug_probe_reset_pins(void);

/**
 * @brief Notify debug activity
 * @param active true when debug activity is happening, false when idle
 */
void debug_probe_notify_activity(bool active);

/* High-performance inline GPIO functions for debug operations */

__STATIC_FORCEINLINE void debug_probe_swdio_out_enable(void)
{
    REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG + (GPIO_SWDIO * 4), dedic_gpio_conf);
    gpio_ll_output_enable(dedic_gpio_dev, GPIO_SWDIO);
}

__STATIC_FORCEINLINE void debug_probe_swdio_out_disable(void)
{
    gpio_ll_output_disable(dedic_gpio_dev, GPIO_SWDIO);
}

__STATIC_FORCEINLINE void debug_probe_nreset_write(int level)
{
    if (g_dap_reset_pin < 0) {
        return;
    }
    gpio_set_level((gpio_num_t)g_dap_reset_pin, (level & 0x01) ? 1 : 0);
}

__STATIC_FORCEINLINE int debug_probe_nreset_read(void)
{
    if (g_dap_reset_pin < 0) {
        /* Nothing drives the line: report it as released. */
        return 1;
    }
    return gpio_get_level((gpio_num_t)g_dap_reset_pin);
}

__STATIC_FORCEINLINE int debug_probe_swdio_read(void)
{
    return dedic_gpio_cpu_ll_read_in();
}

__STATIC_FORCEINLINE void debug_probe_swclk_set(void)
{
    dedic_gpio_cpu_ll_write_mask(GPIO_SWCLK_MASK, GPIO_SWCLK_MASK);
}

__STATIC_FORCEINLINE void debug_probe_swclk_clr(void)
{
    dedic_gpio_cpu_ll_write_mask(GPIO_SWCLK_MASK, 0);
}

__STATIC_FORCEINLINE void debug_probe_swdio_set(void)
{
    dedic_gpio_cpu_ll_write_mask(GPIO_SWDIO_OUT_MASK, GPIO_SWDIO_OUT_MASK);
}

__STATIC_FORCEINLINE void debug_probe_swdio_clr(void)
{
    dedic_gpio_cpu_ll_write_mask(GPIO_SWDIO_OUT_MASK, 0);
}

__STATIC_FORCEINLINE void debug_probe_swdio_write(int val)
{
    /* val is treated as a bit value, only bit 0 is checked */
    dedic_gpio_cpu_ll_write_mask(GPIO_SWDIO_OUT_MASK, (val & 0x01) ? GPIO_SWDIO_OUT_MASK : 0);
}

__STATIC_FORCEINLINE void debug_probe_swd_blink(int on)
{
    debug_probe_notify_activity(on);
}

__STATIC_FORCEINLINE void debug_probe_jtag_led_off(void)
{
    debug_probe_notify_activity(false);
}

__STATIC_FORCEINLINE void debug_probe_jtag_led_on(void)
{
    debug_probe_notify_activity(true);
}

__STATIC_FORCEINLINE int debug_probe_tdo_read(void)
{
    return dedic_gpio_cpu_ll_read_in();
}

__STATIC_FORCEINLINE void debug_probe_tdi_write(int val)
{
    /* val is treated as a bit value, only bit 0 is checked */
    dedic_gpio_cpu_ll_write_mask(GPIO_TDI_MASK, (val & 0x01) ? GPIO_TDI_MASK : 0);
}

__STATIC_FORCEINLINE void debug_probe_tck_set(void)
{
    dedic_gpio_cpu_ll_write_mask(GPIO_TCK_MASK, GPIO_TCK_MASK);
}

__STATIC_FORCEINLINE void debug_probe_tck_clr(void)
{
    dedic_gpio_cpu_ll_write_mask(GPIO_TCK_MASK, 0);
}

__STATIC_FORCEINLINE void debug_probe_write_tmstck(uint8_t tms_tdi_mask)
{
    dedic_gpio_cpu_ll_write_mask(GPIO_TMS_TDI_MASK, tms_tdi_mask);
}

/* Basic GPIO mode functions for debug pins */
__STATIC_FORCEINLINE void debug_probe_mode_input_enable(int gpio_num)
{
    gpio_ll_output_disable(dedic_gpio_dev, gpio_num);
    gpio_ll_input_enable(dedic_gpio_dev, gpio_num);
}

__STATIC_FORCEINLINE void debug_probe_mode_out_enable(int gpio_num)
{
    gpio_ll_input_disable(dedic_gpio_dev, gpio_num);
    gpio_ll_output_enable(dedic_gpio_dev, gpio_num);
}

__STATIC_FORCEINLINE void debug_probe_mode_in_out_enable(int gpio_num)
{
    gpio_ll_input_enable(dedic_gpio_dev, gpio_num);
    gpio_ll_output_enable(dedic_gpio_dev, gpio_num);
}

__STATIC_FORCEINLINE void debug_probe_set(int gpio_num)
{
    gpio_ll_set_level(dedic_gpio_dev, gpio_num, 1);
}

__STATIC_FORCEINLINE void debug_probe_clear(int gpio_num)
{
    gpio_ll_set_level(dedic_gpio_dev, gpio_num, 0);
}
