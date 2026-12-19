/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2020-2021 Damien P. George
 * Copyright (c) 2022 Angus Gratton
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

#ifndef MICROPY_INCLUDED_SHARED_TINYUSB_TUSB_CONFIG_H
#define MICROPY_INCLUDED_SHARED_TINYUSB_TUSB_CONFIG_H

#include "py/mpconfig.h"

#if MICROPY_HW_ENABLE_USBDEV

#ifndef MICROPY_HW_ENABLE_USB_RUNTIME_DEVICE
#define MICROPY_HW_ENABLE_USB_RUNTIME_DEVICE 0
#endif

#ifndef MICROPY_HW_USB_MANUFACTURER_STRING
#define MICROPY_HW_USB_MANUFACTURER_STRING "MicroPython"
#endif

#ifndef MICROPY_HW_USB_PRODUCT_FS_STRING
#define MICROPY_HW_USB_PRODUCT_FS_STRING "Board in FS mode"
#endif

#ifndef MICROPY_HW_USB_CDC_INTERFACE_STRING
#define MICROPY_HW_USB_CDC_INTERFACE_STRING "Board CDC"
#endif

#ifndef MICROPY_HW_USB_MSC_INQUIRY_VENDOR_STRING
#define MICROPY_HW_USB_MSC_INQUIRY_VENDOR_STRING "MicroPy"
#endif

#ifndef MICROPY_HW_USB_MSC_INQUIRY_PRODUCT_STRING
#define MICROPY_HW_USB_MSC_INQUIRY_PRODUCT_STRING "Mass Storage"
#endif

#ifndef MICROPY_HW_USB_MSC_INQUIRY_REVISION_STRING
#define MICROPY_HW_USB_MSC_INQUIRY_REVISION_STRING "1.00"
#endif

#if !defined(CFG_TUSB_RHPORT0_MODE) && !defined(CFG_TUSB_RHPORT1_MODE)
#define CFG_TUSB_RHPORT0_MODE   (OPT_MODE_DEVICE)
#endif

#if MICROPY_HW_USB_CDC
#define CFG_TUD_CDC             (1)
#else
#define CFG_TUD_CDC             (0)
#endif

#if MICROPY_HW_USB_MSC
#define CFG_TUD_MSC             (1)
#else
#define CFG_TUD_MSC             (0)
#endif

#if MICROPY_HW_USB_HID
#define CFG_TUD_HID             (1)
#else
#define CFG_TUD_HID             (0)
#endif

#if MICROPY_HW_USB_VENDOR
#define CFG_TUD_VENDOR          (1)
#else
#define CFG_TUD_VENDOR          (0)
#endif

// CDC Configuration
#if CFG_TUD_CDC
#ifndef CFG_TUD_CDC_RX_BUFSIZE
#define CFG_TUD_CDC_RX_BUFSIZE  ((CFG_TUD_MAX_SPEED == OPT_MODE_HIGH_SPEED) ? 512 : 256)
#endif
#ifndef CFG_TUD_CDC_TX_BUFSIZE
#define CFG_TUD_CDC_TX_BUFSIZE  ((CFG_TUD_MAX_SPEED == OPT_MODE_HIGH_SPEED) ? 512 : 256)
#endif
#define CFG_TUD_CDC_TX_PERSISTENT (1)
#endif // CFG_TUD_CDC

// MSC Configuration
#if CFG_TUD_MSC
#ifndef MICROPY_HW_USB_MSC_INTERFACE_STRING
#define MICROPY_HW_USB_MSC_INTERFACE_STRING "Board MSC"
#endif
// Set MSC EP buffer size to FatFS block size to avoid partial read/writes (offset arg).
#define CFG_TUD_MSC_BUFSIZE (MICROPY_FATFS_MAX_SS)
#endif // CFG_TUD_MSC

