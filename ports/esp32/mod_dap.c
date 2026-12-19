/*
 * MicroPython `dap` 模块 — ESP32-S3 的 CMSIS-DAP 前端。
 *
 * 包装 Espressif ESP32-DAPLink 的 CMSIS-DAP 核心（DAP_ProcessCommand）。
 * 本模块配置 SWD 引脚，并暴露同步的 process() 来执行一条 CMSIS-DAP 命令。
 * 同一个核心也通过 USB HID（见 mp_usbd_hid.c）以及后续的 WiFi/BLE 驱动。
 */
#include <string.h>

#include "py/runtime.h"
#include "py/objstr.h"
#include "py/mphal.h"

#include "DAP_config.h"
#include "DAP.h"
#include "mod_dap.h"
#include "soc/soc_caps.h"
#include "esp32_modusbmode.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/portmacro.h"

#include "dap_led.h"

// g_dap_swclk_pin / g_dap_swdio_pin / g_dap_reset_pin 由
// dap/debug_gpio_dedic.h 声明，DAP_config.h 会在下面包含它。

#define DAP_REQ_MAX 512
#define DAP_RESP_MAX 512

static mp_int_t s_swj_clock = (mp_int_t)DAP_DEFAULT_SWJ_CLOCK;

// ---------------------------------------------------------------------------
// 核心初始化 / 请求清理（与 mp_usbd_hid.c 共用）
// ---------------------------------------------------------------------------
static bool s_core_setup_done = false;

void dap_core_init_once(void) {
    if (!s_core_setup_done) {
        s_core_setup_done = true;
        DAP_Setup();
        // GD32F303 目标在一次 AP 写之后至少需要 2 个空闲周期，否则自动
        // check-write（写完后立即发出的 DAP_Transfer RDBUFF 读）会返回协议错误，
        // 目标随之中止响应（之后所有读都是 NO_ACK）。DAP_Setup() 会把 idle_cycles
        // 置为 0；pyOCD 会通过 DAP_TransferConfigure 覆盖它，但裸 dap.process()
        // 路径以及依赖默认值的其他客户端都会失败。这里使用安全的默认值；
        // 客户端仍可通过 TransferConfigure 覆盖。
        DAP_Data.transfer.idle_cycles = 8U;
        s_swj_clock = (mp_int_t)DAP_DEFAULT_SWJ_CLOCK;
    }
}

// 通过核心执行一条 CMSIS-DAP 请求并返回响应长度。
// 请求会复制到已清零的缓冲区，避免格式错误/过短的请求让核心读到
// 调用者数据之外。
static size_t dap_execute(const uint8_t *request, size_t request_len, uint8_t *response, size_t response_len) {
    dap_core_init_once();

    uint8_t req[DAP_REQ_MAX];
    memset(req, 0, sizeof(req));
    if (request_len > sizeof(req)) {
        request_len = sizeof(req);
    }
    memcpy(req, request, request_len);
    memset(response, 0, response_len);

    uint32_t ret = dap_process_packet(req, response, sizeof(req));
    size_t got = ret & 0xffff;
    return got > response_len ? response_len : got;
}

// 只能使用物理上存在的 GPIO。SOC_GPIO_VALID_GPIO_MASK 已经排除了
// ESP32-S3 上不存在的 GPIO22..25，但仍包含 flash/PSRAM 引脚（26..37），
// 因为那取决于模组，所以避开这些引脚的责任留给调用者。
static bool dap_pin_valid(mp_int_t pin) {
    return pin >= 0 && pin < SOC_GPIO_PIN_COUNT && (SOC_GPIO_VALID_GPIO_MASK & (1ULL << pin)) != 0;
}

