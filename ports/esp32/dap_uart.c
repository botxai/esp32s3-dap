/*
 * dap_uart - 将目标 UART 桥接到 USB CDC 端口。
 *
 * ESP32-S3 只有四个可用的 IN 端点，HID + 两个 CDC 接口放不下。因此这里在桥
 * 运行期间把唯一的 CDC 交给桥使用：MicroPython 停止用它做 stdio（见
 * mphalport.c），由本任务在 UART1 和 tud_cdc_n(0) 之间搬运字节。REPL 仍可在
 * UART0 上使用。
 */
#include "py/runtime.h"
#include "py/mphal.h"

#if MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_DAP

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "tusb.h"

#include "dap_uart.h"
#include "shared/tinyusb/mp_usbd_cdc.h"

// 桥占用 CDC 期间，阻止 MicroPython 取走 FIFO 中的数据。
static bool dap_uart_rx_filter(uint8_t itf) {
    (void)itf;
    return !g_dap_uart_active;
}

volatile bool g_dap_uart_active = false;

static TaskHandle_t s_task = NULL;
static bool s_driver_installed = false;
static bool s_raw_owner = false;  // UART 已被 WiFi 串口端口占用

static int s_tx_pin = -1;
static int s_rx_pin = -1;
static int s_baud = 115200;

// 诊断信息：两个方向上搬运的字节数。
static volatile uint32_t s_from_uart;
static volatile uint32_t s_from_host;
static volatile uint32_t s_loops;        // 任务循环次数
static volatile uint32_t s_last_avail;   // 最近一次看到的 tud_cdc_n_available() 值
static volatile uint32_t s_max_avail;    // 观察到的最大值

static void dap_uart_task(void *arg) {
    (void)arg;
    uint8_t buf[128];

    for (;;) {
        s_loops++;

        if (!g_dap_uart_active) {
            // 空闲：CDC 已归还给 REPL，不要碰它。
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        // 目标 UART -> 主机
        int n = uart_read_bytes(UART_NUM_1, buf, sizeof(buf), pdMS_TO_TICKS(10));
        if (n > 0) {
            s_from_uart += (uint32_t)n;
            tud_cdc_n_write(0, buf, (uint32_t)n);
            tud_cdc_n_write_flush(0);
        }

        // 主机 -> 目标 UART
        {
            uint32_t peek = tud_cdc_n_available(0);
            s_last_avail = peek;
            if (peek > s_max_avail) {
                s_max_avail = peek;
            }
        }

        // 不要用 tud_cdc_n_connected() 做门控：很多串口终端从不拉高 DTR，
        // 这会让主机发出的字节滞留 CDC RX FIFO，而接收方向仍能工作（它没有
        // 这个门控）。
        {
            uint32_t avail = tud_cdc_n_available(0);
            while (avail > 0) {
                uint32_t want = avail > sizeof(buf) ? sizeof(buf) : avail;
                int m = tud_cdc_n_read(0, buf, want);
                if (m <= 0) {
                    break;
                }
                s_from_host += (uint32_t)m;
                uart_write_bytes(UART_NUM_1, (const char *)buf, (size_t)m);
                avail = tud_cdc_n_available(0);
            }
        }
    }
}

static bool dap_uart_configure(int tx, int rx, int baud) {
    uart_config_t cfg = {
        .baud_rate = baud,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    if (!s_driver_installed) {
        if (uart_driver_install(UART_NUM_1, 1024, 1024, 0, NULL, 0) != ESP_OK) {
            return false;
        }
        s_driver_installed = true;
    }
    if (uart_param_config(UART_NUM_1, &cfg) != ESP_OK) {
        return false;
    }
    if (uart_set_pin(UART_NUM_1, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        return false;
    }
    // 目标复位/启动期间 TX 引脚悬空时，让 RX 保持高电平（空闲），避免接收器
    // 把线路噪声解成乱码。uart_set_pin() 不会给 RX 引脚加上拉。
    if (rx >= 0) {
        gpio_set_pull_mode((gpio_num_t)rx, GPIO_PULLUP_ONLY);
    }
    uart_flush_input(UART_NUM_1);

    s_tx_pin = tx;
    s_rx_pin = rx;
    s_baud = baud;
    return true;
}

// ---------------------------------------------------------------------------
// Python 接口
// ---------------------------------------------------------------------------
static mp_obj_t dap_uart_start(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_tx, ARG_rx, ARG_baud };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_tx, MP_ARG_INT, {.u_int = 4} },
        { MP_QSTR_rx, MP_ARG_INT, {.u_int = 5} },
        { MP_QSTR_baud, MP_ARG_INT, {.u_int = 115200} },
    };
    mp_arg_val_t args[3];
    mp_arg_parse_all(n_args, pos_args, kw_args, 3, allowed_args, args);

    int tx = args[ARG_tx].u_int;
    int rx = args[ARG_rx].u_int;
    int baud = args[ARG_baud].u_int;

    if (tx < 0 || tx > 48 || rx < 0 || rx > 48) {
        mp_raise_ValueError(MP_ERROR_TEXT("pin out of range"));
    }
    if (baud <= 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("baud must be > 0"));
    }
    if (s_raw_owner) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("UART is in use by wireless serial"));
    }

    mp_usbd_cdc_rx_filter = dap_uart_rx_filter;

    if (!dap_uart_configure(tx, rx, baud)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("cannot configure UART1"));
    }

    if (s_task == NULL) {
        if (xTaskCreate(dap_uart_task, "dap_uart", 3072, NULL, 5, &s_task) != pdPASS) {
            mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("cannot create uart task"));
        }
    }

    g_dap_uart_active = true;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(dap_uart_start_obj, 0, dap_uart_start);