// HID 配置（CMSIS-DAP 使用 64 字节中断 IN/OUT 报告）
#if CFG_TUD_HID
#ifndef MICROPY_HW_USB_HID_INTERFACE_STRING
#define MICROPY_HW_USB_HID_INTERFACE_STRING "DAP HID"
#endif
#define CFG_TUD_HID_EP_BUFSIZE (64)
#endif // CFG_TUD_HID

// 厂商（bulk）配置（CMSIS-DAP v2）
#if CFG_TUD_VENDOR
#ifndef MICROPY_HW_USB_VENDOR_INTERFACE_STRING
#define MICROPY_HW_USB_VENDOR_INTERFACE_STRING "CMSIS-DAP v2"
#endif
// 全速 bulk 的最大包长为 64 字节。RX 路径直接从端点回调中读取（没有
// FIFO），TX FIFO 容纳一个 512 字节的 DAP 包。
#define CFG_TUD_VENDOR_EPSIZE     (64)
#define CFG_TUD_VENDOR_RX_BUFSIZE (0)
#define CFG_TUD_VENDOR_TX_BUFSIZE (512)
#endif // CFG_TUD_VENDOR

#if MICROPY_PY_NETWORK_USBD_NCM
// TinyUSB supports both RNDIS and NCM protocols.
// NCM is now recommended by Microsoft on Win 11 and above.
#define CFG_TUD_NCM             (1)

// NCM TinyUSB buffer configuration.
// These depend on lwIP parameters (TCP_MSS, LWIP_MDNS_RESPONDER); lwipopts.h
// is safe to include here because MICROPY_PY_NETWORK_USBD_NCM implies LWIP.
#include "lwipopts.h"

// Must be >> MTU; can be set to 2048 without impact.
#ifndef CFG_TUD_NCM_IN_NTB_MAX_SIZE
#define CFG_TUD_NCM_IN_NTB_MAX_SIZE  ((2 + LWIP_MDNS_RESPONDER) * TCP_MSS + 100)
#endif
#ifndef CFG_TUD_NCM_OUT_NTB_MAX_SIZE
#define CFG_TUD_NCM_OUT_NTB_MAX_SIZE ((2 + LWIP_MDNS_RESPONDER) * TCP_MSS + 100)
#endif

// Number of NCM transfer blocks for reception side.
#ifndef CFG_TUD_NCM_OUT_NTB_N
#define CFG_TUD_NCM_OUT_NTB_N 1
#endif
// Number of NCM transfer blocks for transmission side.
#ifndef CFG_TUD_NCM_IN_NTB_N
#define CFG_TUD_NCM_IN_NTB_N  (2 + LWIP_MDNS_RESPONDER)
#endif

#ifndef MICROPY_PY_NETWORK_USBD_NCM_INTERFACE_STRING
#define MICROPY_PY_NETWORK_USBD_NCM_INTERFACE_STRING "Board NET"
#endif
#endif // MICROPY_PY_NETWORK_USBD_NCM

// Define built-in interface, string and endpoint numbering based on the above config

enum _USBD_STR {
    USBD_STR_0 = (0x00),
    USBD_STR_MANUF = (0x01),
    USBD_STR_PRODUCT = (0x02),
    USBD_STR_SERIAL = (0x03),
    #if CFG_TUD_CDC
    USBD_STR_CDC,
    #endif
    #if CFG_TUD_MSC
    USBD_STR_MSC,
    #endif
    #if CFG_TUD_NCM
    USBD_STR_NCM,
    USBD_STR_NCM_MAC,
    #endif
    #if CFG_TUD_HID
    USBD_STR_HID,
    #endif
    #if CFG_TUD_VENDOR
    USBD_STR_VENDOR,
    #endif
    // One more than the highest built-in string index; runtime device string
    // indexes should start at or above this value to avoid collisions.
    USBD_STR_BUILTIN_MAX,
};

#define USBD_MAX_POWER_MA (250)