void dap_clamp_request(uint8_t *request, size_t request_len, size_t capacity) {
    if (request_len < 1 || capacity < 3) {
        return;
    }
    switch (request[0]) {
        case ID_DAP_Transfer: {
            // 响应：3 字节头（回显 + count + status）+ 每个 READ 4 字节。
            // 写操作没有响应数据，所以只需容纳读操作；按总 count 钳制会在主机
            // 批处理 CSW/TAR 写和 DRW 读（pyOCD 会这样做）时丢掉错误的字，
            // 随后表现为 count mismatch。
            if (request_len < 3) {
                return;
            }
            uint32_t count = request[2];
            uint32_t max_reads = (uint32_t)((capacity - 3) / 4);
            size_t pos = 3;
            uint32_t reads = 0;
            for (uint32_t i = 0; i < count && pos < request_len; i++) {
                uint8_t req = request[pos++];
                if (req & DAP_TRANSFER_MATCH_VALUE) {
                    if (pos + 4 > request_len) { pos = request_len; break; }
                    pos += 4;
                }
                if ((req & DAP_TRANSFER_RnW) == 0) {
                    if (pos + 4 > request_len) { pos = request_len; break; }
                    pos += 4;
                } else {
                    reads++;
                }
            }
            if (reads > max_reads) {
                // 从尾部丢弃多余的读（写操作在前面）。
                request[2] = (uint8_t)(count - (reads - max_reads));
            }
            break;
        }
        case ID_DAP_TransferBlock: {
            // 响应：命令 + 16 位 count + status = 4 字节头，再加上每个字 4 字节
            //（仅读传输）。钳制时使用完整的 4 字节头：容量为 1023 时，旧的
            // (capacity - 3) / 4 会允许 255 个字，在 255 字边界处溢出一字节。
            if (request_len < 5 || (request[4] & DAP_TRANSFER_RnW) == 0) {
                return;
            }
            uint32_t max_count = (uint32_t)((capacity - 4) / 4);
            uint32_t count = (uint32_t)request[2] | ((uint32_t)request[3] << 8);
            if (count > max_count) {
                request[2] = (uint8_t)(max_count & 0xff);
                request[3] = (uint8_t)((max_count >> 8) & 0xff);
            }
            break;
        }
        default:
            break;
    }
}

// ---------------------------------------------------------------------------
// 核心锁
// ---------------------------------------------------------------------------
static portMUX_TYPE s_lock_init = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_core_lock;

void dap_core_lock(void) {
    if (s_core_lock == NULL) {
        portENTER_CRITICAL(&s_lock_init);
        if (s_core_lock == NULL) {
            s_core_lock = xSemaphoreCreateMutex();
        }
        portEXIT_CRITICAL(&s_lock_init);
    }
    xSemaphoreTake(s_core_lock, portMAX_DELAY);
}

void dap_core_unlock(void) {
    xSemaphoreGive(s_core_lock);
}

uint32_t dap_process_packet(const uint8_t *request, uint8_t *response, size_t capacity) {
    (void)capacity;
    dap_core_lock();
    uint32_t ret = DAP_ProcessCommand(request, response);
    dap_core_unlock();
    return ret;
}

uint32_t dap_execute_command(const uint8_t *request, uint8_t *response, size_t capacity) {
    (void)capacity;
    dap_core_lock();
    uint32_t ret = DAP_ExecuteCommand(request, response);
    dap_core_unlock();
    return ret;
}

bool dap_handle_vendor_request(const uint8_t *request, size_t request_len,
    uint8_t *response, size_t response_len, size_t *response_out) {
    if (request_len < 1 || response_len < 2) {
        return false;
    }
    switch (request[0]) {
        case ID_DAP_Vendor0:
            // [0x80, mode]：保存 USB 模式并在稍后重启。
            // 让主机可以仅通过 HID 切换模式，因此 CDC 控制台卡死时
            // 不需要串口或重新插拔。
            if (request_len >= 2 && request[1] <= 1) {
                usbmode_request_reboot(request[1]);
                response[1] = DAP_OK;
            } else {
                response[1] = DAP_ERROR;
            }
            response[0] = ID_DAP_Vendor0;
            *response_out = 2;
            return true;
        default:
            return false;
    }
}

// ---------------------------------------------------------------------------
// dap.info() -> dict
// ---------------------------------------------------------------------------
static mp_obj_t dap_info(void) {
    dap_core_init_once();
    mp_obj_t dict = mp_obj_new_dict(8);
    mp_obj_dict_store(dict, mp_obj_new_str("version", 7), mp_obj_new_str("2.1.0", 5));
    mp_obj_dict_store(dict, mp_obj_new_str("packet_size", 11), MP_OBJ_NEW_SMALL_INT(DAP_PACKET_SIZE));
    mp_obj_dict_store(dict, mp_obj_new_str("protocol", 8), mp_obj_new_str("SWD", 3));
    mp_obj_dict_store(dict, mp_obj_new_str("swclk", 5), MP_OBJ_NEW_SMALL_INT(g_dap_swclk_pin));
    mp_obj_dict_store(dict, mp_obj_new_str("swdio", 5), MP_OBJ_NEW_SMALL_INT(g_dap_swdio_pin));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_clock), MP_OBJ_NEW_SMALL_INT(s_swj_clock));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_reset), MP_OBJ_NEW_SMALL_INT(g_dap_reset_pin));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_packet_count), MP_OBJ_NEW_SMALL_INT(DAP_PACKET_COUNT));
    return dict;
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_info_obj, dap_info);

