/*
 * 运行期选择内置 USB 配置描述符。
 *
 * 定义 MICROPY_HW_USB_MSC_RUNTIME 的板子会编译 MSC 类，但该驱动器默认关闭，
 * 通过 usbmode.msc(0/1) 切换（保存到 NVS，重启后生效）。MSC 禁用时，
 * 本文件会从编译期配置描述符中删除 MSC 接口及其两个端点描述符，
 * 并修正 wTotalLength/bNumInterfaces。
 *
 * 其余接口的编号有意保持不变。VENDOR 排在 MSC 之前，因此无论是否启用 MSC，
 * USBD_ITF_VENDOR 都是 2（启用时 MSC 为 3）：这样接口编号保持连续，
 * 避免了旧版 OpenOCD/libusb Windows 构建无法 claim 的 0,1,3 稀疏布局。
 * MS OS 2.0（WCID）功能子集引用 USBD_ITF_VENDOR，而 Windows 按
 * VID/PID/序列号缓存该描述符；保持厂商接口编号不变意味着切换 MSC
 * 不需要重新生成 USB 序列号。
 */
#include "py/mpconfig.h"

#if MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_MSC_RUNTIME

#include <string.h>
#include "tusb.h"
#include "mp_usbd.h"
#include "esp32_modusbmode.h"

static uint8_t s_desc_cfg[MP_USBD_BUILTIN_DESC_CFG_LEN];
static int8_t s_msc_enabled = -1;

const uint8_t *mp_usbd_port_desc_cfg(void) {
    if (s_msc_enabled < 0) {
        s_msc_enabled = usbmode_msc_early_get() ? 1 : 0;
    }
    if (s_msc_enabled) {
        return mp_usbd_builtin_desc_cfg;
    }

    const uint8_t *src = mp_usbd_builtin_desc_cfg;
    const uint8_t *end = src + MP_USBD_BUILTIN_DESC_CFG_LEN;
    uint16_t out = TUD_CONFIG_DESC_LEN;

    memcpy(s_desc_cfg, src, TUD_CONFIG_DESC_LEN);

    // 复制除 MSC 接口及其所属描述符（两个端点，直到下一个接口）之外的
    // 所有描述符。
    bool in_msc = false;
    for (const uint8_t *p = src + TUD_CONFIG_DESC_LEN; p < end; ) {
        uint8_t len = p[0];
        if (len < 2 || p + len > end) {
            break;
        }
        uint8_t type = p[1];
        if (type == TUSB_DESC_INTERFACE) {
            in_msc = ((const tusb_desc_interface_t *)p)->bInterfaceClass == TUSB_CLASS_MSC;
        } else if (type == TUSB_DESC_INTERFACE_ASSOCIATION) {
            in_msc = false;
        }
        if (!in_msc) {
            memcpy(s_desc_cfg + out, p, len);
            out += len;
        }
        p += len;
    }

    s_desc_cfg[2] = (uint8_t)out;
    s_desc_cfg[3] = (uint8_t)(out >> 8);
    s_desc_cfg[4] -= 1;
    return s_desc_cfg;
}

#endif // MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_MSC_RUNTIME
