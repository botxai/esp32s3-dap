/*
 * ESP32 CMSIS-DAP 前端（mod_dap.c、mp_usbd_hid.c）共用的辅助函数。
 *
 * 两个入口都通过 DAP_ProcessCommand() 同步驱动同一个 ESP32-DAPLink 核心，
 * 因此都需要相同的一次性初始化和请求清理。
 */
#ifndef MICROPY_INCLUDED_ESP32_MOD_DAP_H
#define MICROPY_INCLUDED_ESP32_MOD_DAP_H

#include <stddef.h>
#include <stdint.h>

#include "DAP.h"

// 将 CMSIS-DAP 核心初始化到已知状态，只执行一次。
//
// 随附的核心期望在探针初始化路径（swd_init()/debug_probe_init()）中调用
// DAP_Setup()；本端口直接驱动 DAP_ProcessCommand()，不使用那条路径。
// 不调用它时 DAP_Data 会保持全零默认值：retry_count 0、turnaround 0，
// 且没有 1 MHz 时钟分频。
//
// dap.set_pins() 在拆除 GPIO 引脚束后会重新置位此标志，
// 使下一次调用在新的引脚上再次执行初始化。
void dap_core_init_once(void);

// 钳制 DAP_Transfer / DAP_TransferBlock 的读数量，避免响应溢出
// 容量为 `capacity` 字节的缓冲区。
//
// 随附的核心自身不会做钳制：无论主机的 count 字段（8 位或 16 位）
// 请求多少，它都会写入 2 + 4*count（或 3 + 4*count）字节。规范的主机
// 会保持在 DAP_Info 公布的包大小以内，但没有任何东西强制这一点。
//
// `request` 必须指向至少 `request_len` 字节的可写副本；count 字段
// 会被原地改写。
void dap_clamp_request(uint8_t *request, size_t request_len, size_t capacity);

// 处理本端口的 CMSIS-DAP 厂商命令（0x80 = 保存 USB 模式并重启）。
// 请求被处理时返回 true 并填充 *response_out，此时调用者不得再把它
// 传给 DAP_ProcessCommand()。
//
// 放在这里而不是 DAP_vendor.c，是因为核心的 __WEAK
// DAP_ProcessVendorCommand() 与 DAP.c 在同一个归档中，已经满足了引用，
// 强定义永远不会被链接进来。
// 在持有核心锁的情况下执行一个 CMSIS-DAP 数据包。核心不可重入，
// 且会从 TinyUSB 回调和运行 WiFi 服务器的 MicroPython 线程同时到达，
// 因此每次调用都必须经过这里。
uint32_t dap_process_packet(const uint8_t *request, uint8_t *response, size_t capacity);

// 与 dap_process_packet 类似，但运行 DAP_ExecuteCommand（CMSIS-DAP v2 bulk），
// 它也能理解 0x7E/0x7F 批量命令。
uint32_t dap_execute_command(const uint8_t *request, uint8_t *response, size_t capacity);

bool dap_handle_vendor_request(const uint8_t *request, size_t request_len,
    uint8_t *response, size_t response_len, size_t *response_out);

// 获取/释放核心互斥锁。CMSIS-DAP 核心（DAP_Data + SW_DP.c 中的 SWD 引脚
// 位翻转状态）不可重入，且会被 TinyUSB 回调、WiFi 服务线程、dap 模块和
// offline_flash 模块访问。offline_flash 为提速直接驱动 SWD_Transfer()，
// 因此必须在一整段传输序列期间持有同一把锁，避免与其他路径竞争。
void dap_core_lock(void);
void dap_core_unlock(void);

#endif // MICROPY_INCLUDED_ESP32_MOD_DAP_H