// ---------------------------------------------------------------------------
// dap.set_pins(swclk, swdio, reset=-1) -> None
// ---------------------------------------------------------------------------
static mp_obj_t dap_set_pins(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_swclk, ARG_swdio, ARG_reset };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_swclk, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_swdio, MP_ARG_REQUIRED | MP_ARG_INT },
        { MP_QSTR_reset, MP_ARG_INT, {.u_int = -1} },
    };
    mp_arg_val_t args[3];
    mp_arg_parse_all(n_args, pos_args, kw_args, 3, allowed_args, args);

    mp_int_t swclk = args[ARG_swclk].u_int;
    mp_int_t swdio = args[ARG_swdio].u_int;
    mp_int_t reset = args[ARG_reset].u_int;

    if (!dap_pin_valid(swclk)) {
        mp_raise_ValueError(MP_ERROR_TEXT("swclk is not a usable GPIO"));
    }
    if (!dap_pin_valid(swdio)) {
        mp_raise_ValueError(MP_ERROR_TEXT("swdio is not a usable GPIO"));
    }
    if (reset != -1 && !dap_pin_valid(reset)) {
        mp_raise_ValueError(MP_ERROR_TEXT("reset is not a usable GPIO"));
    }
    if (swclk == swdio) {
        mp_raise_ValueError(MP_ERROR_TEXT("swclk and swdio must differ"));
    }
    if (reset != -1 && (reset == swclk || reset == swdio)) {
        mp_raise_ValueError(MP_ERROR_TEXT("reset must differ from swclk/swdio"));
    }

    if ((int)swclk != g_dap_swclk_pin || (int)swdio != g_dap_swdio_pin) {
        // 先拆除当前引脚束：GPIO_SWDIO/GPIO_SWCLK 宏仍指向旧引脚，
        // 因此这里释放的正是之前配置的引脚（并将它们置于空闲状态）。
        debug_probe_deinit_swd_pins();
        g_dap_swclk_pin = (int)swclk;
        g_dap_swdio_pin = (int)swdio;
        // 重新触发一次性初始化：下一条 DAP 命令会再次运行 DAP_Setup()
        //（-> PORT_SWD_SETUP）并在新引脚上重建引脚束。
        s_core_setup_done = false;
    }

    if ((int)reset != g_dap_reset_pin) {
        // -1 表示禁用；其他值会将其（重新）配置为开漏输入/输出并开启上拉，
        // 初始保持释放状态。
        g_dap_reset_pin = (int)reset;
        debug_probe_init_nreset_pin();
    }

    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(dap_set_pins_obj, 0, dap_set_pins);

// ---------------------------------------------------------------------------
// dap.get_pins() -> (swclk, swdio, reset)
// ---------------------------------------------------------------------------
static mp_obj_t dap_get_pins(void) {
    mp_obj_t tuple[3];
    tuple[0] = MP_OBJ_NEW_SMALL_INT(g_dap_swclk_pin);
    tuple[1] = MP_OBJ_NEW_SMALL_INT(g_dap_swdio_pin);
    tuple[2] = MP_OBJ_NEW_SMALL_INT(g_dap_reset_pin);
    return mp_obj_new_tuple(3, tuple);
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_get_pins_obj, dap_get_pins);

