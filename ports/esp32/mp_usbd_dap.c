/*
 * ESP32 端口的 CMSIS-DAP v2（BULK）端点。
 *
 * 取代早期的 CMSIS-DAP v1 HID 传输。探针枚举为一个兼容 WinUSB 的厂商
 * 接口，带有两个批量端点。pyOCD 的 v2 后端每个 bulk OUT 传输发送一条
 * 原始 DAP 命令，每个 bulk IN 传输读取一条原始 DAP 响应（没有命令计数帧）。
 *
 * 全速 USB 批量端点每个 USB 包传输 64 字节，但逻辑 DAP 包大小是
 * DAP_PACKET_SIZE（512）。因此一条 DAP 命令会跨越多个 64 字节 USB 传输，
 * 所以这里会逐字节重组 OUT 数据，再交给 DAP 核心。IN 方向正好相反：
 * 一条响应作为一个批量传输发送。
 *
 * MS OS 2.0（WCID）描述符通知 Windows 将 WinUSB 绑定到厂商接口，
 * 因此 pyOCD 的 pyusb_v2 后端无需安装驱动即可工作。
 */
#include "py/mphal.h"

#if MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_DAP

#include <string.h>
#include "tusb.h"
#include "DAP_config.h"
#include "DAP.h"
#include "mod_dap.h"

// ---------------------------------------------------------------------------
// 缓冲区大小
// ---------------------------------------------------------------------------

// 接受的最大单条 DAP 命令。Transfer 带满 255 项且每一项都有 4 字节匹配值
// 时是病态上限（3 + 255*5 = 1278 字节）；留出余量。
#define DAP_RX_BUF_SIZE (DAP_PACKET_SIZE * 4)  // 2048 字节

// 这里一次只排队一条响应；pyOCD 每个 bulk IN 传输读取一条响应。
static uint8_t s_rx_buf[DAP_RX_BUF_SIZE];
static size_t  s_rx_len;

static uint8_t s_resp_buf[DAP_PACKET_SIZE];
static size_t  s_resp_len;   // 待发送的响应字节数
static size_t  s_tx_sent;    // 已写入厂商 TX FIFO 的字节数
static size_t  s_tx_done;    // TinyUSB 确认发送完成的字节数
static bool    s_tx_busy;    // 响应传输仍在进行中

// ---------------------------------------------------------------------------
// DAP 命令长度解析
// ---------------------------------------------------------------------------

// 返回首字节为 buf[0] 的 DAP 命令的总长度；如果 `avail` 字节还不足以
// 确定或包含整条命令则返回 0。未知命令 ID 按 1 字节命令处理，以便流继续
//（DAP_ExecuteCommand 会用 ID_DAP_Invalid 应答）。
static int dap_command_length(const uint8_t *buf, size_t avail) {
    if (avail < 1) {
        return 0;
    }
    size_t len;
    switch (buf[0]) {
        case ID_DAP_Info:              len = 2; break;
        case ID_DAP_HostStatus:        len = 3; break;
        case ID_DAP_Connect:           len = 2; break;
        case ID_DAP_Disconnect:        len = 1; break;
        case ID_DAP_TransferConfigure: len = 6; break;
        case ID_DAP_TransferAbort:     len = 1; break;
        case ID_DAP_WriteABORT:        len = 5; break;
        case ID_DAP_Delay:             len = 3; break;
        case ID_DAP_ResetTarget:       len = 1; break;
        case ID_DAP_SWJ_Pins:          len = 7; break;
        case ID_DAP_SWJ_Clock:         len = 5; break;
        case ID_DAP_SWD_Configure:     len = 2; break;
        case ID_DAP_JTAG_IDCODE:       len = 2; break;

        case ID_DAP_SWJ_Sequence: {
            if (avail < 2) return 0;
            uint32_t bits = buf[1];
            if (bits == 0) bits = 256;
            len = 2 + ((bits + 7) >> 3);
            break;
        }

        case ID_DAP_JTAG_Configure: {
            if (avail < 2) return 0;
            len = 2 + (size_t)buf[1];
            break;
        }

        case ID_DAP_TransferBlock: {
            // [0x06][dap_index][count_lo][count_hi][request]；写操作追加
            // count*4 个数据字节，读操作不携带请求数据。
            if (avail < 5) return 0;
            uint32_t count = (uint32_t)buf[2] | ((uint32_t)buf[3] << 8);
            len = 5;
            if ((buf[4] & DAP_TRANSFER_RnW) == 0) {
                len += (size_t)count * 4;
            }
            break;
        }

        case ID_DAP_Transfer: {
            // [0x05][dap_index][count][req_0]...[req_n]；每个 req 占 1 个标志
            // 字节，设置 DAP_TRANSFER_MATCH_VALUE 时再加 4 字节匹配值，
            // 每个写请求（RnW 为 0）再加 4 字节数据。
            if (avail < 3) return 0;
            size_t pos = 3;
            uint32_t n = buf[2];
            while (n--) {
                if (pos >= avail) return 0;
                uint8_t req = buf[pos++];
                if (req & DAP_TRANSFER_MATCH_VALUE) {
                    if (pos + 4 > avail) return 0;
                    pos += 4;
                }
                if ((req & DAP_TRANSFER_RnW) == 0) {
                    if (pos + 4 > avail) return 0;
                    pos += 4;
                }
            }
            len = pos;
            break;
        }

        case ID_DAP_SWD_Sequence: {
            // [0x1D][count][entry_0]...；每项为 1 个 info 字节以及写操作的
            // 数据字节；DIN（读）项不携带请求数据。
            if (avail < 2) return 0;
            size_t pos = 2;
            uint32_t n = buf[1];
            while (n--) {
                if (pos >= avail) return 0;
                uint8_t info = buf[pos++];
                if (!(info & SWD_SEQUENCE_DIN)) {
                    uint32_t bits = info & SWD_SEQUENCE_CLK;
                    if (bits == 0) bits = 64;
                    uint32_t nb = (bits + 7) >> 3;
                    if (pos + nb > avail) return 0;
                    pos += nb;
                }
            }
            len = pos;
            break;
        }

        case ID_DAP_JTAG_Sequence: {
            // [0x14][count][entry_0]...；每项为 1 个 info 字节以及对应
            // TCK 计数的数据字节。
            if (avail < 2) return 0;
            size_t pos = 2;
            uint32_t n = buf[1];
            while (n--) {
                if (pos >= avail) return 0;
                uint8_t info = buf[pos++];
                uint32_t bits = info & JTAG_SEQUENCE_TCK;
                if (bits == 0) bits = 64;
                uint32_t nb = (bits + 7) >> 3;
                if (pos + nb > avail) return 0;
                pos += nb;
            }
            len = pos;
            break;
        }

        case ID_DAP_QueueCommands:
        case ID_DAP_ExecuteCommands: {
            // [0x7E/0x7F][count][sub_0][sub_1]...；对子命令递归解析。
            if (avail < 2) return 0;
            size_t pos = 2;
            uint32_t n = buf[1];
            while (n--) {
                int sub = dap_command_length(buf + pos, avail - pos);
                if (sub <= 0) return 0;
                pos += (size_t)sub;
            }
            len = pos;
            break;
        }

        default:
            // 厂商命令（0x80..0x9F）在这里携带一个数据字节；其他未知命令
            // 只消耗其 ID 字节。
            len = (buf[0] >= ID_DAP_Vendor0 && buf[0] <= ID_DAP_Vendor31) ? 2 : 1;
            break;
    }
    return (avail >= len) ? (int)len : 0;
}

