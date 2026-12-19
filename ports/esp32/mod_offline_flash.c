/*
 * offline_flash - 不依赖 PC，通过 SWD 烧录 GD32F303 / STM32F103 目标。
 *
 * 直接复用 ESP32-DAPLink CMSIS-DAP 核心的 SWD 位翻转实现（SW_DP.c），
 * 因此驱动目标 flash 控制器（FMC/FPEC）的速度远快于通用的
 * DAP_Transfer 命令路径。目标通过 MEM-AP（AHB-AP）访问：
 * DP SELECT -> AP CSW/TAR/DRW。
 *
 * 支持的目标：
 *   - GD32F303  : Cortex-M4，FMC @ 0x40022000，32 位字编程，2 KiB 页
 *   - STM32F103 : Cortex-M3，FPEC @ 0x40022000，16 位半字编程，
 *                 2 KiB 页（大容量；中容量使用 1 KiB）
 *
 * 烧录期间探针应让目标保持复位（或停止运行），以免内核从正在擦除的
 * flash 取指。boot.py 负责整个流程：设置引脚、hold_reset()、init()、
 * 擦除/编程/校验、release_reset()。
 */

#include <string.h>

#include "py/runtime.h"
#include "py/mphal.h"
#include "py/objstr.h"

#if MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_DAP

#include "DAP_config.h"
#include "DAP.h"
#include "mod_dap.h"

// ---------------------------------------------------------------------------
// SWD 请求字节：bit0 = APnDP，bit1 = RnW，bit2 = A2，bit3 = A3。
// DP 寄存器 A[3:2]：DPIDR/ABORT=00，CTRL_STAT=01，SELECT=10，RDBUFF=11。
// AP 寄存器 A[3:2]：CSW=00，TAR=01，DRW/IDR=11。
// ---------------------------------------------------------------------------
#define SWD_DP_DPIDR_RD    0x02U   // DP 读  A=00（DPIDR）
#define SWD_DP_ABORT_WR    0x00U   // DP 写 A=00（ABORT）
#define SWD_DP_CTRL_RD     0x06U   // DP 读  A=01（CTRL/STAT）
#define SWD_DP_CTRL_WR     0x04U   // DP 写 A=01（CTRL/STAT）
#define SWD_DP_SELECT_RD   0x0AU   // DP 读  A=10（SELECT/RESEND）
#define SWD_DP_SELECT_WR   0x08U   // DP 写 A=10（SELECT）
#define SWD_DP_RDBUFF_RD   0x0EU   // DP 读  A=11（RDBUFF）

#define SWD_AP_CSW_RD      0x03U   // AP 读  A=00（CSW）
#define SWD_AP_CSW_WR      0x01U   // AP 写 A=00（CSW）
#define SWD_AP_TAR_RD      0x07U   // AP 读  A=01（TAR）
#define SWD_AP_TAR_WR      0x05U   // AP 写 A=01（TAR）
#define SWD_AP_DRW_RD      0x0FU   // AP 读  A=11（DRW/IDR）
#define SWD_AP_DRW_WR      0x0DU   // AP 写 A=11（DRW）

// MEM-AP 的 CSW 值：在标准访问位上叠加 Size + AddrInc。
//   0x23000000 = 本端口验证可用的基值（SPROT/DeviceEn 位）。
#define CSW_WORD_SINGLE    0x23000002U   // 字访问，地址不自增
#define CSW_WORD_AUTO      0x23000012U   // 字访问，地址自增
#define CSW_HALF_SINGLE    0x23000001U   // 半字访问，地址不自增
#define CSW_HALF_AUTO      0x23000011U   // 半字访问，地址自增
#define CSW_WORD_DBG       0xA2000052U   // 字访问，单次，带 DbgSwEnable（访问 SCS）

// DP CTRL/STAT 电源位。
#define DP_CTRL_CSYSPWRUPREQ  0x40000000U
#define DP_CTRL_CDBGPWRUPREQ  0x10000000U
#define DP_CTRL_CSYSPWRUPACK  0x80000000U
#define DP_CTRL_CDBGPWRUPACK  0x20000000U

// Cortex-M DHCSR 调试控制寄存器。
#define DHCSR_ADDR          0xE000EDF0U
#define DHCSR_DBGKEY        0xA05F0000U
#define DHCSR_C_DEBUGEN     0x00000001U
#define DHCSR_C_HALT        0x00000002U
#define DHCSR_C_MASKINTS    0x00000008U
#define DHCSR_S_HALT        0x00020000U

// ---------------------------------------------------------------------------
// 目标 flash 控制器。GD32F30x 的 FMC 与 STM32F1x 的 FPEC 共享相同的
// 寄存器映射和解锁密钥；只有编程宽度不同。
// ---------------------------------------------------------------------------
#define FLASH_WS            0x40022000U   // 等待周期（GD32 FMC_WS / STM32 FLASH_ACR）
#define FLASH_KEY           0x40022004U   // 解锁密钥（FMC_KEY0 / FLASH_KEYR）
#define FLASH_STAT          0x4002200CU   // 状态（FMC_STAT0 / FLASH_SR）
#define FLASH_CTL           0x40022010U   // 控制（FMC_CTL0 / FLASH_CR）
#define FLASH_ADDR          0x40022014U   // 地址（FMC_ADDR0 / FLASH_AR）

#define FLASH_STAT_BUSY     0x00000001U
#define FLASH_STAT_PGERR    0x00000004U
#define FLASH_STAT_WPERR    0x00000010U
#define FLASH_ERR_MASK      (FLASH_STAT_PGERR | FLASH_STAT_WPERR)

#define FLASH_CTL_PG        0x00000001U
#define FLASH_CTL_PER       0x00000002U
#define FLASH_CTL_MER       0x00000004U
#define FLASH_CTL_START     0x00000040U
#define FLASH_CTL_LK        0x00000080U

#define UNLOCK_KEY0         0x45670123U
#define UNLOCK_KEY1         0xCDEF89ABU

// RCU（GD32）/ RCC（STM32）共享基地址以及 HSE/PLL 使能位。
#define RCU_CTL             0x40021000U
#define RCU_CFG0            0x40021004U   // GD32 RCU_CFG0 等同于 STM32 RCC_CFGR
#define RCU_CTL_HXTALEN     0x00010000U   // HSEON（HSE 使能）
#define RCU_CTL_HXTALSTB    0x00020000U   // HSERDY（HSE 就绪）
#define RCU_CTL_PLLEN       0x01000000U   // PLLON（PLL 使能）
#define RCU_CTL_PLLSTB      0x02000000U   // PLLRDY（PLL 就绪）

#define RCU_CFG0_SCS_MASK   0x00000003U
#define RCU_CFG0_SCS_PLL    0x00000002U
#define RCU_CFG0_SCSS_PLL   0x00000008U   // SWS == PLL（位 3:2 == 10）
#define RCU_CFG0_PLLSEL     0x00010000U   // PLL 来源：1 = HXTAL/HSE

