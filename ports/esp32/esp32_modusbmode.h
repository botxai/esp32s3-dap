/*
 * 运行期 USB 模式切换的共享声明（ESP32-S3 双 USB）。
 *
 * ESP32-S3 的内部 USB PHY 只能驱动 USB Serial/JTAG 或 USB OTG（TinyUSB）
 * 其中之一，不能同时使用。启动时根据 NVS（"usb"/"mode"）选择：
 *
 *   0 = USB Serial/JTAG 控制台
 *   1 = TinyUSB（CDC / DAP / ...），NVS 被擦除时的默认值
 *
 * g_usb_mode 会在 mp_task() 很早期被缓存，供 main.c 和 mphalport.c
 * 决定初始化和 stdio 走哪条路径。
 */
#ifndef MICROPY_INCLUDED_ESP32_USBMODE_H
#define MICROPY_INCLUDED_ESP32_USBMODE_H

#include <stdint.h>

extern uint8_t g_usb_mode;

uint8_t usbmode_early_get(void);

// 读取 MSC 驱动器使能标志（"usb"/"msc"），默认 0（关闭）。
uint8_t usbmode_msc_early_get(void);

// 读取无线 DAP 启动模式（"usb"/"wifi"），默认 0（关闭）。
uint8_t usbmode_wifi_early_get(void);

// 读取 USB 序列号（16 个随机十六进制字符，首次开机时保存到 NVS）。
// 填充 `buf`（至少需要 17 字节）。
void usb_serial_get(char *buf);

// 保存 `mode` 并很快重启。供 CMSIS-DAP 厂商命令使用，
// 使主机可以仅通过 HID 切换模式。
void usbmode_request_reboot(uint8_t mode);

#endif // MICROPY_INCLUDED_ESP32_USBMODE_H
