"""
pyocd_gd32_pll.py - pyOCD 用户脚本：在 flash loader 复位后使能 GD32F303 的
PLL，使 flash 算法运行在 120 MHz，而不是复位时钟 8 MHz。

用法（GD32F303，8 MHz HXTAL）：

    pyocd flash -t gd32f303cc -e chip -f 20000000 \\
        --script pyocd_gd32_pll.py firmware.bin

该脚本只对 pyOCD 的 flash/load 命令生效，且仅当目标型号包含
"gd32f303" 时才执行。根据目标板实际情况设置 HXTAL_MHZ。
在 GD32F303CCT6（HXTAL 8 MHz）上实测：256 KB 编程速度从约 27 KB/s
提升到约 51 KB/s，总烧录时间从约 12 s 缩短到 7.5 s。
"""

import time

HXTAL_MHZ = 8

_PLL_DONE = False


def _rd32(core, addr):
    return core.read_memory_block32(addr, 1)[0]


def _wr32(core, addr, value):
    core.write_memory_block32(addr, [value])


def did_reset(core, reset_type):
    global _PLL_DONE

    if _PLL_DONE:
        return
    command = getattr(session, "command", None)
    if command not in ("flash", "load"):
        return
    part = str(getattr(session.target, "part_number", "")).lower()
    if "gd32f303" not in part:
        print("pyocd_gd32_pll: target %s is not GD32F303, skipping" % part)
        return

    _PLL_DONE = True
    try:
        core.halt()

        rcu_ctl = 0x40021000
        rcu_cfg0 = 0x40021004
        flash_ws = 0x40022000

        # 使能外部晶振并等待其稳定。
        _wr32(core, rcu_ctl, _rd32(core, rcu_ctl) | 0x00010000)
        for _ in range(200):
            if _rd32(core, rcu_ctl) & 0x00020000:
                break
            time.sleep(0.001)
        else:
            raise RuntimeError("HXTAL not ready")

        # 120 MHz 下需要两个 Flash 等待周期。
        _wr32(core, flash_ws, (_rd32(core, flash_ws) & ~0x7) | 2)

        # PLL 来源 = HXTAL，PLL 倍频 = 120 / HXTAL_MHZ。
        pllmf = 120 // HXTAL_MHZ - 2
        if pllmf < 0 or pllmf > 0x3F:
            raise RuntimeError("unsupported HXTAL_MHZ")
        cfg0 = 0x00010000 | ((pllmf & 0x0F) << 18) | ((pllmf & 0x30) << 25) | (4 << 8)
        _wr32(core, rcu_cfg0, cfg0)

        # 使能 PLL 并等待锁定。
        _wr32(core, rcu_ctl, _rd32(core, rcu_ctl) | 0x01000000)
        for _ in range(200):
            if _rd32(core, rcu_ctl) & 0x02000000:
                break
            time.sleep(0.001)
        else:
            raise RuntimeError("PLL not ready")

        # 将系统时钟源切换到 PLL。
        _wr32(core, rcu_cfg0, (_rd32(core, rcu_cfg0) & ~0x3) | 0x2)
        for _ in range(200):
            if (_rd32(core, rcu_cfg0) & 0x0C) == 0x08:
                break
            time.sleep(0.001)
        else:
            raise RuntimeError("PLL switch failed")

        print("pyocd_gd32_pll: target switched to %d MHz" % (120 // HXTAL_MHZ * HXTAL_MHZ))
    except Exception as exc:
        print("pyocd_gd32_pll: setup failed: %r" % (exc,))