// ---------------------------------------------------------------------------
// dap.connect(mode=1) -> int
//
// mode：0 = 自动检测，1 = SWD，2 = JTAG。返回核心选择的端口
//（0 = 禁用/失败，1 = SWD，2 = JTAG）。它负责配置 SWD 引脚并
// 开始调试会话；pyOCD 在连接时做同样的事。
// ---------------------------------------------------------------------------
static mp_obj_t dap_connect(size_t n_args, const mp_obj_t *args) {
    mp_int_t mode = n_args >= 1 ? mp_obj_get_int(args[0]) : DAP_PORT_SWD;
    if (mode < 0 || mode > 2) {
        mp_raise_ValueError(MP_ERROR_TEXT("mode must be 0, 1 or 2"));
    }

    uint8_t request[2] = { ID_DAP_Connect, (uint8_t)mode };
    uint8_t response[8];
    size_t len = dap_execute(request, sizeof(request), response, sizeof(response));
    return MP_OBJ_NEW_SMALL_INT(len >= 2 ? response[1] : 0);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(dap_connect_obj, 0, 1, dap_connect);

// ---------------------------------------------------------------------------
// dap.disconnect() -> None
// ---------------------------------------------------------------------------
static mp_obj_t dap_disconnect(void) {
    uint8_t request[1] = { ID_DAP_Disconnect };
    uint8_t response[8];
    dap_execute(request, sizeof(request), response, sizeof(response));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_disconnect_obj, dap_disconnect);

// ---------------------------------------------------------------------------
// dap.reset_target() -> (ok, custom_sequence)
//
// custom_sequence 为 False，因为 RESET_TARGET() 不报告设备特定的
// 序列；主机随后通过 DAP_SWJ_Pins（nRESET）执行复位。
// ---------------------------------------------------------------------------
static mp_obj_t dap_reset_target(void) {
    uint8_t request[1] = { ID_DAP_ResetTarget };
    uint8_t response[8];
    size_t len = dap_execute(request, sizeof(request), response, sizeof(response));

    mp_obj_t tuple[2];
    tuple[0] = mp_obj_new_bool(len >= 2 && response[1] == DAP_OK);
    tuple[1] = mp_obj_new_bool(len >= 3 && response[2] != 0);
    return mp_obj_new_tuple(2, tuple);
}
static MP_DEFINE_CONST_FUN_OBJ_0(dap_reset_target_obj, dap_reset_target);

// ---------------------------------------------------------------------------
// dap.set_clock(hz) -> bool
//
// 请求新的 SWJ 时钟；核心接受时返回 True。超出位翻转后端能力的
// 频率会被核心静默限制。
// ---------------------------------------------------------------------------
static mp_obj_t dap_set_clock(mp_obj_t hz_in) {
    mp_int_t hz = mp_obj_get_int(hz_in);
    if (hz <= 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("clock must be > 0"));
    }

    uint8_t request[5] = {
        ID_DAP_SWJ_Clock,
        (uint8_t)(hz & 0xff), (uint8_t)((hz >> 8) & 0xff),
        (uint8_t)((hz >> 16) & 0xff), (uint8_t)((hz >> 24) & 0xff),
    };
    uint8_t response[8];
    size_t len = dap_execute(request, sizeof(request), response, sizeof(response));
    if (len >= 2 && response[1] == DAP_OK) {
        s_swj_clock = hz;
        return mp_const_true;
    }
    return mp_const_false;
}
static MP_DEFINE_CONST_FUN_OBJ_1(dap_set_clock_obj, dap_set_clock);

// ---------------------------------------------------------------------------
// dap.transfer_configure(retry=100, match_retry=0, match_mask=0) -> bool
// ---------------------------------------------------------------------------
static mp_obj_t dap_transfer_configure(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_retry, ARG_match_retry, ARG_match_mask };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_retry, MP_ARG_INT, {.u_int = 100} },
        { MP_QSTR_match_retry, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_match_mask, MP_ARG_INT, {.u_int = 0} },
    };
    mp_arg_val_t args[3];
    mp_arg_parse_all(n_args, pos_args, kw_args, 3, allowed_args, args);

    mp_int_t retry = args[ARG_retry].u_int;
    mp_int_t match_retry = args[ARG_match_retry].u_int;
    mp_int_t mask = args[ARG_match_mask].u_int;
    if (retry < 0 || retry > 255 || match_retry < 0 || match_retry > 0xffff) {
        mp_raise_ValueError(MP_ERROR_TEXT("retry out of range"));
    }

    uint8_t request[9] = {
        ID_DAP_TransferConfigure,
        0,                                      // 空闲周期
        (uint8_t)retry,
        (uint8_t)(match_retry & 0xff), (uint8_t)((match_retry >> 8) & 0xff),
        (uint8_t)(mask & 0xff), (uint8_t)((mask >> 8) & 0xff),
        (uint8_t)((mask >> 16) & 0xff), (uint8_t)((mask >> 24) & 0xff),
    };
    uint8_t response[8];
    size_t len = dap_execute(request, sizeof(request), response, sizeof(response));
    return mp_obj_new_bool(len >= 2 && response[1] == DAP_OK);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(dap_transfer_configure_obj, 0, dap_transfer_configure);