// ---------------------------------------------------------------------------
// 命令执行 / 响应发送
// ---------------------------------------------------------------------------

// 执行一条已重组的命令，并将其响应追加到 `resp`。
static size_t dap_execute_one(uint8_t *req, size_t req_len, uint8_t *resp, size_t resp_cap) {
    dap_core_init_once();

    // dap_command_length() 已确认整条命令完整存在，因此核心会从 `req`
    // 读取恰好 req_len 字节；原地钳制传输 count，使响应能放进一个逻辑包
    //（以及响应缓冲区剩余空间）。
    size_t cap = resp_cap < DAP_PACKET_SIZE ? resp_cap : DAP_PACKET_SIZE;
    dap_clamp_request(req, req_len, cap);

    size_t handled;
    if (dap_handle_vendor_request(req, req_len, resp, resp_cap, &handled)) {
        return handled;
    }

    uint32_t ret = dap_execute_command(req, resp, resp_cap);
    uint32_t resp_len = ret & 0xFFFF;
    return resp_len > resp_cap ? resp_cap : resp_len;
}

static void dap_tx_flush(void) {
    while (s_tx_sent < s_resp_len) {
        uint32_t n = tud_vendor_write(s_resp_buf + s_tx_sent, (uint32_t)(s_resp_len - s_tx_sent));
        if (n == 0) {
            return; // FIFO 已满；下一次 tx 回调会继续。
        }
        s_tx_sent += n;
    }
    if (s_resp_len > 0) {
        tud_vendor_write_flush();
    }
}

// ---------------------------------------------------------------------------
// OUT 数据重组
// ---------------------------------------------------------------------------

static void dap_process_input(void) {
    while (!s_tx_busy) {
        int len = dap_command_length(s_rx_buf, s_rx_len);
        if (len == 0) {
            return; // 需要更多数据
        }

        s_resp_len = dap_execute_one(s_rx_buf, (size_t)len,
                                     s_resp_buf, sizeof(s_resp_buf));

        memmove(s_rx_buf, s_rx_buf + len, s_rx_len - (size_t)len);
        s_rx_len -= (size_t)len;

        s_tx_sent = 0;
        s_tx_done = 0;
        s_tx_busy = true;
        dap_tx_flush();
    }
}

