# offline_flash_boot.py — P2 离线 / 多通道烧录调度器。
#
# 当希望探针脱离 PC 自行烧录目标时，把本文件复制到设备上作为 `boot.py`。
# 它有意只做一层薄封装：C 模块 `offline_flash` 负责“如何”驱动目标 flash，
# 本文件只决定“烧什么、用哪些引脚、何时烧”。
#
# 固件镜像放在板载文件系统上，例如 `/firmware.bin`（vfs 分区上的 LittleFS，
# 用 `mpremote cp fw.bin :firmware.bin` 复制），或放在 USB MSC 分区上。
# 将整个镜像读入 RAM（8 MB PSRAM）后一次性交给 C 模块。

import dap
import offline_flash

# ---------------------------------------------------------------------------
# 配置
# ---------------------------------------------------------------------------
AUTO_FLASH = True          # False = 开机不执行，等待 REPL 命令

TARGET = "gd32f303"        # "gd32f303"（按字编程）或 "stm32f103"（按半字编程）
FIRMWARE = "/firmware.bin"  # 要写入的镜像，按目标字宽对齐（4 B / 2 B）
FLASH_BASE = 0x08000000
PLL = False                 # 可选加速；假定 8 MHz 晶振，详见说明
HXTAL_MHZ = 8
SWD_HZ = 8_000_000

# 每个目标板对应一项。swclk/swdio 是探针连接到目标 SWD 的 GPIO；
# reset 是目标 nRST（使用 -1 跳过）。下面的循环会按通道切换引脚并
# 依次烧录。
CHANNELS = [
    {"name": "chan0", "swclk": 10, "swdio": 8, "reset": 6},
    # {"name": "chan1", "swclk": 12, "swdio": 11, "reset": -1},
]


def _led(r, g, b):
    try:
        dap.led(r, g, b)
    except Exception:
        pass


def do_flash(channel):
    """烧录一个通道。成功返回 True。"""
    name = channel["name"]
    print(f"[offline_flash] {name}: connecting on SWCLK={channel['swclk']} "
          f"SWDIO={channel['swdio']}")
    dap.set_pins(swclk=channel["swclk"], swdio=channel["swdio"],
                 reset=channel.get("reset", -1))

    _led(0, 0, 32)                       # 蓝色：忙
    ok = offline_flash.init(target=TARGET, pll=PLL, hxtal_mhz=HXTAL_MHZ,
                            swd_hz=SWD_HZ)
    if not ok:
        print(f"[offline_flash] {name}: init failed: {offline_flash.status()}")
        _led(255, 0, 0)                  # 红色：失败
        return False

    # 通过停止内核（halt）而不是一直拉低 nRESET 来暂停目标：拉低 nRESET 会
    # 门住 AHB-AP，导致 flash 读取返回 0、FMC 写入被忽略。DHCSR halt 可以
    # 停止内核并让总线保持活跃。
    offline_flash.halt()

    with open(FIRMWARE, "rb") as f:
        data = f.read()
    print(f"[offline_flash] {name}: image {len(data)} bytes")

    ok = offline_flash.erase_all()
    if ok:
        offline_flash.program(FLASH_BASE, data)
        ok = offline_flash.verify(FLASH_BASE, data)

    offline_flash.reset_run()            # 启动刚烧录好的固件
    if ok:
        print(f"[offline_flash] {name}: OK")
        _led(0, 255, 0)                  # 绿色：通过
    else:
        print(f"[offline_flash] {name}: FAIL {offline_flash.status()}")
        _led(255, 0, 0)                  # 红色：失败
    return ok


def run():
    results = []
    for ch in CHANNELS:
        try:
            results.append(do_flash(ch))
        except Exception as e:
            print(f"[offline_flash] {ch.get('name')}: exception {e!r}")
            _led(255, 0, 0)
            results.append(False)
    print(f"[offline_flash] done: {results}")


if AUTO_FLASH:
    run()