// ---------------------------------------------------------------------------
// dap.process(request: bytes) -> bytes
//
// 同步执行一条 CMSIS-DAP 命令并返回其响应。
// ---------------------------------------------------------------------------
static mp_obj_t dap_process(mp_obj_t request_in) {
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(request_in, &bufinfo, MP_BUFFER_READ);
    if (bufinfo.len == 0 || bufinfo.len > DAP_REQ_MAX) {
        mp_raise_ValueError(MP_ERROR_TEXT("bad request length"));
    }

    dap_core_init_once();

    uint8_t response[DAP_RESP_MAX];
    // 在清零的副本上操作：对于某些命令，核心会读取超出逻辑请求长度的
    // 数据，因此把这些读取限制在我们的缓冲区之内。
    uint8_t request[DAP_REQ_MAX];
    memset(request, 0, sizeof(request));
    memcpy(request, bufinfo.buf, bufinfo.len);
    dap_clamp_request(request, bufinfo.len, sizeof(response));

    size_t handled_len;
    if (dap_handle_vendor_request(request, bufinfo.len, response, sizeof(response), &handled_len)) {
        return mp_obj_new_bytes(response, handled_len);
    }

    uint32_t ret = dap_process_packet(request, response, sizeof(response));
    uint32_t resp_len = ret & 0xFFFF;
    if (resp_len > sizeof(response)) {
        resp_len = sizeof(response);
    }

    return mp_obj_new_bytes(response, resp_len);
}
static MP_DEFINE_CONST_FUN_OBJ_1(dap_process_obj, dap_process);

// ---------------------------------------------------------------------------
// dap.led(r, g, b) -> None
//
// 直接控制状态灯；可用于硬件自检。
// ---------------------------------------------------------------------------
static mp_obj_t dap_led(mp_obj_t r_in, mp_obj_t g_in, mp_obj_t b_in) {
    mp_int_t rgb[3] = { mp_obj_get_int(r_in), mp_obj_get_int(g_in), mp_obj_get_int(b_in) };
    for (int i = 0; i < 3; ++i) {
        if (rgb[i] < 0 || rgb[i] > 255) {
            mp_raise_ValueError(MP_ERROR_TEXT("colour component must be 0..255"));
        }
    }
    dap_led_rgb((uint8_t)rgb[0], (uint8_t)rgb[1], (uint8_t)rgb[2]);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(dap_led_obj, dap_led);

// ---------------------------------------------------------------------------
// 模块定义
// ---------------------------------------------------------------------------
static const mp_rom_map_elem_t dap_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_dap) },
    { MP_ROM_QSTR(MP_QSTR_info), MP_ROM_PTR(&dap_info_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_pins), MP_ROM_PTR(&dap_set_pins_obj) },
    { MP_ROM_QSTR(MP_QSTR_get_pins), MP_ROM_PTR(&dap_get_pins_obj) },
    { MP_ROM_QSTR(MP_QSTR_process), MP_ROM_PTR(&dap_process_obj) },
    { MP_ROM_QSTR(MP_QSTR_connect), MP_ROM_PTR(&dap_connect_obj) },
    { MP_ROM_QSTR(MP_QSTR_disconnect), MP_ROM_PTR(&dap_disconnect_obj) },
    { MP_ROM_QSTR(MP_QSTR_reset_target), MP_ROM_PTR(&dap_reset_target_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_clock), MP_ROM_PTR(&dap_set_clock_obj) },
    { MP_ROM_QSTR(MP_QSTR_transfer_configure), MP_ROM_PTR(&dap_transfer_configure_obj) },
    { MP_ROM_QSTR(MP_QSTR_led), MP_ROM_PTR(&dap_led_obj) },
};
static MP_DEFINE_CONST_DICT(dap_module_globals, dap_module_globals_table);

const mp_obj_module_t mp_module_dap = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&dap_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_dap, mp_module_dap);