#ifndef MICROPY_HW_USB_DESC_STR_MAX
#define MICROPY_HW_USB_DESC_STR_MAX (40)
#endif

// 保持 VENDOR 在 MSC 之前，使 DAP 厂商接口编号始终为 2，无论 MSC 是否
// 存在。过滤掉 MSC 后不能留下稀疏的接口编号（例如 0,1,3），因为某些
// OpenOCD/libusb Windows 构建无法 claim 稀疏接口编号。
enum _USBD_ITF {
    #if CFG_TUD_CDC
    USBD_ITF_CDC,
    USBD_ITF_CDC_I2,
    #endif // CFG_TUD_CDC
    #if CFG_TUD_VENDOR
    USBD_ITF_VENDOR,
    #endif
    #if CFG_TUD_MSC
    USBD_ITF_MSC,
    #endif // CFG_TUD_MSC
    #if CFG_TUD_NCM
    USBD_ITF_NCM,
    USBD_ITF_NCM_DATA,
    #endif
    #if CFG_TUD_HID
    USBD_ITF_HID,
    #endif
};

enum _USBD_EP {
    USBD_EP_BASE = 0x80,
    #if CFG_TUD_CDC
    USBD_CDC_EP_CMD,
    USBD_CDC_EP_IN,
    #endif // CFG_TUD_CDC
    #if CFG_TUD_MSC
    USBD_MSC_EP_IN,
    #endif // CFG_TUD_MSC
    #if CFG_TUD_NCM
    USBD_NCM_EP_CMD,
    USBD_NCM_EP_IN,
    #endif // CFG_TUD_NCM
    #if CFG_TUD_HID
    USBD_HID_EP_IN,
    #endif // CFG_TUD_HID
    #if CFG_TUD_VENDOR
    USBD_VENDOR_EP_IN,
    #endif // CFG_TUD_VENDOR
};

// define the matching in endpoints to each EP_OUT
#if CFG_TUD_CDC
#define USBD_CDC_EP_OUT  (USBD_CDC_EP_IN & ~TUSB_DIR_IN_MASK)
#endif
#if CFG_TUD_MSC
#define USBD_MSC_EP_OUT  (USBD_MSC_EP_IN & ~TUSB_DIR_IN_MASK)
#endif
#if CFG_TUD_NCM
#define USBD_NCM_EP_OUT  (USBD_NCM_EP_IN & ~TUSB_DIR_IN_MASK)
#endif
#if CFG_TUD_HID
#define USBD_HID_EP_OUT  (USBD_HID_EP_IN & ~TUSB_DIR_IN_MASK)
#endif
#if CFG_TUD_VENDOR
#define USBD_VENDOR_EP_OUT  (USBD_VENDOR_EP_IN & ~TUSB_DIR_IN_MASK)
#endif


/* Limits of builtin USB interfaces, endpoints, strings */
// Number of interfaces used by all enabled classes
#define USBD_ITF_BUILTIN_MAX ( \
    (CFG_TUD_CDC ? 2 : 0) + \
    (CFG_TUD_MSC ? 1 : 0) + \
    (CFG_TUD_NCM ? 2 : 0) + \
    (CFG_TUD_HID ? 1 : 0) + \
    (CFG_TUD_VENDOR ? 1 : 0))

// 1 plus the number of interfaces used by all enabled classes
#define USBD_EP_BUILTIN_MAX ( \
    (CFG_TUD_CDC ? 2 : 0) + \
    (CFG_TUD_MSC ? 1 : 0) + \
    (CFG_TUD_NCM ? 2 : 0) + \
    (CFG_TUD_HID ? 1 : 0) + \
    (CFG_TUD_VENDOR ? 1 : 0) + \
    1)

#endif // MICROPY_HW_ENABLE_USBDEV

#endif // MICROPY_INCLUDED_SHARED_TINYUSB_TUSB_CONFIG_H