// ---------------------------------------------------------------------------
// FLM-on-RAM：将 GD32F30x_HD.FLM 加载到目标 SRAM 并在内核上运行。
// SRAM 布局（全部位于 48 KiB 内）：代码在 0x20000000，页缓冲区在
// 0x20001000，栈顶在 0x2000A000。
// ---------------------------------------------------------------------------
#define FLM_LOAD_ADDR     0x20000000U   // BKPT 头
#define FLM_CODE_ADDR     0x20000004U   // PrgCode（4 字节头之后）
#define FLM_BUFFER_ADDR   0x20001000U   // ProgramPage 数据缓冲区
#define FLM_STACK_ADDR    0x2000A000U   // 栈顶（向下增长）

#define FLM_OFF_INIT        0x00U
#define FLM_OFF_UNINIT      0x34U
#define FLM_OFF_ERASECHIP   0x42U
#define FLM_OFF_ERASESECTOR 0x70U
#define FLM_OFF_PROGRAMPAGE 0xa0U
#define FLM_OFF_PRG_DATA    0xfcU   // 静态区基址 = FLM_CODE_ADDR + 该偏移

#define FLM_PAGE_SIZE      1024U    // ProgramPage 页大小（szPage）

// GD32F30x_HD.FLM：BKPT 头 + PrgCode + PrgData（位置无关代码）。
static const uint8_t s_flm_blob[] = {
    0x00, 0xbe, 0xfd, 0xe7, 0x39, 0x49, 0x6f, 0xf3, 0x12, 0x00, 0x49, 0x44,
    0x08, 0x60, 0x38, 0x48, 0x00, 0x21, 0x01, 0x60, 0x37, 0x49, 0x41, 0x60,
    0x37, 0x49, 0x41, 0x60, 0xc0, 0x69, 0x40, 0x07, 0x08, 0xd4, 0x36, 0x48,
    0x45, 0xf2, 0x55, 0x51, 0x01, 0x60, 0x06, 0x21, 0x41, 0x60, 0x40, 0xf6,
    0xff, 0x71, 0x81, 0x60, 0x00, 0x20, 0x70, 0x47, 0x2d, 0x48, 0x01, 0x69,
    0x41, 0xf0, 0x80, 0x01, 0x01, 0x61, 0x00, 0x20, 0x70, 0x47, 0x2a, 0x48,
    0x01, 0x69, 0x41, 0xf0, 0x04, 0x01, 0x01, 0x61, 0x01, 0x69, 0x41, 0xf0,
    0x40, 0x01, 0x01, 0x61, 0x4a, 0xf6, 0xaa, 0x21, 0x27, 0x4a, 0x00, 0xe0,
    0x00, 0xbf, 0xc3, 0x68, 0xdb, 0x07, 0xfb, 0xd1, 0x01, 0x69, 0x21, 0xf0,
    0x04, 0x01, 0x01, 0x61, 0x00, 0x20, 0x70, 0x47, 0x1e, 0x49, 0x0a, 0x69,
    0x42, 0xf0, 0x02, 0x02, 0x0a, 0x61, 0x48, 0x61, 0x08, 0x69, 0x40, 0xf0,
    0x40, 0x00, 0x08, 0x61, 0x4a, 0xf6, 0xaa, 0x20, 0x1b, 0x4a, 0x00, 0xe0,
    0x10, 0x60, 0xcb, 0x68, 0xdb, 0x07, 0xfb, 0xd1, 0x08, 0x69, 0x20, 0xf0,
    0x02, 0x00, 0x08, 0x61, 0x00, 0x20, 0x70, 0x47, 0x10, 0xb5, 0xc9, 0x1c,
    0x21, 0xf0, 0x03, 0x01, 0x10, 0x4b, 0x19, 0xe0, 0x1c, 0x69, 0x44, 0xf0,
    0x01, 0x04, 0x1c, 0x61, 0x14, 0x68, 0x04, 0x60, 0xdc, 0x68, 0xe4, 0x07,
    0xfc, 0xd1, 0x1c, 0x69, 0x24, 0xf0, 0x01, 0x04, 0x1c, 0x61, 0xdc, 0x68,
    0x14, 0xf0, 0x14, 0x0f, 0x05, 0xd0, 0xd8, 0x68, 0x40, 0xf0, 0x14, 0x00,
    0xd8, 0x60, 0x01, 0x20, 0x10, 0xbd, 0x00, 0x1d, 0x12, 0x1d, 0x09, 0x1f,
    0x00, 0x29, 0xe3, 0xd1, 0x00, 0x20, 0x10, 0xbd, 0x04, 0x00, 0x00, 0x00,
    0x00, 0x20, 0x02, 0x40, 0x23, 0x01, 0x67, 0x45, 0xab, 0x89, 0xef, 0xcd,
    0x00, 0x30, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

// ---------------------------------------------------------------------------
// 模块状态
// ---------------------------------------------------------------------------
enum {
    TARGET_GD32F303 = 0,
    TARGET_STM32F103 = 1,
};

static int      s_target = TARGET_GD32F303;
static uint32_t s_page_size = 2048;
static bool     s_connected = false;
static bool     s_unlocked = false;
static uint32_t s_dpidr = 0;
static uint32_t s_apidr = 0;
static uint32_t s_last_stat = 0;
static uint32_t s_swd_hz = 8000000;

// ---------------------------------------------------------------------------
// 原始 SWD 传输（调用时必须持有核心锁）
// ---------------------------------------------------------------------------
static bool swd_wr(uint8_t req, uint32_t val) {
    // 像 DAP 核心一样在收到 WAIT 时重试：目标的 flash 控制器可能忙，
    // 在处理完当前编程/擦除前一直返回 WAIT。
    for (int i = 0; i < 100; i++) {
        uint8_t ack = SWD_Transfer(req, &val);
        if (ack == DAP_TRANSFER_OK) {
            return true;
        }
        if (ack != DAP_TRANSFER_WAIT) {
            return false;
        }
    }
    return false;
}

static bool swd_rd(uint8_t req, uint32_t *val) {
    for (int i = 0; i < 100; i++) {
        uint8_t ack = SWD_Transfer(req, val);
        if (ack == DAP_TRANSFER_OK) {
            return true;
        }
        if (ack != DAP_TRANSFER_WAIT) {
            return false;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// AP（MEM-AP）访问。SELECT 保持 APSEL=0、bank 0（CSW/TAR/DRW）。
// ---------------------------------------------------------------------------
static bool ap_set_csw(uint32_t csw) {
    return swd_wr(SWD_AP_CSW_WR, csw);
}

// 向 AHB 地址写入一个 32 位字（必须启用单次访问 CSW）。
static bool ap_write32(uint32_t addr, uint32_t val) {
    if (!swd_wr(SWD_AP_TAR_WR, addr)) {
        return false;
    }
    return swd_wr(SWD_AP_DRW_WR, val);
}

// 从 AHB 地址读取一个 32 位字。写 TAR 后的第一次 DRW 读返回的是
// posted/过期值，所以第二次读才得到真实数据。
static bool ap_read32(uint32_t addr, uint32_t *val) {
    uint32_t dummy;
    if (!swd_wr(SWD_AP_TAR_WR, addr)) {
        return false;
    }
    if (!swd_rd(SWD_AP_DRW_RD, &dummy)) {
        return false;
    }
    return swd_rd(SWD_AP_DRW_RD, val);
}

// 读取 AP IDR（SELECT bank 0xF）并恢复 bank 0。
static bool ap_read_idr(uint32_t *idr) {
    uint32_t dummy;
    if (!swd_wr(SWD_DP_SELECT_WR, 0x000000F0U)) {
        return false;
    }
    if (!swd_rd(SWD_AP_DRW_RD, &dummy)) {
        return false;
    }
    bool ok = swd_rd(SWD_AP_DRW_RD, idr);
    swd_wr(SWD_DP_SELECT_WR, 0x00000000U);
    return ok;
}
// MEM-AP 的 TAR 自动递增在页边界回卷（GD32F303 上观察约为 4 KiB）。
// 按 1 KiB 分块读取：这样不会跨过回卷边界，也能保持栈缓冲区较小。
#define AP_READ_CHUNK_BYTES 1024U
#define AP_READ_CHUNK_WORDS (AP_READ_CHUNK_BYTES / 4U)

// 使用 TAR 自动递增读取一块 32 位字。调用者需保证该块位于一个 1 KiB
// 对齐区域内。TAR 写入后的第一次 AP 读是 posted（过期）结果；之后每次
// AP 读返回前一个字。最后一个字用 DP RDBUFF 获取，这样该块不会在末尾
// 额外发出一次 AP 读。
static bool ap_read_chunk_auto(uint32_t addr, uint32_t *dst, size_t nwords) {
    if (nwords == 0 || nwords > AP_READ_CHUNK_WORDS || (addr & 3U) != 0) {
        return false;
    }
    if ((addr & (AP_READ_CHUNK_BYTES - 1U)) + nwords * 4U > AP_READ_CHUNK_BYTES) {
        return false;
    }
    ap_set_csw(CSW_WORD_AUTO);
    bool ok = swd_wr(SWD_AP_TAR_WR, addr);
    uint32_t dummy = 0;
    if (ok) {
        ok = swd_rd(SWD_AP_DRW_RD, &dummy);
    }
    for (size_t i = 0; ok && (i + 1U) < nwords; i++) {
        ok = swd_rd(SWD_AP_DRW_RD, &dst[i]);
    }
    if (ok) {
        ok = swd_rd(SWD_DP_RDBUFF_RD, &dst[nwords - 1U]);
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// ---------------------------------------------------------------------------
// 核心调试寄存器访问（通过 AHB-AP 访问 SCS）与 FLM 执行
// ---------------------------------------------------------------------------
#define DCRSR_ADDR         0xE000EDF4U
#define DCRDR_ADDR         0xE000EDF8U
#define DHCSR_S_REGRDY     0x00010000U
#define DCRSR_WnR          0x00010000U
#define REG_R0             0U
#define REG_R1             1U
#define REG_R2             2U
#define REG_R9             9U
#define REG_SP             13U
#define REG_LR             14U
#define REG_PC             15U
#define REG_xPSR           16U
#define XPSR_THUMB         0x01000000U

// 通过 DCRSR/DCRDR 写入一个内核寄存器。
static bool core_reg_write(uint32_t reg, uint32_t val) {
    ap_set_csw(CSW_WORD_DBG);
    // Cortex-M：先把数据写到 DCRDR，再写 DCRSR（选择 + REGWnR）；
    // 写 DCRSR 才会触发实际传输。
    bool ok = ap_write32(DCRDR_ADDR, val) && ap_write32(DCRSR_ADDR, reg | DCRSR_WnR);
    uint32_t dhcsr = 0;
    if (ok) {
        for (int i = 0; i < 1000; i++) {
            if (!ap_read32(DHCSR_ADDR, &dhcsr)) { ok = false; break; }
            if (dhcsr & DHCSR_S_REGRDY) { break; }
        }
        ok = ok && (dhcsr & DHCSR_S_REGRDY);
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// 通过 DCRSR/DCRDR 读取一个内核寄存器。
static bool core_reg_read(uint32_t reg, uint32_t *val) {
    ap_set_csw(CSW_WORD_DBG);
    bool ok = ap_write32(DCRSR_ADDR, reg);
    uint32_t dhcsr = 0;
    if (ok) {
        for (int i = 0; i < 1000; i++) {
            if (!ap_read32(DHCSR_ADDR, &dhcsr)) { ok = false; break; }
            if (dhcsr & DHCSR_S_REGRDY) { break; }
        }
    }
    if (ok && (dhcsr & DHCSR_S_REGRDY)) {
        ok = ap_read32(DCRDR_ADDR, val);
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// 通过 DHCSR 停止内核并等待 S_HALT。
static bool core_halt_locked(void) {
    ap_set_csw(CSW_WORD_DBG);
    bool ok = ap_write32(DHCSR_ADDR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
    uint32_t dhcsr = 0;
    if (ok) {
        for (int i = 0; i < 1000; i++) {
            if (!ap_read32(DHCSR_ADDR, &dhcsr)) { ok = false; break; }
            if (dhcsr & DHCSR_S_HALT) { break; }
        }
        ok = ok && (dhcsr & DHCSR_S_HALT);
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// 为运行 FLM 例程恢复内核。屏蔽 PendSV/SysTick/外部中断：
// 目标应用使用 1 ms SysTick 以及 DMA/USART 中断，如果在重新编程
// 第 0 页（向量表）期间触发中断，FLM 执行会卡死。
static bool core_resume_locked(void) {
    ap_set_csw(CSW_WORD_DBG);
    // 先在内核 halted 时设置 C_MASKINTS，再在保持该位的同时清除 C_HALT。
    // 某些内核在把 C_MASKINTS 与 halt->run 转换一起写入时会忽略它。
    bool ok = ap_write32(DHCSR_ADDR,
        DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT | DHCSR_C_MASKINTS);
    if (ok) {
        ok = ap_write32(DHCSR_ADDR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_MASKINTS);
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// FLM 例程停止后清除 C_MASKINTS，这样之后让目标运行/复位时
// 不会继续屏蔽应用中断。
static bool core_clear_maskints_locked(void) {
    ap_set_csw(CSW_WORD_DBG);
    bool ok = ap_write32(DHCSR_ADDR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// 等待内核停止（FLM 例程返回后停在 BKPT 处）。
static bool core_wait_halted(uint32_t timeout_ms) {
    ap_set_csw(CSW_WORD_DBG);
    uint32_t t0 = mp_hal_ticks_ms();
    uint32_t dhcsr = 0;
    bool ok = false;
    for (;;) {
        if (!ap_read32(DHCSR_ADDR, &dhcsr)) { break; }
        if (dhcsr & DHCSR_S_HALT) { ok = true; break; }
        if (mp_hal_ticks_ms() - t0 > timeout_ms) { break; }
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// 将 FLM blob（BKPT 头 + 代码 + 数据）写入目标 SRAM。
static bool flm_load_locked(void) {
    ap_set_csw(CSW_WORD_AUTO);
    bool ok = swd_wr(SWD_AP_TAR_WR, FLM_LOAD_ADDR);
    size_t n = sizeof(s_flm_blob) / 4;
    for (size_t i = 0; i < n && ok; i++) {
        uint32_t w = (uint32_t)s_flm_blob[i * 4]
                   | ((uint32_t)s_flm_blob[i * 4 + 1] << 8)
                   | ((uint32_t)s_flm_blob[i * 4 + 2] << 16)
                   | ((uint32_t)s_flm_blob[i * 4 + 3] << 24);
        ok = swd_wr(SWD_AP_DRW_WR, w);
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

// 调用一个 FLM 例程。设置 PC/r0-r3（init 时还设置 r9/SP/xPSR），
// LR = BKPT 头，恢复运行，等待内核停止，并返回 r0 结果。
static int flm_call(uint32_t pc, uint32_t r0, uint32_t r1, uint32_t r2, bool init) {
    if (!core_reg_write(REG_PC, pc | 1)) { return -1; }
    if (!core_reg_write(REG_R0, r0)) { return -1; }
    if (!core_reg_write(REG_R1, r1)) { return -1; }
    if (!core_reg_write(REG_R2, r2)) { return -1; }
    if (init) {
        if (!core_reg_write(REG_R9, FLM_CODE_ADDR + FLM_OFF_PRG_DATA)) { return -1; }
        if (!core_reg_write(REG_SP, FLM_STACK_ADDR)) { return -1; }
        if (!core_reg_write(REG_xPSR, XPSR_THUMB)) { return -1; }
    }
    if (!core_reg_write(REG_LR, FLM_LOAD_ADDR | 1)) { return -1; }
    if (!core_resume_locked()) { return -1; }
    if (!core_wait_halted(15000)) { return -1; }
    if (!core_clear_maskints_locked()) { return -1; }
    uint32_t ret;
    if (!core_reg_read(REG_R0, &ret)) { return -1; }
    return (int)ret;
}

// 运行 FLM Init(adr, clk, fnc)。它保存设备基址、将 FMC_WS 置 0 并解锁
// FMC。之后恢复 2 个等待周期（目标运行在 120 MHz），
// 使直接校验/读取路径保持正确。
static bool flm_run_init_locked(void) {
    return flm_call(FLM_CODE_ADDR + FLM_OFF_INIT, 0x08000000U, 8000000U, 1U, true) == 0;
}

// 使用自动递增将字节缓冲区（len 为 4 的倍数）写入 SRAM。
static bool ap_write_bytes(uint32_t addr, const uint8_t *data, size_t len) {
    ap_set_csw(CSW_WORD_AUTO);
    bool ok = swd_wr(SWD_AP_TAR_WR, addr);
    size_t n = len / 4;
    for (size_t i = 0; i < n && ok; i++) {
        uint32_t w = (uint32_t)data[i * 4]
                   | ((uint32_t)data[i * 4 + 1] << 8)
                   | ((uint32_t)data[i * 4 + 2] << 16)
                   | ((uint32_t)data[i * 4 + 3] << 24);
        ok = swd_wr(SWD_AP_DRW_WR, w);
    }
    ap_set_csw(CSW_WORD_SINGLE);
    return ok;
}

static bool flm_erase_all_locked(void) {
    return flm_call(FLM_CODE_ADDR + FLM_OFF_ERASECHIP, 0, 0, 0, false) == 0;
}

static bool flm_erase_sector_locked(uint32_t addr) {
    return flm_call(FLM_CODE_ADDR + FLM_OFF_ERASESECTOR, addr, 0, 0, false) == 0;
}

// 通过 FLM ProgramPage() 编程一页（<= FLM_PAGE_SIZE 字节）。
static bool flm_program_page_locked(uint32_t addr, const uint8_t *data, size_t len) {
    if (!ap_write_bytes(FLM_BUFFER_ADDR, data, len)) {
        return false;
    }
    return flm_call(FLM_CODE_ADDR + FLM_OFF_PROGRAMPAGE, addr, (uint32_t)len, FLM_BUFFER_ADDR, false) == 0;
}


// ---------------------------------------------------------------------------
// SWD 连接序列
// ---------------------------------------------------------------------------
static void swd_line_reset(void) {
    static const uint8_t ones[7] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    static const uint8_t zeros[1] = { 0x00 };
    SWJ_Sequence(51, ones);   // 在 SWDIO 为高时输出至少 50 个 SWCLK
    SWJ_Sequence(8, zeros);   // 空闲
}

// SWJ-DP 协议选择。单纯的 SWD line reset 无法切换当前处于 JTAG 模式的
// 目标。这些序列与 pyOCD 使用的相同：先使用已弃用的 ADIv5 JTAG-to-SWD
// 切换，再使用 dormant-state 回退，以兼容要求 ADIv5.2 序列的 SWJ-DP
// 实现。
static void swj_line_reset_hi(void) {
    static const uint8_t ones[7] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    SWJ_Sequence(51, ones);
}

static void swj_idle(void) {
    static const uint8_t zeros[1] = { 0x00 };
    SWJ_Sequence(2, zeros);
}

static void swj_switch_to_swd(void) {
    static const uint8_t jtag_to_swd[2] = { 0x9E, 0xE7 };   // 0xE79E，低位先发
    swj_line_reset_hi();
    SWJ_Sequence(16, jtag_to_swd);
    swj_line_reset_hi();
    swj_idle();
}

static void swj_switch_to_swd_dormant(void) {
    // JTAG->dormant（0x33BBBBBA 的 39 位）、selection alert（136 位）、
    // SWD 激活码（0x01A0 的 12 位）、line reset、idle。
    static const uint8_t jtag_to_dormant[5] = { 0xBA, 0xBB, 0xBB, 0x33, 0x00 };
    static const uint8_t selection_alert[17] = {
        0xFF, 0x92, 0xF3, 0x09, 0x62, 0x95, 0x2D, 0x85, 0x86,
        0xE9, 0xAF, 0xDD, 0xE3, 0xA2, 0x0E, 0xBC, 0x19,
    };
    static const uint8_t swd_activation[2] = { 0xA0, 0x01 };
    swj_line_reset_hi();
    SWJ_Sequence(39, jtag_to_dormant);
    SWJ_Sequence(136, selection_alert);
    SWJ_Sequence(12, swd_activation);
    swj_line_reset_hi();
    swj_idle();
}

static bool swd_read_dpidr(uint32_t *dpidr) {
    for (int i = 0; i < 4; i++) {
        uint32_t v;
        if (swd_rd(SWD_DP_DPIDR_RD, &v)) {
            *dpidr = v;
            return true;
        }
        swd_line_reset();
    }
    return false;
}

static bool swd_power_up(void) {
    uint32_t v;
    if (!swd_wr(SWD_DP_CTRL_WR, DP_CTRL_CDBGPWRUPREQ | DP_CTRL_CSYSPWRUPREQ)) {
        return false;
    }
    for (int i = 0; i < 100; i++) {
        if (!swd_rd(SWD_DP_CTRL_RD, &v)) {
            return false;
        }
        if ((v & (DP_CTRL_CDBGPWRUPACK | DP_CTRL_CSYSPWRUPACK)) ==
            (DP_CTRL_CDBGPWRUPACK | DP_CTRL_CSYSPWRUPACK)) {
            return true;
        }
    }
    return false;
}

// 通过 DAP 核心配置 SWD 引脚（PORT_SWD_SETUP）并启动 DP。
// 当 DPIDR/APIDR 可读时返回 true。
static bool of_connect_locked(void) {
    // 先尝试普通的 SWD line reset（已处于 SWD 模式时的快速路径）。
    bool ok = swd_read_dpidr(&s_dpidr);
    if (!ok) {
        // 目标可能处于 JTAG 模式；先试 JTAG->SWD，再试 dormant 回退。
        swj_switch_to_swd();
        ok = swd_read_dpidr(&s_dpidr);
    }
    if (!ok) {
        swj_switch_to_swd_dormant();
        ok = swd_read_dpidr(&s_dpidr);
    }
    if (!ok) {
        return false;
    }
    if (!swd_power_up()) {
        return false;
    }
    ap_set_csw(CSW_WORD_SINGLE);
    ap_read_idr(&s_apidr);
    s_connected = true;
    return true;
}

// 确保核心已初始化且 SWD 端口已配置；不获取互斥锁（可在初始化路径中调用）。
static void of_prepare(void) {
    dap_core_init_once();
    // DAP_Setup() 不配置引脚；由 DAP_Connect(PORT_SWD) 配置。
    uint8_t req[2] = { ID_DAP_Connect, DAP_PORT_SWD };
    uint8_t resp[4] = { 0, 0, 0, 0 };
    dap_process_packet(req, resp, sizeof(resp));
    if (s_swd_hz != 0 && s_swd_hz != DAP_DEFAULT_SWJ_CLOCK) {
        uint8_t creq[5] = {
            ID_DAP_SWJ_Clock,
            (uint8_t)(s_swd_hz & 0xff), (uint8_t)((s_swd_hz >> 8) & 0xff),
            (uint8_t)((s_swd_hz >> 16) & 0xff), (uint8_t)((s_swd_hz >> 24) & 0xff),
        };
        uint8_t cresp[4] = { 0, 0, 0, 0 };
        dap_process_packet(creq, cresp, sizeof(cresp));
    }
}

// ---------------------------------------------------------------------------
// Flash 控制器辅助函数（调用时持有核心锁）
// ---------------------------------------------------------------------------
static bool flash_wait(uint32_t timeout_ms) {
    uint32_t t0 = mp_hal_ticks_ms();
    for (;;) {
        if (!ap_read32(FLASH_STAT, &s_last_stat)) {
            return false;
        }
        if (!(s_last_stat & FLASH_STAT_BUSY)) {
            return (s_last_stat & FLASH_ERR_MASK) == 0;
        }
        if (mp_hal_ticks_ms() - t0 > timeout_ms) {
            return false;
        }
    }
}

static bool flash_unlock_locked(void) {
    uint32_t ctl;
    if (ap_read32(FLASH_CTL, &ctl) && (ctl & FLASH_CTL_LK) == 0) {
        s_unlocked = true;
        return true;
    }
    if (!ap_write32(FLASH_KEY, UNLOCK_KEY0)) {
        return false;
    }
    if (!ap_write32(FLASH_KEY, UNLOCK_KEY1)) {
        return false;
    }
    s_unlocked = true;
    return true;
}

static bool flash_relock_locked(void) {
    uint32_t ctl;
    if (ap_read32(FLASH_CTL, &ctl)) {
        ap_write32(FLASH_CTL, ctl | FLASH_CTL_LK);
    }
    s_unlocked = false;
    return true;
}

static bool flash_erase_all_locked(void) {
    if (!ap_write32(FLASH_CTL, FLASH_CTL_MER)) {
        return false;
    }
    if (!ap_write32(FLASH_CTL, FLASH_CTL_MER | FLASH_CTL_START)) {
        return false;
    }
    bool ok = flash_wait(30000);
    ap_write32(FLASH_CTL, 0);
    return ok;
}

static bool flash_erase_page_locked(uint32_t addr) {
    if (!ap_write32(FLASH_CTL, FLASH_CTL_PER)) {
        return false;
    }
    if (!ap_write32(FLASH_ADDR, addr)) {
        return false;
    }
    if (!ap_write32(FLASH_CTL, FLASH_CTL_PER | FLASH_CTL_START)) {
        return false;
    }
    bool ok = flash_wait(3000);
    ap_write32(FLASH_CTL, 0);
    return ok;
}

static bool flash_program_word_locked(uint32_t addr, uint32_t word) {
    if (!ap_write32(FLASH_CTL, FLASH_CTL_PG)) {
        return false;
    }
    if (!ap_write32(addr, word)) {
        return false;
    }
    bool ok = flash_wait(100);
    ap_write32(FLASH_CTL, 0);
    return ok;
}

static bool flash_program_half_locked(uint32_t addr, uint16_t hw) {
    // FMC_CTL/FMC_STAT 是 32 位访问，因此对它们保持字访问 CSW。
    if (!ap_write32(FLASH_CTL, FLASH_CTL_PG)) {
        return false;
    }
    // 只有 flash 数据写入使用 16 位半字访问。
    ap_set_csw(CSW_HALF_SINGLE);
    bool ok1 = swd_wr(SWD_AP_TAR_WR, addr);
    bool ok2 = ok1 && swd_wr(SWD_AP_DRW_WR, hw);
    ap_set_csw(CSW_WORD_SINGLE);
    if (!ok2) {
        ap_write32(FLASH_CTL, 0);
        return false;
    }
    bool ok = flash_wait(100);
    ap_write32(FLASH_CTL, 0);
    return ok;
}

// ---------------------------------------------------------------------------
// PLL 初始化（可选，尽力而为）。除非调用者覆盖 hxtal_mhz，
// 否则假定晶振为 8 MHz。默认关闭：复位时钟（IRC8M）加零等待周期
// 是 GigaDevice FLM 本身使用的、经过验证的安全路径。
// ---------------------------------------------------------------------------
static bool gd32f303_pll_locked(uint32_t hxtal_mhz) {
    // 由外部晶振得到 120 MHz：PLLMF = 120/hxtal - 2。
    uint32_t pllmf = 120 / hxtal_mhz;
    if (pllmf < 2) {
        return false;
    }
    pllmf -= 2;
    if (pllmf > 0x3F) {
        return false;
    }

    // 1. 使能 HXTAL。
    uint32_t v;
    if (!ap_read32(RCU_CTL, &v)) {
        return false;
    }
    if (!ap_write32(RCU_CTL, v | RCU_CTL_HXTALEN)) {
        return false;
    }
    uint32_t t0 = mp_hal_ticks_ms();
    for (;;) {
        if (!ap_read32(RCU_CTL, &v)) {
            return false;
        }
        if (v & RCU_CTL_HXTALSTB) {
            break;
        }
        if (mp_hal_ticks_ms() - t0 > 2000) {
            return false;
        }
    }

    // 2. 为 120 MHz 设置 Flash 等待周期。
    if (!ap_read32(FLASH_WS, &v)) {
        return false;
    }
    ap_write32(FLASH_WS, (v & ~0x7U) | 2U);

    // 3. 配置 PLL：HXTAL 来源、PLLMF、AHB/1、APB1/2、APB2/1。
    uint32_t cfg0 = RCU_CFG0_PLLSEL | ((pllmf & 0x0F) << 18) | ((pllmf & 0x30) << 25) | (4U << 8);
    if (!ap_write32(RCU_CFG0, cfg0)) {
        return false;
    }

    // 4. 使能 PLL，等待锁定。
    if (!ap_read32(RCU_CTL, &v)) {
        return false;
    }
    if (!ap_write32(RCU_CTL, v | RCU_CTL_PLLEN)) {
        return false;
    }
    t0 = mp_hal_ticks_ms();
    for (;;) {
        if (!ap_read32(RCU_CTL, &v)) {
            return false;
        }
        if (v & RCU_CTL_PLLSTB) {
            break;
        }
        if (mp_hal_ticks_ms() - t0 > 2000) {
            return false;
        }
    }

    // 5. 将系统时钟切换到 PLL。
    if (!ap_read32(RCU_CFG0, &cfg0)) {
        return false;
    }
    cfg0 = (cfg0 & ~RCU_CFG0_SCS_MASK) | RCU_CFG0_SCS_PLL;
    if (!ap_write32(RCU_CFG0, cfg0)) {
        return false;
    }
    t0 = mp_hal_ticks_ms();
    for (;;) {
        if (!ap_read32(RCU_CFG0, &v)) {
            return false;
        }
        if ((v & RCU_CFG0_SCSS_PLL) == RCU_CFG0_SCSS_PLL) {
            return true;
        }
        if (mp_hal_ticks_ms() - t0 > 2000) {
            return false;
        }
    }
}

static bool stm32f103_pll_locked(uint32_t hxtal_mhz) {
    // 由外部晶振得到 72 MHz：PLLMUL = 72/hxtal（字段 0b0111 = x9）。
    uint32_t mul = 72 / hxtal_mhz;
    if (mul < 2 || mul > 16) {
        return false;
    }
    uint32_t pllmul = mul - 2;   // 字段值：x2 == 0，x9 == 7，x16 == 14

    // 1. 使能 HSE。
    uint32_t v;
    if (!ap_read32(RCU_CTL, &v)) {
        return false;
    }
    if (!ap_write32(RCU_CTL, v | RCU_CTL_HXTALEN)) {
        return false;
    }
    uint32_t t0 = mp_hal_ticks_ms();
    for (;;) {
        if (!ap_read32(RCU_CTL, &v)) {
            return false;
        }
        if (v & RCU_CTL_HXTALSTB) {
            break;
        }
        if (mp_hal_ticks_ms() - t0 > 2000) {
            return false;
        }
    }

    // 2. Flash 延迟 = 2 个等待周期（48..72 MHz）。
    if (!ap_read32(FLASH_WS, &v)) {
        return false;
    }
    ap_write32(FLASH_WS, (v & ~0x7U) | 2U);

    // 3. 配置 PLL：HSE 来源、PLLMUL、APB1/2、APB2/1。
    uint32_t cfgr = RCU_CFG0_PLLSEL | ((pllmul & 0x0F) << 18) | (4U << 8);
    if (!ap_write32(RCU_CFG0, cfgr)) {
        return false;
    }

    // 4. 使能 PLL，等待锁定。
    if (!ap_read32(RCU_CTL, &v)) {
        return false;
    }
    if (!ap_write32(RCU_CTL, v | RCU_CTL_PLLEN)) {
        return false;
    }
    t0 = mp_hal_ticks_ms();
    for (;;) {
        if (!ap_read32(RCU_CTL, &v)) {
            return false;
        }
        if (v & RCU_CTL_PLLSTB) {
            break;
        }
        if (mp_hal_ticks_ms() - t0 > 2000) {
            return false;
        }
    }

    // 5. 将系统时钟切换到 PLL。
    if (!ap_read32(RCU_CFG0, &cfgr)) {
        return false;
    }
    cfgr = (cfgr & ~RCU_CFG0_SCS_MASK) | RCU_CFG0_SCS_PLL;
    if (!ap_write32(RCU_CFG0, cfgr)) {
        return false;
    }
    t0 = mp_hal_ticks_ms();
    for (;;) {
        if (!ap_read32(RCU_CFG0, &v)) {
            return false;
        }
        if ((v & RCU_CFG0_SCSS_PLL) == RCU_CFG0_SCSS_PLL) {
            return true;
        }
        if (mp_hal_ticks_ms() - t0 > 2000) {
            return false;
        }
    }
}

// ---------------------------------------------------------------------------
// Python 接口
// ---------------------------------------------------------------------------
static mp_obj_t of_connect(void) {
    of_prepare();
    dap_core_lock();
    bool ok = of_connect_locked();
    dap_core_unlock();
    if (!ok) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("SWD connect failed"));
    }
    return MP_OBJ_NEW_SMALL_INT((mp_int_t)s_dpidr);
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_connect_obj, of_connect);

static mp_obj_t of_id(void) {
    mp_obj_t t[2] = {
        MP_OBJ_NEW_SMALL_INT((mp_int_t)s_dpidr),
        MP_OBJ_NEW_SMALL_INT((mp_int_t)s_apidr),
    };
    return mp_obj_new_tuple(2, t);
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_id_obj, of_id);

static mp_obj_t of_halt(void) {
    of_prepare();
    dap_core_lock();
    bool ok = false;
    if (of_connect_locked()) {
        ap_set_csw(CSW_WORD_DBG);
        if (ap_write32(DHCSR_ADDR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT)) {
            uint32_t dhcsr;
            for (int i = 0; i < 1000; i++) {
                if (ap_read32(DHCSR_ADDR, &dhcsr) && (dhcsr & DHCSR_S_HALT)) {
                    ok = true;
                    break;
                }
            }
        }
        ap_set_csw(CSW_WORD_SINGLE);
    }
    dap_core_unlock();
    return mp_obj_new_bool(ok);
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_halt_obj, of_halt);

static mp_obj_t of_hold_reset(void) {
    of_prepare();
    PIN_nRESET_OUT(0);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_hold_reset_obj, of_hold_reset);

static mp_obj_t of_release_reset(void) {
    of_prepare();
    PIN_nRESET_OUT(1);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_release_reset_obj, of_release_reset);

static mp_obj_t of_reset_run(void) {
    of_prepare();
    PIN_nRESET_OUT(0);
    mp_hal_delay_ms(5);
    PIN_nRESET_OUT(1);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_reset_run_obj, of_reset_run);

static mp_obj_t of_init(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_target, ARG_pll, ARG_hxtal_mhz, ARG_swd_hz, ARG_page_size };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_target, MP_ARG_OBJ, {.u_obj = MP_ROM_QSTR(MP_QSTR_gd32f303)} },
        { MP_QSTR_pll, MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_hxtal_mhz, MP_ARG_INT, {.u_int = 8} },
        { MP_QSTR_swd_hz, MP_ARG_INT, {.u_int = 8000000} },
        { MP_QSTR_page_size, MP_ARG_INT, {.u_int = 2048} },
    };
    mp_arg_val_t args[5];
    mp_arg_parse_all(n_args, pos_args, kw_args, 5, allowed_args, args);

    const char *target = mp_obj_str_get_str(args[ARG_target].u_obj);
    if (strncmp(target, "stm32", 5) == 0) {
        s_target = TARGET_STM32F103;
    } else if (strncmp(target, "gd32", 4) == 0) {
        s_target = TARGET_GD32F303;
    } else {
        mp_raise_ValueError(MP_ERROR_TEXT("unknown target"));
    }
    s_page_size = (uint32_t)args[ARG_page_size].u_int;
    s_swd_hz = (uint32_t)args[ARG_swd_hz].u_int;

    of_prepare();
    dap_core_lock();
    bool ok = of_connect_locked();
    if (ok && args[ARG_pll].u_bool) {
        uint32_t hxtal = (uint32_t)args[ARG_hxtal_mhz].u_int;
        if (s_target == TARGET_STM32F103) {
            ok = stm32f103_pll_locked(hxtal);
        } else {
            ok = gd32f303_pll_locked(hxtal);
        }
        // PLL 切换后重新建立 CSW。
        ap_set_csw(CSW_WORD_SINGLE);
    }
    if (ok) {
        ok = core_halt_locked() && flm_load_locked() && flm_run_init_locked();
    }
    dap_core_unlock();
    return mp_obj_new_bool(ok);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(of_init_obj, 0, of_init);

static mp_obj_t of_unlock(void) {
    of_prepare();
    dap_core_lock();
    bool ok = flash_unlock_locked();
    dap_core_unlock();
    return mp_obj_new_bool(ok);
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_unlock_obj, of_unlock);

static mp_obj_t of_relock(void) {
    of_prepare();
    dap_core_lock();
    flash_relock_locked();
    dap_core_unlock();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_relock_obj, of_relock);

static mp_obj_t of_erase_all(void) {
    of_prepare();
    dap_core_lock();
    flash_unlock_locked();
    bool ok = flash_erase_all_locked();
    dap_core_unlock();
    return mp_obj_new_bool(ok);
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_erase_all_obj, of_erase_all);

static mp_obj_t of_erase_page(mp_obj_t addr_in) {
    uint32_t addr = mp_obj_get_int(addr_in);
    if (addr & (s_page_size - 1)) {
        mp_raise_ValueError(MP_ERROR_TEXT("addr not page aligned"));
    }
    of_prepare();
    dap_core_lock();
    flash_unlock_locked();
    bool ok = flash_erase_page_locked(addr);
    dap_core_unlock();
    return mp_obj_new_bool(ok);
}
static MP_DEFINE_CONST_FUN_OBJ_1(of_erase_page_obj, of_erase_page);

static mp_obj_t of_program(mp_obj_t addr_in, mp_obj_t data_in) {
    uint32_t addr = mp_obj_get_int(addr_in);
    mp_buffer_info_t buf;
    mp_get_buffer_raise(data_in, &buf, MP_BUFFER_READ);
    const uint8_t *p = buf.buf;
    size_t len = buf.len;

    uint32_t width = (s_target == TARGET_STM32F103) ? 2 : 4;
    if (addr & (width - 1)) {
        mp_raise_ValueError(MP_ERROR_TEXT("addr not aligned"));
    }
    if (len & (width - 1)) {
        mp_raise_ValueError(MP_ERROR_TEXT("data length not aligned"));
    }

    of_prepare();
    dap_core_lock();
    bool ok = flash_unlock_locked();
    for (size_t off = 0; off < len && ok; off += FLM_PAGE_SIZE) {
        size_t chunk = (len - off < FLM_PAGE_SIZE) ? (len - off) : FLM_PAGE_SIZE;
        ok = flm_program_page_locked(addr + off, p + off, chunk);
    }
    dap_core_unlock();

    if (!ok) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("flash program failed"));
    }
    return MP_OBJ_NEW_SMALL_INT((mp_int_t)len);
}
static MP_DEFINE_CONST_FUN_OBJ_2(of_program_obj, of_program);

static mp_obj_t of_verify(mp_obj_t addr_in, mp_obj_t data_in) {
    uint32_t addr = mp_obj_get_int(addr_in);
    mp_buffer_info_t buf;
    mp_get_buffer_raise(data_in, &buf, MP_BUFFER_READ);
    const uint8_t *p = buf.buf;
    size_t len = buf.len;

    uint32_t width = (s_target == TARGET_STM32F103) ? 2 : 4;
    if (len & (width - 1)) {
        mp_raise_ValueError(MP_ERROR_TEXT("data length not aligned"));
    }

    of_prepare();
    dap_core_lock();

    bool ok = true;
    size_t n = len / width;
    if (width == 4) {
        // 使用 TAR 自动递增批量读取完整的字，按 1 KiB 分块。
        // 单个很长的自动递增块读会在 MEM-AP 页边界回卷，越过边界后
        // 返回错误数据。
        uint32_t tmp[AP_READ_CHUNK_WORDS];
        size_t done = 0;
        while (ok && done < n) {
            uint32_t a = addr + (uint32_t)done * 4U;
            size_t page_off = a & (AP_READ_CHUNK_BYTES - 1U);
            size_t room_words = (AP_READ_CHUNK_BYTES - page_off) / 4U;
            size_t chunk = n - done;
            if (chunk > room_words) {
                chunk = room_words;
            }
            if (!ap_read_chunk_auto(a, tmp, chunk)) {
                ok = false;
                break;
            }
            for (size_t i = 0; i < chunk; i++) {
                const uint8_t *q = p + (done + i) * 4U;
                uint32_t expect = (uint32_t)q[0]
                                | ((uint32_t)q[1] << 8)
                                | ((uint32_t)q[2] << 16)
                                | ((uint32_t)q[3] << 24);
                if (tmp[i] != expect) {
                    ok = false;
                }
            }
            done += chunk;
        }
    } else {
        // STM32F103：保留原有的半字路径（未做实机验证）。
        ap_set_csw(CSW_HALF_SINGLE);
        for (size_t i = 0; i < n && ok; i++) {
            uint32_t v;
            uint32_t dummy;
            if (!swd_wr(SWD_AP_TAR_WR, addr + (uint32_t)i * width)) {
                ok = false;
                break;
            }
            if (!swd_rd(SWD_AP_DRW_RD, &dummy) || !swd_rd(SWD_AP_DRW_RD, &v)) {
                ok = false;
                break;
            }
            uint16_t expect = (uint16_t)(p[i * 2] | (p[i * 2 + 1] << 8));
            if ((uint16_t)v != expect) {
                ok = false;
            }
        }
        ap_set_csw(CSW_WORD_SINGLE);
    }

    dap_core_unlock();
    return mp_obj_new_bool(ok);
}
static MP_DEFINE_CONST_FUN_OBJ_2(of_verify_obj, of_verify);

static mp_obj_t of_read(mp_obj_t addr_in, mp_obj_t n_in) {
    uint32_t addr = mp_obj_get_int(addr_in);
    mp_int_t nbytes = mp_obj_get_int(n_in);
    if (nbytes <= 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("n must be > 0"));
    }
    uint32_t width = (s_target == TARGET_STM32F103) ? 2 : 4;
    if (nbytes & (width - 1)) {
        mp_raise_ValueError(MP_ERROR_TEXT("n not aligned"));
    }
    size_t n = (size_t)nbytes / width;

    vstr_t vstr;
    vstr_init_len(&vstr, nbytes);
    uint8_t *out = (uint8_t *)vstr.buf;

    of_prepare();
    dap_core_lock();
    ap_set_csw((s_target == TARGET_STM32F103) ? CSW_HALF_SINGLE : CSW_WORD_SINGLE);
    for (size_t i = 0; i < n; i++) {
        uint32_t v;
        uint32_t dummy;
        if (!swd_wr(SWD_AP_TAR_WR, addr + (uint32_t)i * width) ||
            !swd_rd(SWD_AP_DRW_RD, &dummy) ||
            !swd_rd(SWD_AP_DRW_RD, &v)) {
            v = 0;
        }
        if (s_target == TARGET_STM32F103) {
            out[i * 2] = (uint8_t)v;
            out[i * 2 + 1] = (uint8_t)(v >> 8);
        } else {
            out[i * 4] = (uint8_t)v;
            out[i * 4 + 1] = (uint8_t)(v >> 8);
            out[i * 4 + 2] = (uint8_t)(v >> 16);
            out[i * 4 + 3] = (uint8_t)(v >> 24);
        }
    }
    ap_set_csw(CSW_WORD_SINGLE);
    dap_core_unlock();

    return mp_obj_new_bytes_from_vstr(&vstr);
}
static MP_DEFINE_CONST_FUN_OBJ_2(of_read_obj, of_read);

static mp_obj_t of_status(void) {
    mp_obj_t dict = mp_obj_new_dict(8);
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_connected), mp_obj_new_bool(s_connected));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_unlocked), mp_obj_new_bool(s_unlocked));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_target),
        s_target == TARGET_STM32F103 ? MP_ROM_QSTR(MP_QSTR_stm32f103) : MP_ROM_QSTR(MP_QSTR_gd32f303));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_page_size), MP_OBJ_NEW_SMALL_INT(s_page_size));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_swd_hz), MP_OBJ_NEW_SMALL_INT(s_swd_hz));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_dpidr), MP_OBJ_NEW_SMALL_INT(s_dpidr));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_apidr), MP_OBJ_NEW_SMALL_INT(s_apidr));
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(MP_QSTR_last_stat), MP_OBJ_NEW_SMALL_INT(s_last_stat));
    return dict;
}
static MP_DEFINE_CONST_FUN_OBJ_0(of_status_obj, of_status);

