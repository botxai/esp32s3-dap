#include "esp32_modusbmode.h"
#include "py/obj.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_system.h"
#include "esp_random.h"
#include <string.h>
#include "py/mphal.h"
#if MICROPY_HW_ENABLE_USBDEV
#include "tusb.h"
#include "usb.h"
#endif
#include "py/runtime.h"   
#define USBMODE_NS   "usb"
#define USBMODE_KEY  "mode"
#define USBMODE_KEY_MSC "msc"
#define USBMODE_KEY_WIFI "wifi"
#include "nvs.h"     
// 早期启动读取用的 C 接口（在 mp_task 顶部调用）
uint8_t usbmode_early_get(void) {
    nvs_flash_init(); // 幂等：已初始化时返回 ESP_OK
    uint8_t v = 1;    // 默认：NVS 无设置时使用 TinyUSB（CDC + DAP）
    nvs_handle_t h;
    if (nvs_open(USBMODE_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, USBMODE_KEY, &v) != ESP_OK) {
            v = 1;
        }
        nvs_close(h);
    }
    return v > 1 ? 1 : v;
}

// MSC 驱动器使能，默认关闭（以 "usb"/"msc" 保存在 NVS 中）。
uint8_t usbmode_msc_early_get(void) {
    nvs_flash_init();
    uint8_t v = 0;
    nvs_handle_t h;
    if (nvs_open(USBMODE_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, USBMODE_KEY_MSC, &v) != ESP_OK) {
            v = 0;
        }
        nvs_close(h);
    }
    return v > 1 ? 0 : v;
}

// 无线 DAP 启动模式，默认关闭（以 "usb"/"wifi" 保存在 NVS 中）。
uint8_t usbmode_wifi_early_get(void) {
    nvs_flash_init();
    uint8_t v = 0;
    nvs_handle_t h;
    if (nvs_open(USBMODE_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, USBMODE_KEY_WIFI, &v) != ESP_OK) {
            v = 0;
        }
        nvs_close(h);
    }
    return v > 1 ? 0 : v;
}

// 供 mp_task 顶部缓存
uint8_t g_usb_mode = 1;

// ---- USB 序列号（随机生成，首次开机时保存到 NVS）----
#define USBMODE_KEY_SERIAL  "serial"

static char g_usb_serial[17];  // 16 个十六进制字符 + NUL

static void usb_serial_generate(char *buf) {
    static const char hexdig[] = "0123456789abcdef";
    uint32_t r0 = esp_random();
    uint32_t r1 = esp_random();
    const uint8_t rnd[8] = {
        (uint8_t)r0, (uint8_t)(r0 >> 8), (uint8_t)(r0 >> 16), (uint8_t)(r0 >> 24),
        (uint8_t)r1, (uint8_t)(r1 >> 8), (uint8_t)(r1 >> 16), (uint8_t)(r1 >> 24),
    };
    for (int i = 0; i < 8; i++) {
        buf[2 * i] = hexdig[rnd[i] >> 4];
        buf[2 * i + 1] = hexdig[rnd[i] & 0xf];
    }
    buf[16] = 0;
}

void usb_serial_get(char *buf) {
    if (g_usb_serial[0] != 0) {
        strcpy(buf, g_usb_serial);
        return;
    }
    nvs_flash_init();
    nvs_handle_t h;
    if (nvs_open(USBMODE_NS, NVS_READWRITE, &h) == ESP_OK) {
        size_t len = sizeof(g_usb_serial);
        if (nvs_get_str(h, USBMODE_KEY_SERIAL, g_usb_serial, &len) != ESP_OK || len == 0) {
            usb_serial_generate(g_usb_serial);
            nvs_set_str(h, USBMODE_KEY_SERIAL, g_usb_serial);
            nvs_commit(h);
        }
        nvs_close(h);
    } else {
        // NVS 不可用：为本次启动生成一个临时的序列号。
        usb_serial_generate(g_usb_serial);
    }
    strcpy(buf, g_usb_serial);
}

static void usb_serial_regenerate(char *buf) {
    usb_serial_generate(g_usb_serial);
    nvs_flash_init();
    nvs_handle_t h;
    if (nvs_open(USBMODE_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, USBMODE_KEY_SERIAL, g_usb_serial);
        nvs_commit(h);
        nvs_close(h);
    }
    strcpy(buf, g_usb_serial);
}

static mp_obj_t usbmode_get(void) {
    return MP_OBJ_NEW_SMALL_INT(usbmode_early_get());
}
MP_DEFINE_CONST_FUN_OBJ_0(usbmode_get_obj, usbmode_get);