static mp_obj_t dap_uart_stop(void) {
    g_dap_uart_active = false;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_uart_stop_obj, dap_uart_stop);

static mp_obj_t dap_uart_status(void) {
    mp_obj_t dict = mp_obj_new_dict(12);
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_active), mp_obj_new_bool(g_dap_uart_active));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_tx), MP_OBJ_NEW_SMALL_INT(s_tx_pin));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_rx), MP_OBJ_NEW_SMALL_INT(s_rx_pin));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_baud), MP_OBJ_NEW_SMALL_INT(s_baud));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_connected),
        mp_obj_new_bool(tud_cdc_n_connected(0)));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_from_uart), MP_OBJ_NEW_SMALL_INT(s_from_uart));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_from_host), MP_OBJ_NEW_SMALL_INT(s_from_host));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_loops), MP_OBJ_NEW_SMALL_INT(s_loops));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_avail), MP_OBJ_NEW_SMALL_INT(s_last_avail));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_max_avail), MP_OBJ_NEW_SMALL_INT(s_max_avail));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_worker), mp_obj_new_bool(s_task != NULL));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_raw), mp_obj_new_bool(s_raw_owner));
    return dict;
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_uart_status_obj, dap_uart_status);

// 供 WiFi 虚拟串口（wifi_dap.py）使用的原始 UART 接口。acquire() 安装并
// 配置与 CDC 桥相同的 UART1 驱动，并取得独占所有权，防止 CDC 桥任务偷走
// 字节。
static void dap_uart_raw_check(void) {
    if (!s_raw_owner) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("UART not acquired"));
    }
}

static mp_obj_t dap_uart_acquire(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_tx, ARG_rx, ARG_baud };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_tx, MP_ARG_INT, {.u_int = 4} },
        { MP_QSTR_rx, MP_ARG_INT, {.u_int = 5} },
        { MP_QSTR_baud, MP_ARG_INT, {.u_int = 115200} },
    };
    mp_arg_val_t args[3];
    mp_arg_parse_all(n_args, pos_args, kw_args, 3, allowed_args, args);

    int tx = args[ARG_tx].u_int;
    int rx = args[ARG_rx].u_int;
    int baud = args[ARG_baud].u_int;

    if (tx < 0 || tx > 48 || rx < 0 || rx > 48) {
        mp_raise_ValueError(MP_ERROR_TEXT("pin out of range"));
    }
    if (baud <= 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("baud must be > 0"));
    }
    if (g_dap_uart_active) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("UART CDC bridge active"));
    }
    if (!dap_uart_configure(tx, rx, baud)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("cannot configure UART1"));
    }
    s_raw_owner = true;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(dap_uart_acquire_obj, 0, dap_uart_acquire);

static mp_obj_t dap_uart_release(void) {
    s_raw_owner = false;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_uart_release_obj, dap_uart_release);

static mp_obj_t dap_uart_any(void) {
    dap_uart_raw_check();
    size_t len = 0;
    uart_get_buffered_data_len(UART_NUM_1, &len);
    return mp_obj_new_int_from_uint(len);
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_uart_any_obj, dap_uart_any);

static mp_obj_t dap_uart_read(size_t n_args, const mp_obj_t *args) {
    dap_uart_raw_check();
    uint8_t buf[256];
    size_t want = sizeof(buf);
    if (n_args > 0) {
        mp_int_t n = mp_obj_get_int(args[0]);
        if (n <= 0) {
            return mp_obj_new_bytes(buf, 0);
        }
        if ((size_t)n < want) {
            want = (size_t)n;
        }
    }
    int n = uart_read_bytes(UART_NUM_1, buf, want, 0);
    return mp_obj_new_bytes(buf, (size_t)(n > 0 ? n : 0));
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(dap_uart_read_obj, 0, 1, dap_uart_read);

static mp_obj_t dap_uart_write(mp_obj_t data_in) {
    dap_uart_raw_check();
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(data_in, &bufinfo, MP_BUFFER_READ);
    if (bufinfo.len > 0) {
        uart_write_bytes(UART_NUM_1, (const char *)bufinfo.buf, bufinfo.len);
    }
    return mp_obj_new_int_from_uint(bufinfo.len);
}
static MP_DEFINE_CONST_FUN_OBJ_1(dap_uart_write_obj, dap_uart_write);

static const mp_rom_map_elem_t dap_uart_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_dap_uart) },
    { MP_ROM_QSTR(MP_QSTR_start), MP_ROM_PTR(&dap_uart_start_obj) },
    { MP_ROM_QSTR(MP_QSTR_stop), MP_ROM_PTR(&dap_uart_stop_obj) },
    { MP_ROM_QSTR(MP_QSTR_status), MP_ROM_PTR(&dap_uart_status_obj) },
    { MP_ROM_QSTR(MP_QSTR_acquire), MP_ROM_PTR(&dap_uart_acquire_obj) },
    { MP_ROM_QSTR(MP_QSTR_release), MP_ROM_PTR(&dap_uart_release_obj) },
    { MP_ROM_QSTR(MP_QSTR_any), MP_ROM_PTR(&dap_uart_any_obj) },
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&dap_uart_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&dap_uart_write_obj) },
};
static MP_DEFINE_CONST_DICT(dap_uart_module_globals, dap_uart_module_globals_table);

const mp_obj_module_t mp_module_dap_uart = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&dap_uart_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_dap_uart, mp_module_dap_uart);

#endif // MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_DAP