static const mp_rom_map_elem_t offline_flash_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_offline_flash) },
    { MP_ROM_QSTR(MP_QSTR_connect), MP_ROM_PTR(&of_connect_obj) },
    { MP_ROM_QSTR(MP_QSTR_id), MP_ROM_PTR(&of_id_obj) },
    { MP_ROM_QSTR(MP_QSTR_init), MP_ROM_PTR(&of_init_obj) },
    { MP_ROM_QSTR(MP_QSTR_halt), MP_ROM_PTR(&of_halt_obj) },
    { MP_ROM_QSTR(MP_QSTR_hold_reset), MP_ROM_PTR(&of_hold_reset_obj) },
    { MP_ROM_QSTR(MP_QSTR_release_reset), MP_ROM_PTR(&of_release_reset_obj) },
    { MP_ROM_QSTR(MP_QSTR_reset_run), MP_ROM_PTR(&of_reset_run_obj) },
    { MP_ROM_QSTR(MP_QSTR_unlock), MP_ROM_PTR(&of_unlock_obj) },
    { MP_ROM_QSTR(MP_QSTR_relock), MP_ROM_PTR(&of_relock_obj) },
    { MP_ROM_QSTR(MP_QSTR_erase_all), MP_ROM_PTR(&of_erase_all_obj) },
    { MP_ROM_QSTR(MP_QSTR_erase_page), MP_ROM_PTR(&of_erase_page_obj) },
    { MP_ROM_QSTR(MP_QSTR_program), MP_ROM_PTR(&of_program_obj) },
    { MP_ROM_QSTR(MP_QSTR_verify), MP_ROM_PTR(&of_verify_obj) },
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&of_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_status), MP_ROM_PTR(&of_status_obj) },
};
static MP_DEFINE_CONST_DICT(offline_flash_module_globals, offline_flash_module_globals_table);

const mp_obj_module_t mp_module_offline_flash = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&offline_flash_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_offline_flash, mp_module_offline_flash);

#endif // MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_DAP