static bool usbmode_store_value(const char *key, uint8_t value) {
    nvs_flash_init();
    nvs_handle_t h;
    if (nvs_open(USBMODE_NS, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_u8(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err == ESP_OK;
}

static bool usbmode_store(uint8_t mode) {
    return usbmode_store_value(USBMODE_KEY, mode);
}

static mp_obj_t usbmode_set(mp_obj_t value_in) {
    mp_int_t m = mp_obj_get_int(value_in);
    if (m < 0 || m > 1) {
        mp_raise_ValueError(MP_ERROR_TEXT("mode must be 0 or 1"));
    }
    if (!usbmode_store((uint8_t)m)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("nvs open failed"));
    }
    return mp_const_none;
}
MP_DEFINE_CONST_FUN_OBJ_1(usbmode_set_obj, usbmode_set);

// usbmode.msc() -> 当前 MSC 设置；usbmode.msc(0/1) 保存新设置。
// 在 usbmode.reboot() 后生效（USB 描述符在启动时构建，
// 见 mp_usbd_dyn_desc.c）。
static mp_obj_t usbmode_msc(size_t n_args, const mp_obj_t *args) {
    if (n_args == 0) {
        return MP_OBJ_NEW_SMALL_INT(usbmode_msc_early_get());
    }
    mp_int_t m = mp_obj_get_int(args[0]);
    if (m < 0 || m > 1) {
        mp_raise_ValueError(MP_ERROR_TEXT("msc must be 0 or 1"));
    }
    if (!usbmode_store_value(USBMODE_KEY_MSC, (uint8_t)m)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("nvs write failed"));
    }
    return mp_const_none;
}
MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(usbmode_msc_obj, 0, 1, usbmode_msc);

// usbmode.wifi() -> 当前无线 DAP 启动模式；usbmode.wifi(0/1) 保存新设置。
// 重启后生效（固件启动时读取该值）。
static mp_obj_t usbmode_wifi(size_t n_args, const mp_obj_t *args) {
    if (n_args == 0) {
        return MP_OBJ_NEW_SMALL_INT(usbmode_wifi_early_get());
    }
    mp_int_t m = mp_obj_get_int(args[0]);
    if (m < 0 || m > 1) {
        mp_raise_ValueError(MP_ERROR_TEXT("wifi must be 0 or 1"));
    }
    if (!usbmode_store_value(USBMODE_KEY_WIFI, (uint8_t)m)) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("nvs write failed"));
    }
    return mp_const_none;
}
MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(usbmode_wifi_obj, 0, 1, usbmode_wifi);

// 重启前先把 USB PHY 交还给 Serial/JTAG。否则 OTG 外设会在
// esp_restart() 后仍被占用，板子重启后完全没有 USB 设备
//（既无 CDC 也无 USB-Serial/JTAG）。
static void usbmode_restart(void) {
    #if MICROPY_HW_ENABLE_USBDEV
    if (g_usb_mode == 1) {
        tud_disconnect();
        mp_hal_delay_ms(20);
        #if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32P4
        usb_usj_mode();
        mp_hal_delay_ms(20);
        #endif
    }
    #endif
    esp_restart();
}

static mp_obj_t usbmode_reboot(void) {
    usbmode_restart();
    return mp_const_none;
}
MP_DEFINE_CONST_FUN_OBJ_0(usbmode_reboot_obj, usbmode_reboot);

// 由 DAP 厂商命令请求的重启。通过 VM 调度器延迟执行，使重启在
// MicroPython 任务中运行，与 REPL 路径一致：之前从 esp_timer 任务
// 直接拆除 USB PHY 会导致板子完全没有 USB 设备。
static mp_obj_t usbmode_reboot_cb(mp_obj_t arg) {
    (void)arg;
    usbmode_restart();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(usbmode_reboot_cb_obj, usbmode_reboot_cb);

void usbmode_request_reboot(uint8_t mode) {
    if (!usbmode_store(mode)) {
        return;
    }
    mp_sched_schedule(MP_OBJ_FROM_PTR(&usbmode_reboot_cb_obj), mp_const_none);
}

static mp_obj_t usbmode_serial(void) {
    char buf[17];
    usb_serial_get(buf);
    return mp_obj_new_str(buf, strlen(buf));
}
MP_DEFINE_CONST_FUN_OBJ_0(usbmode_serial_obj, usbmode_serial);

static mp_obj_t usbmode_new_serial(void) {
    char buf[17];
    usb_serial_regenerate(buf);
    return mp_obj_new_str(buf, strlen(buf));
}
MP_DEFINE_CONST_FUN_OBJ_0(usbmode_new_serial_obj, usbmode_new_serial);

static const mp_rom_map_elem_t usbmode_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__),  MP_ROM_QSTR(MP_QSTR_usbmode) },
    { MP_ROM_QSTR(MP_QSTR_get),       MP_ROM_PTR(&usbmode_get_obj) },
    { MP_ROM_QSTR(MP_QSTR_set),       MP_ROM_PTR(&usbmode_set_obj) },
    { MP_ROM_QSTR(MP_QSTR_msc),       MP_ROM_PTR(&usbmode_msc_obj) },
    { MP_ROM_QSTR(MP_QSTR_wifi),      MP_ROM_PTR(&usbmode_wifi_obj) },
    { MP_ROM_QSTR(MP_QSTR_reboot),    MP_ROM_PTR(&usbmode_reboot_obj) },
    { MP_ROM_QSTR(MP_QSTR_serial),    MP_ROM_PTR(&usbmode_serial_obj) },
    { MP_ROM_QSTR(MP_QSTR_new_serial), MP_ROM_PTR(&usbmode_new_serial_obj) },
};
MP_DEFINE_CONST_DICT(mp_module_usbmode_globals, usbmode_module_globals_table);

const mp_obj_module_t mp_module_usbmode = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_module_usbmode_globals,
};
MP_REGISTER_MODULE(MP_QSTR_usbmode, mp_module_usbmode);