// 当一个新 OUT 传输完成时调用。
void tud_vendor_rx_cb(uint8_t itf, uint8_t const *buffer, uint16_t bufsize) {
    (void)itf;
    if (bufsize == 0) {
        return;
    }
    size_t room = sizeof(s_rx_buf) - s_rx_len;
    if (bufsize > room) {
        // 溢出；丢弃待处理数据并重新开始。
        s_rx_len = 0;
        return;
    }
    memcpy(s_rx_buf + s_rx_len, buffer, bufsize);
    s_rx_len += bufsize;
    dap_process_input();
}

// 当写传输离开 IN 端点时调用。
void tud_vendor_tx_cb(uint8_t itf, uint32_t sent_bytes) {
    (void)itf;
    s_tx_done += sent_bytes;
    dap_tx_flush();
    if (s_tx_done >= s_resp_len) {
        // 厂商流以 64 字节 USB 传输发送数据。在这条响应的任何字节仍位于
        // TinyUSB FIFO 中时，不要开始处理下一条响应，否则主机的最后一次
        // bulk IN 读会把下一条响应的开头拉进当前响应（之后的每条回复都会
        // 错位）。
        //
        // 如果响应恰好以完整的 64 字节包结束，TinyUSB 会在本回调返回后发送
        // 一个 ZLP 来终止批量传输。要等 ZLP 完成（sent_bytes == 0）后再
        // 复用 FIFO。
        if (s_resp_len != 0 && (s_resp_len % 64) == 0 && sent_bytes != 0) {
            return;
        }
        s_tx_busy = false;
        dap_process_input(); // 继续处理 IN 忙碌期间缓存的命令
    }
}

// ---------------------------------------------------------------------------
// WCID（MS OS 2.0）描述符
// ---------------------------------------------------------------------------

enum {
    MS_OS_20_VENDOR_CODE = 1,
};

#define MS_OS_20_DESC_LEN  178
#define BOS_TOTAL_LEN      (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)

static const uint8_t mp_usbd_bos_desc[] = {
    // 总长度、设备能力数量
    TUD_BOS_DESCRIPTOR(BOS_TOTAL_LEN, 1),
    // Microsoft OS 2.0 描述符集，通过厂商请求 1 获取
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_DESC_LEN, MS_OS_20_VENDOR_CODE),
};

static const uint8_t mp_usbd_ms_os_20_desc[] = {
    // 集合头：长度、类型、Windows 版本、总长度
    U16_TO_U8S_LE(0x000A), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
    U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_DESC_LEN),

    // 配置子集头
    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION),
    0, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A),

    // 功能子集头：适用于厂商（bulk DAP）接口
    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    USBD_ITF_VENDOR, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A - 0x08),

    // 兼容 ID：WINUSB
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,

    // 注册表属性：DeviceInterfaceGUIDs。没有它，Windows 虽然会绑定
    // WinUSB，但不会注册设备接口 GUID，导致 libusb/pyocd 无法找到或
    // 打开该接口。
    U16_TO_U8S_LE(0x0084), U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002A),
    'D', 0x00, 'e', 0x00, 'v', 0x00, 'i', 0x00, 'c', 0x00, 'e', 0x00,
    'I', 0x00, 'n', 0x00, 't', 0x00, 'e', 0x00, 'r', 0x00, 'f', 0x00, 'a', 0x00, 'c', 0x00, 'e', 0x00,
    'G', 0x00, 'U', 0x00, 'I', 0x00, 'D', 0x00, 's', 0x00, 0x00, 0x00,
    U16_TO_U8S_LE(0x0050),
    '{', 0x00, '9', 0x00, '2', 0x00, 'C', 0x00, 'E', 0x00, '6', 0x00, '4', 0x00, '6', 0x00, '2', 0x00, '-', 0x00,
    '9', 0x00, 'C', 0x00, '7', 0x00, '7', 0x00, '-', 0x00,
    '4', 0x00, '6', 0x00, 'F', 0x00, 'E', 0x00, '-', 0x00,
    '9', 0x00, '3', 0x00, '3', 0x00, 'B', 0x00, '-', 0x00,
    '3', 0x00, '1', 0x00, 'C', 0x00, 'B', 0x00, '9', 0x00, 'C', 0x00, '5', 0x00, 'A', 0x00, 'A', 0x00, '3', 0x00, 'B', 0x00, '9', 0x00,
    '}', 0x00, 0x00, 0x00, 0x00, 0x00,
};

TU_VERIFY_STATIC(sizeof(mp_usbd_ms_os_20_desc) == MS_OS_20_DESC_LEN, "MS OS 2.0 descriptor size");

uint8_t const *tud_descriptor_bos_cb(void) {
    return mp_usbd_bos_desc;
}

// 响应 Windows 发出的 MS OS 2.0 描述符集请求。
bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR
        && request->bRequest == MS_OS_20_VENDOR_CODE
        && request->wIndex == 7) {
        uint16_t total_len;
        memcpy(&total_len, mp_usbd_ms_os_20_desc + 8, 2);
        return tud_control_xfer(rhport, request, (void *)(uintptr_t)mp_usbd_ms_os_20_desc, total_len);
    }
    return false;
}

#endif // MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_DAP
