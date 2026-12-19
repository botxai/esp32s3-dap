# ESP32-S3 CMSIS-DAP 调试器说明书

> 硬件：自定义 `ESP32_S3_DAP` 调试器（ESP32-S3）
> 固件：MicroPython `ports/esp32` 的 `ESP32_S3_DAP` 构建
> 文档版本：2026-12-14
> 开发/踩坑记录见 [`DAP-HANDOFF.md`](DAP-HANDOFF.md)

---

## 目录

1. [产品概述](#1-产品概述)
2. [硬件规格与默认引脚](#2-硬件规格与默认引脚)
3. [功能一览](#3-功能一览)
4. [首次使用与设置](#4-首次使用与设置)
5. [有线调试（USB Bulk v2）](#5-有线调试usb-bulk-v2)
6. [无线调试（WiFi）](#6-无线调试wifi)
7. [虚拟串口](#7-虚拟串口)
8. [虚拟 U 盘（MSC）](#8-虚拟-u-盘msc)
9. [离线烧录 / 多路烧录](#9-离线烧录--多路烧录)
10. [状态灯](#10-状态灯)
11. [MicroPython API 参考](#11-micropython-api-参考)
12. [PC 端工具](#12-pc-端工具)
13. [构建与烧录](#13-构建与烧录)
14. [性能与限制](#14-性能与限制)
15. [故障排查](#15-故障排查)
16. [已知未完成事项](#16-已知未完成事项)
17. [主要文件](#17-主要文件)

---

## 1. 产品概述

ESP32-S3 CMSIS-DAP 是一个基于 ESP32-S3 的调试探针，同时提供：

- **有线 CMSIS-DAP v2**：USB 原生接口，Bulk v2 + WinUSB（WCID），支持 pyOCD / OpenOCD。
- **无线 CMSIS-DAP**：WiFi + TCP，PC 端使用 `pyocd_wifi.py` 接入 pyOCD。
- **虚拟串口**：
  - USB CDC 桥接目标 UART（`dap_uart`）；
  - 无线 TCP 第二端口（默认 5556）桥接目标 UART。
- **虚拟 U 盘**：可选 MSC，把专用 `usbmsc` FAT 分区暴露为 U 盘。
- **离线烧录**：不依赖 PC，直接用 SWD 对 GD32F303 等目标擦除/编程/校验。
- **可脚本化**：所有功能都能通过板端 MicroPython REPL 控制。

它适合作为桌面调试器，也适合固定安装到测试架上，通过 WiFi 远程调试或自动烧录。

---

## 2. 硬件规格与默认引脚

### 2.1 硬件参数

| 项目 | 参数 |
|---|---|
| 主控 | ESP32-S3 (QFN56) rev v0.2 |
| 晶振 | 40 MHz |
| Flash | 16 MB |
| PSRAM | 8 MB，Octal (OPI) 模式 |
| USB | ESP32-S3 原生 USB（Full-Speed） |
| USB 可用 IN 端点 | EP1–EP4 共 4 个（硬限制） |
| USB VID/PID | `0x0d28` / `0x0204` |

### 2.2 默认引脚

| 用途 | 默认 GPIO | 可调 | 说明 |
|---|---|---|---|
| SWCLK | GPIO10 | `dap.set_pins()` | SWD 时钟 |
| SWDIO | GPIO8 | `dap.set_pins()` | SWD 数据 |
| nRESET | GPIO6 | `dap.set_pins()`，`-1` 禁用 | 低有效复位，开漏/上拉 |
| 目标 UART TX | GPIO4 | `dap_uart` / `wifi_dap` 参数 | 探针发给目标 |
| 目标 UART RX | GPIO5 | 同上 | 目标发给探针，内部上拉 |
| I2C0 SCL | GPIO2 | 板级配置 | 避开 SWDIO 使用的 GPIO8 |
| I2C0 SDA | GPIO1 | 板级配置 | |
| WS2812 状态灯 | GPIO48 | 板级配置 | RGB 灯 |
| UART0 REPL | GPIO43/44 | 固定 | 经 FTDI 串口，始终可用 |

> 默认 SWD/UART 引脚已经在硬件上接到目标板；只要目标板接好 SWDIO/SWCLK/GND（以及可选的 nRESET、目标 UART），基本不用改配置。

---

## 3. 功能一览

| 功能 | 状态 | 入口 |
|---|---|---|
| USB CMSIS-DAP v2 Bulk | 已完成，真实目标验证 | 原生 USB |
| 无线 CMSIS-DAP | 已完成，真实目标验证 | TCP 5555 |
| USB CDC 虚拟串口 | 已完成 | `dap_uart` |
| 无线虚拟串口 | 已完成 | TCP 5556 |
| 虚拟 U 盘（MSC） | 已完成，运行期开关 | `usbmode.msc()` |
| 离线烧录 / FLM-on-RAM | 已完成，GD32F303 验证 | `offline_flash` |
| 多路离线烧录调度 | 模板已提供，未多板实测 | `main.py` 模板 |
| 1020 字节块读边界 | 已修复 | USB / WiFi 传输层 |
| 状态灯 | 已完成 | GPIO48 WS2812 |
| WiFi 串口 PC 工具 | 已完成 | `wifi_serial.py` |
| pyOCD 无线后端 | 已完成 | `pyocd_wifi.py` |

---

## 4. 首次使用与设置

### 4.1 烧录固件

固件必须在 WSL/Linux 下用 ESP-IDF 构建：

```bash
# 在 esp32s3-dap 仓库根目录
source ~/.espressif/tools/activate_idf_v5.5.6.sh
./scripts/build.sh
```

产物：

```text
build-ESP32_S3_DAP/firmware.bin
```

Windows 侧烧录（COM 号以 `mpremote connect list` 为准）：

```powershell
# 走 FTDI UART0，最稳
esptool --chip esp32s3 --port COM14 --baud 460800 write-flash 0x0 <firmware.bin>

# 或先切 mode 0，再走原生 USB Serial/JTAG（更快）
esptool --chip esp32s3 --port COM17 --baud 460800 write-flash 0x0 <firmware.bin>
```

> esptool 5.x 语法：全局选项 `--chip/--port/--baud` 放在 `write-flash` 前，子命令使用连字符。

**重要**：烧录 `firmware.bin` 到 `0x0` 会覆盖 NVS 分区，导致以下配置丢失：

- `usbmode` 回到默认 **1（TinyUSB：CDC + DAP）**；
- MSC 开关回到默认 0（关）；
- WiFi 凭据丢失；
- USB 序列号会重新生成。

烧完后恢复：

```python
import usbmode, wifi_dap
wifi_dap.save_credentials("<ssid>", "<password>")
usbmode.msc(0)                              # 可选：设置 MSC 开关
# 默认已是 mode 1；如果要切回 USB Serial/JTAG，再 usbmode.set(0) + usbmode.reboot()
```

然后：

```python
usbmode.reboot()
```

### 4.2 串口

- **FTDI UART0 串口**（通常是 COM14）：始终是 MicroPython REPL，不受 USB 模式影响，推荐作为兜底。
- **TinyUSB CDC 串口**（mode 1 时出现）：由 `/main.py` 的 `SERIAL` 配置决定；默认 `auto` 在无线关闭且 USB mode 1 时让给目标 UART（REPL 在 UART0），无线开启时 USB CDC 保留为 REPL。`dap_uart.stop()` 后恢复 REPL。
- **USB Serial/JTAG**（mode 0 时出现，VID:PID `303a:1001`）：用于 esptool/REPL。

`mpremote` 常用操作：

```powershell
mpremote connect list
mpremote connect COM14 exec "import dap; print(dap.info())"
mpremote connect COM14 cp local.py :local.py
```

> `mpremote exec` 会先软复位，后台线程（如 `wifi_dap` 服务）会被清掉。服务运行时请使用 `mpremote resume`，或在操作后重新启动服务。
> 如果 REPL 卡在 raw REPL，发一次 Ctrl-C（或换一个串口发命令）即可恢复。

### 4.3 USB 模式

`usbmode` 模块负责 USB 模式，配置保存在 NVS，重启后生效：

```python
import usbmode
usbmode.get()        # 0 = USB Serial/JTAG，1 = TinyUSB (CDC + DAP bulk)
usbmode.set(1)       # 写入 NVS，重启生效
usbmode.reboot()     # 重启；mode 1 下会先释放 USB PHY，避免重启后 USB 消失
```

- **mode 0**：只有一个 USB Serial/JTAG 设备，适合 esptool 烧录；没有 CDC/DAP/MSC。
- **mode 1**：TinyUSB 设备：
  - 接口 0/1：CDC（REPL 或 `dap_uart`）；
  - 接口 2：CMSIS-DAP v2 Bulk Vendor（DAP）；
  - 接口 3：MSC（仅在 `usbmode.msc(1)` 并重启后出现）。
- NVS 没有 `usb/mode` 时默认 **mode 1**（TinyUSB/CDC + DAP）；刷完整 `firmware.bin` 后无需再手动 `usbmode.set(1)`。
- **切换模式后必须重启**。
- 切勿在 mode 1 下直接 `esp_restart()` 或让 USB PHY 保持占用；请使用 `usbmode.reboot()`。否则重启后 USB 可能完全不出现。
- 有线 DAP 是否存在由 USB 模式决定：mode 1 自动启用，mode 0 不启用；`boot.py` 不再自动切换 USB 模式。

### 4.4 WiFi 设置

只支持 **2.4 GHz** WiFi。凭据存在 NVS，不写入源码：

```python
import wifi_dap
wifi_dap.save_credentials("<ssid>", "<password>")
wifi_dap.load_credentials()
wifi_dap.erase_credentials()
```

启动无线服务：

```python
import wifi_dap
wifi_dap.auto_start()   # 后台线程；等监听就绪后返回 True/False
wifi_dap.status()       # 查看 IP、端口、错误
```

`auto_start()` 会自动：

- 从 NVS 读取 WiFi 凭据；
- 关闭 WiFi modem sleep（避免 TCP 丢包/高延迟）；
- 启动 TCP 5555（DAP）和 TCP 5556（目标 UART）；
- 返回 `True` 表示 DAP 端口已监听；UART 端口一般同时就绪，若 UART1 被占用或配置失败，查看 `uart_status()['error']`。

WiFi DAP 的自动启动由内部配置 `usbmode.wifi()` 控制（默认关闭），见 4.6：

```python
import usbmode
usbmode.wifi()   # 当前开关，默认 0
usbmode.wifi(1)  # 下次重启后自动启动 WiFi DAP
usbmode.reboot()
```

也可以手动执行：

```python
import wifi_dap
wifi_dap.auto_start()
```

### 4.5 MSC（虚拟 U 盘）设置

默认关闭。开启/关闭都要重启生效：

```python
import usbmode
usbmode.msc()          # 当前设置，默认 0
usbmode.msc(1)         # 开启
usbmode.msc(0)         # 关闭
usbmode.reboot()
```

首次启用时，`usbmsc` 分区是一块空白分区（全 `0xFF`），需要格式化一次：

- 让 Windows 提示格式化；或
- 板端格式化：

```python
import esp32, os
p = esp32.Partition.find(esp32.Partition.TYPE_DATA, label='usbmsc')[0]
os.VfsFat.mkfs(p)
```

格式化后重新枚举/重启即可。

### 4.6 开机配置（内部配置 + `main.py`）

DAP/目标 UART 的自动启动逻辑在 `/main.py` 中，读取内部 NVS 配置；**没有 `/boot.json`**，`/boot.py` 使用 MicroPython 默认文件。

启动顺序：固件 `_boot.py` 挂载 VFS → 必要时由 `inisetup.setup()` 写入默认 `boot.py` 和 `main.py` → 默认 `boot.py` → TinyUSB 初始化 → `main.py`：先根据 `usbmode.get()` / `usbmode.wifi()` 启动 DAP 和目标 UART，再按 `AUTO_FLASH` 决定是否离线烧录。

- `usbmode.get()`：
  - `1`：TinyUSB，自动启用有线 DAP；
  - `0`：USB Serial/JTAG，不启用有线 DAP。
- `usbmode.wifi()`：
  - `1`：自动启动无线 DAP，与 USB 模式无关；
  - `0`：不启动无线 DAP（默认值）。

```python
import usbmode
usbmode.get()        # USB 模式，默认 1
usbmode.wifi()       # 无线 DAP 开关，默认 0
usbmode.wifi(1)      # 下次重启后启动无线 DAP
usbmode.reboot()
```

目标 UART 的参数和串口选择在 `main.py` 顶部的 `WIFI_UART_PORT`、`SERIAL`、`UART_TX`、`UART_RX`、`UART_BAUD`、`QUIET` 中配置，默认 UART1、TX=GPIO4、RX=GPIO5、115200、`SERIAL="auto"`：

- 无线模式开启 → WiFi TCP 5556；
- 否则 USB mode 1 → USB CDC；
- 否则不启动。

`/main.py` 在 VFS 首次初始化时由固件生成，包含 DAP/串口启动逻辑和离线烧录模板：

- 启动相关常量：`WIFI_UART_PORT`、`SERIAL`、`UART_TX`、`UART_RX`、`UART_BAUD`、`QUIET`；
- 启动函数：`start_services()`，读取 `usbmode.get()` / `usbmode.wifi()`，启动无线 DAP 和目标 UART；
- 离线烧录常量：`AUTO_FLASH`、`TARGET`、`FIRMWARE`、`FLASH_BASE`、`PLL`、`HXTAL_MHZ`、`SWD_HZ`、`CHANNELS`；
- 离线烧录函数：`flash_channel(ch)`、`flash_all()`；
- 默认 `AUTO_FLASH = False`；设为 `True` 后每次启动都会执行离线烧录，不需要 JSON 配置；
- 只有 `main.py` 作为主脚本执行时（`__name__ == "__main__"`）才会自动调用 `start_services()` / `flash_all()`；在 REPL 中 `import main` 不会重复启动，需要时手动调用 `main.start_services()` 或 `main.flash_all()`；
- `main.py` 只在 VFS 首次初始化时生成；已有 VFS 不会覆盖或补写，修改过的 `main.py` 在 VFS 重新初始化后会恢复成模板。

其他注意事项：

- `/boot.py` 使用 MicroPython 默认内容；板子上如果还有旧版自定义 `boot.py` 和旧 `boot.json`，请删除，否则旧 `boot.py` 可能按旧逻辑重复启动 DAP。
- 若 VFS 被清空，`inisetup` 会重新生成默认 `boot.py` 和默认 `main.py`。
- `main.py` 的离线烧录在启动流程后段执行；此时 DAP/串口自动启动可能已经发生，烧录期间不要用另一个 DAP 主机访问目标。
- **UART0/FTDI 始终是 REPL**：DAP 用 SWD，虚拟串口用 UART1，都不会占用 UART0。WiFi 服务在后台线程启动，因此不会阻塞 UART0 出现提示符。
- DAP 调试时 ESP32 的 MicroPython 主任务/其他 `_thread` 任务仍可运行；不要让另一个主机同时访问同一目标。WiFi DAP 的 Python 线程与主任务共享 GIL，重 CPU/GC 任务可能让 pyOCD 超时。
- WiFi 连接/重连瞬间也会短暂占用 GIL；如果 `mpremote` 走 UART0 自动复位后立刻做 raw REPL 握手，可能超时。等启动完成，或用串口终端/未被虚拟串口占用的 USB CDC。

---

## 5. 有线调试（USB Bulk v2）

### 5.1 识别

```powershell
pyocd list
```

期望看到：

```text
  0   Espressif Systems Espressif Device   <serial>   n/a
```

USB 接口为 CMSIS-DAP v2：每个 USB bulk IN/OUT 传输包都是裸 CMSIS-DAP 命令，逻辑包大小 `packet_size = 508`。

Windows 下通过 WCID / MS OS 2.0 描述符自动绑定 WinUSB，正常不需要额外安装驱动。设备序列号是随机 16 个十六进制字符，首次上电生成并存储到 NVS。

### 5.2 pyOCD

```powershell
pyocd cmd -t gd32f303cc -c "read32 0xE000ED00"
pyocd flash -t gd32f303cc -e chip firmware.bin

# GD32F303 加速烧录（8 MHz HXTAL）：复位后由 pyOCD user script 把目标拉到 120 MHz
pyocd flash -t gd32f303cc -e chip -f 20000000 \
    --script pyocd_gd32_pll.py firmware.bin
```

`pyocd_gd32_pll.py` 只在 `flash`/`load` 命令、且目标为 GD32F303 时生效；它修改目标板的 RCU/FMC 寄存器，使用前确认目标 HXTAL 为 8 MHz（脚本顶部可改 `HXTAL_MHZ`）。

GD32F303 target 名：

```text
gd32f303cb/cc/ce/cg/rb/rc/re/rg/ri/rk/vb/vc/ve/vg/vi/vk/zc/ze/zg/zi/zk
```

### 5.3 OpenOCD

当前固件只提供 CMSIS-DAP v2 Bulk（没有 HID），OpenOCD 需用 `cmsis_dap_backend usb_bulk`。
本机 OpenOCD 0.12.0-rc2（32 位，`openocd_7a1adfbec_mingw32`）已实测可用；DAP vendor interface 是 **2**，MSC 开启时 MSC 在接口 3。

```powershell
# 连接/查看目标（-s 后填 OpenOCD 的 scripts 目录）
openocd -s <scripts> `
    -f interface/cmsis-dap.cfg `
    -c "cmsis_dap_backend usb_bulk" `
    -c "cmsis_dap_usb interface 2" `
    -c "transport select swd" `
    -f target/gd32f30x.cfg `
    -c "init" -c "targets"

# 普通烧录
openocd -s <scripts> -f interface/cmsis-dap.cfg `
    -c "cmsis_dap_backend usb_bulk" -c "cmsis_dap_usb interface 2" `
    -c "transport select swd" -f target/gd32f30x.cfg `
    -c "program firmware.bin 0x08000000 verify reset exit"
```

#### 自动提频

- `target/gd32f30x.cfg` 已带 `reset-start` / `reset-init` 钩子：
  - `reset-start`：把 SWD 降到 1000 kHz（目标复位后是 HSI 8 MHz）。
  - `reset-init`：把目标切到 HSI PLL ×8 = 64 MHz、FMC_WS=2，并把 SWD 设到 8000 kHz。
- 这些钩子只在 `reset-init` 事件（`program` 或 `reset init`）时执行；单纯 attach 或 `reset halt` 可能仍停在
  1000 kHz / 8 MHz。日志开头的 `clock speed 1000 kHz` 不能代表烧录全程速度。
- 可用下面的命令验证当前的 SWD 频率和目标 RCU 配置：

```powershell
openocd -s <scripts> -f interface/cmsis-dap.cfg -c "transport select swd" `
    -f target/gd32f30x.cfg `
    -c "init" -c "reset init" -c "adapter speed" `
    -c "mdw 0x40021004 1" -c "shutdown"
```

stock 配置应显示 `adapter speed: 8000 kHz`，`0x40021004` 为 `0x0038000a`（HSI PLL 64 MHz）。

#### 120 MHz 目标 + 20 MHz SWD

[`gd32f303_pll120.cfg`](gd32f303_pll120.cfg) 使用 HXTAL（8 MHz）把目标拉到 120 MHz（PLLMF=13、
FMC 2 wait states），并设置 SWD 20 MHz。它把 target 固定为 `gd32f303.cpu`、flash 为 256 KiB，
适合 GD32F303CC 和 EIDE 原有的 `[gd32f303.cpu]` / 256 KiB 目标。

```powershell
# 独立 OpenOCD 使用
openocd -s <scripts> `
    -f interface/cmsis-dap.cfg `
    -f gd32f303_pll120.cfg `
    -c "program firmware.bin 0x08000000 verify reset exit"
```

EIDE 使用：

1. 把 `gd32f303_pll120.cfg` 放到 EIDE 工程根目录（与 `.eide` 同级；也可放 `.eide` 或 `tools`）。
2. 在 EIDE 的 OpenOCD **Target** 下拉里选 `gd32f303_pll120`。
3. EIDE 自己会加 `interface/cmsis-dap.cfg` 并发送 `program ... verify`，不需要再额外传参数。

如果 EIDE 当前选的 target 配置没有 `reset-init` 钩子（日志开头是 1000 kHz，后面也不会变），换用
`gd32f303_pll120.cfg` 后才会自动升到 20 MHz / 120 MHz。

实测 256 KB `program ... verify`（含 OpenOCD 连接和退出）：

| 配置 | 耗时 |
|---|---|
| `target/gd32f30x.cfg`（64 MHz / 8 MHz SWD） | 约 8.9 s |
| `gd32f303_pll120.cfg`（120 MHz / 20 MHz SWD） | 约 5.2 s |

注意：

- 假设目标 HXTAL 为 8 MHz；其它晶振要改 `RCU_CFG0` 里的 PLL 值。
- 长线或信号较差时把 `adapter speed 20000` 降到 8000–10000。
- target 配置使用 `target/stm32f1x.cfg` 的 flash 驱动和 256 KiB bank，所以日志会显示
  `[gd32f303.cpu]`、`flash size = 256 KiB`；`STM32 flash size failed ... assuming 512k` 是驱动提示，
  最后会按配置的 256 KiB 使用。
- 旧版固件的 DAP 接口号是 3（0,1,3 有空洞），本机旧 OpenOCD/libusb 会报
  `could not claim interface: Entity not found`；当前接口顺序已修正为 DAP=2。
- 在线 OpenOCD 可以复用离线的 **目标 PLL + 高 SWD 时钟** 这两项加速；离线 `offline_flash` 的
  C 直连 SWD/批量下载协议不能直接给 stock OpenOCD 使用（OpenOCD 仍走 CMSIS-DAP USB flash loader）。
  pyOCD 的同类加速脚本是 `pyocd_gd32_pll.py`。

### 5.4 说明

- `pyocd` 连接时可能出现两个与目标芯片/DFP 有关的无害警告：
  - `Invalid coresight component, cidr=0x0`（GD32F303 ROM 表把未实现的 ETM 标成 present）；
  - `load-svd ... XML declaration not at start`（GD32 DFP 的 SVD 文件前多了空格）。
- 这类警告不影响 CPUID、内存读写和烧录。
- 1020 字节大块读（255 字）已修复；USB 和 WiFi 均验证通过。

---

## 6. 无线调试（WiFi）

### 6.1 启动

```python
import wifi_dap
wifi_dap.auto_start()
print(wifi_dap.status())
# {'running': True, 'ip': '192.168.x.x', 'port': 5555, ...}
```

HTTP/TCP 端口：

| 端口 | 用途 | 协议 |
|---|---|---|
| 5555 | CMSIS-DAP v2 | 每条请求/响应固定 **512 字节** TCP 帧 |
| 5556 | 目标 UART 透明字节流 | 原样字节流 |

> 板端 DAP 逻辑包大小仍是 508；TCP 传输帧固定 512 字节。两者不是同一个概念，PC 端工具已处理。

### 6.2 PC 侧 pyOCD

```powershell
python pyocd_wifi.py --host <ip> list
python pyocd_wifi.py --host <ip> cmd -t gd32f303cc -c "read32 0xE000ED00"
python pyocd_wifi.py --host <ip> flash -t gd32f303cc -e chip firmware.bin
```

如果板子同时插着 USB，`pyocd_wifi.py list` 会同时列出 USB 和 WiFi 两个探针。此时必须指定 WiFi 探针：

```powershell
python pyocd_wifi.py --host <ip> cmd -t gd32f303cc \
    -u wifi-<ip>-5555 -c "read32 0xE000ED00"
```

### 6.3 WiFi 配置要点

- 仅支持 2.4 GHz；凭据必须存在 NVS。
- `auto_start()`/`start()` 会自动设置 `wlan.config(pm=network.WLAN.PM_NONE)`，关闭 modem sleep。
- 默认是 DHCP，IP 可能变化；使用前先 `wifi_dap.status()` 查 IP。
- 每个端口一次只服务一个连接（DAP 5555、串口 5556 各自独立）；连接断开后自动回到 accept。
- TCP 端口无认证/加密，仅适合可信内网。
- `mpremote exec` 的软复位会杀掉后台线程；用 `mpremote resume` 或重启服务。

---

## 7. 虚拟串口

板子有两种目标 UART 桥接方式，共用 UART1（默认 GPIO4/TX、GPIO5/RX、115200），**同一时间只能使用一种**。

### 7.1 USB CDC 虚拟串口（`dap_uart`）

把目标 UART 桥到 USB CDC；桥接期间 CDC REPL 让给目标 UART，REPL 仍在 UART0/FTDI：

```python
import dap_uart
dap_uart.start(tx=4, rx=5, baud=115200)
dap_uart.status()
dap_uart.stop()
```

`status()` 返回：

```text
active, tx, rx, baud, connected, from_uart, from_host,
loops, avail, max_avail, worker, raw
```

- 还有原始接口（供 `wifi_dap` 使用）：
  - `dap_uart.acquire(tx=4, rx=5, baud=115200)`
  - `dap_uart.release()`
  - `dap_uart.any()`
  - `dap_uart.read(n)`
  - `dap_uart.write(data)`
- 使用 `start()` 或 `acquire()` 都会独占 UART1；另一个方式再调用会报错。
- `start()` 之后 CDC 上将看到目标 UART 数据，而不是 REPL；`stop()` 后 CDC 立即还给 REPL。
- 不能开第二个 CDC，因为 ESP32-S3 只有 4 个 IN 端点（当前配置已用 CDC 2 + DAP 1 = 3，MSC 临时加一个）。

### 7.2 无线虚拟串口（TCP 5556）

`wifi_dap.auto_start()` 默认会同时启动 DAP（5555）和目标 UART（5556）：

```python
import wifi_dap
wifi_dap.auto_start()
wifi_dap.uart_status()
# {'running': True, 'port': 5556, 'tx': 4, 'rx': 5, 'baud': 115200, ...}
```

指定参数：

```python
wifi_dap.auto_start(uart_port=5556, uart_tx=4, uart_rx=5, uart_baud=115200)
wifi_dap.auto_start(uart_port=None)   # 只开 DAP 端口，不开 UART 端口
```

`uart_status()` 返回：

```text
running, port, connections, from_uart, from_host, tx, rx, baud, error
```

PC 端工具 [`wifi_serial.py`](wifi_serial.py)：

```powershell
# 交互终端：每行输入自动追加 CRLF，收到字节直接写到 stdout
python wifi_serial.py --host <ip>

# 发送一次并接收响应
python wifi_serial.py --host <ip> --send AT --duration 2

# 接收数据以十六进制显示
python wifi_serial.py --host <ip> --hex

# 不追加 CRLF
python wifi_serial.py --host <ip> --no-crlf
```

交互模式下也可以从标准输入管道送入多行。`--duration` 是发送后/输入结束后继续接收的秒数，默认 1 秒。

### 7.3 互斥关系

- `dap_uart.start()`（USB CDC 桥）和 `wifi_dap` 的 5556 端口不能同时运行。
  - 先 `dap_uart.stop()` 再用无线串口；
  - 或先停止 `wifi_dap`（`wifi_dap.stop()`）再用 USB CDC 桥。
- 报错信息：
  - `UART is in use by wireless serial`
  - `UART CDC bridge active`
- 停止 `wifi_dap` 会同时停止 DAP 和无线串口两个端口，并释放 UART1。

---

## 8. 虚拟 U 盘（MSC）

### 8.1 分区

- 动态分区布局在启动时创建：
  - `usbmsc`：8 MB FAT 分区（默认保留，即使 MSC 关闭）；
  - `vfs`：剩余约 6 MB LittleFS，板子 `/` 文件系统；
  - 两者互不干扰。
- `usbmsc` 不做磨损均衡（裸 flash），适合低频文件交换，不要当高频数据盘使用。
- 首次使用需格式化（见 4.5）。

### 8.2 开关

```python
import usbmode
usbmode.msc()       # 查询
usbmode.msc(1)      # 开启（重启生效）
usbmode.msc(0)      # 关闭（重启生效）
usbmode.reboot()
```

- 默认是 **关闭**。
- 关闭时 USB 配置描述符为 3 个接口（CDC 0/1、DAP vendor 3），`wTotalLength=98`。
- 开启时 USB 配置描述符为 4 个接口（CDC 0/1、MSC 2、DAP vendor 3），`wTotalLength=121`。
- DAP vendor 接口号和端点号保持不变，所以切换 MSC **不需要更换 USB 序列号**，Windows WCID 缓存仍有效。

---

## 9. 离线烧录 / 多路烧录

### 9.1 思路

- C 模块 `offline_flash` 负责“怎么烧”：
  - 直接通过 SWD 驱动 MEM-AP；连接时自动尝试 SWD line reset、JTAG→SWD（0xE79E）和 dormant 回退；
  - 擦除走直接 MEM-AP；
  - `program()` 自己解锁 FMC；运行 FLM 时用 DHCSR.C_MASKINTS 屏蔽目标中断；
  - 编程走 FLM-on-RAM（把内嵌的 `GD32F30x_HD.FLM` 下载到目标 SRAM，关核执行）；
  - 校验按 1 KiB 分块做 TAR auto-increment 批量读（每块只写一次 TAR，最后用 DP RDBUFF 取最后一个字；
    避开 MEM-AP 自动递增回卷，也不再逐字写 TAR）。
- 离线烧录调度在 `/main.py` 中（模板由 `board_defaults.MAIN_PY` 生成）：在 `main.py` 顶部修改 `AUTO_FLASH`、`FIRMWARE`、`TARGET`、`CHANNELS` 等常量；`AUTO_FLASH=True` 时开机执行，或手动调用 `flash_all()`。不需要 `/boot.json`；旧的 `offline_flash_boot.py` 保留作单文件模板参考。

### 9.2 使用配置

1. 把镜像传到板子：

```powershell
mpremote connect COM14 cp firmware.bin :firmware.bin
```

2. 修改板子 `/main.py` 顶部的离线烧录常量：`AUTO_FLASH`、`FIRMWARE`、`TARGET`、`FLASH_BASE`、`PLL`、`HXTAL_MHZ`、`SWD_HZ`、`CHANNELS`。不需要 `/boot.json`。如果 VFS 是旧版本、没有 `main.py`，需要上传新的 `main.py` 或重新初始化 VFS。

3. `AUTO_FLASH=True` 时，上电/重启后自动执行；也可以保持 `AUTO_FLASH=False`，在 REPL 中手动执行：

```python
import main
main.flash_all()
```

示例输出：

```text
[main] offline chan0: SWCLK=10 SWDIO=8 reset=6
[main] offline chan0: OK
[main] offline done: [True]
```

> 调度和模板都用 `halt()` 而不是把 nRESET 一直拉低；拉低复位会把 AHB-AP 门住，导致 flash 读写全 0。

### 9.3 模块 API

```python
import offline_flash

offline_flash.connect()          # 返回 DPIDR；失败抛 OSError
offline_flash.init(target="gd32f303", pll=False, hxtal_mhz=8,
                   swd_hz=8_000_000, page_size=2048)
offline_flash.id()               # (dpidr, apidr)
offline_flash.halt()
offline_flash.unlock()
offline_flash.erase_all()
offline_flash.erase_page(addr)
offline_flash.program(addr, data)
offline_flash.verify(addr, data)
offline_flash.read(addr, nbytes)
offline_flash.reset_run()
offline_flash.status()           # connected/unlocked/target/page_size/...
```

- `program()`/`verify()` 的地址和数据长度必须按目标字宽对齐（GD32F303 为 4 字节）。
- 大镜像建议分块调用 `program()`（例如 16 KB 一块），避免 MicroPython 大对象分配失败。
- `hold_reset()`/`release_reset()` 仍然存在，但烧录流程应使用 `halt()`/`reset_run()`。

### 9.4 速度

以 GD32F303、256 KB 镜像为例：

| 阶段 | 时间 |
|---|---|
| erase_all | 约 198 ms |
| program | 约 3.33 s（约 79 KB/s） |
| verify | 约 1.63 s |
| 合计 | 约 5.2 s |

> 上表为 GD32F303、8 MHz 晶振、`pll=True`、16 KB 分块 `program()` 的实测值。
> verify 于 2026-12-15 改为 1 KiB 分块批量读：256 KB 从约 4.34 s 降到约 1.63 s；
> 27 KB 的 `GD32FOC.bin` 校验约 167 ms（旧逐字方式约 484 ms），错误数据会返回 False。

### 9.5 限制

- 已验证目标：GD32F303CCT6。
- `verify()` 对 GD32F303 使用 1 KiB 分块（小于 MEM-AP auto-increment 页边界）；
  STM32F103 仍走原来的半字逐字路径。
- 连接会自动尝试 SWD line reset、JTAG→SWD 和 dormant 回退；目标处于 JTAG 时不需要先用 pyOCD/OpenOCD 切换。
- `program()` 会自行解锁 FMC；FLM 执行期间屏蔽目标 SysTick/外设中断（C_MASKINTS）。
- `pll=True` 已验证可用（GD32F303、8 MHz 晶振）：目标升到 120 MHz，256 KB 编程约 79 KB/s；
  使用前确认目标板的 HXTAL 频率与 `hxtal_mhz` 参数一致。
- 内置 FLM 是 GD32F30x 系列；STM32F103 仅有部分 16 位接口代码，未接实物验证。
- 多通道 `CHANNELS` 循环已写好，但尚未接多块目标板实测。
- FLM 的 `EraseChip` 偶发超时，因此全片擦除用直接 MEM-AP；编程才走 FLM。
- 不要同时外接第二个 SWD 调试器到同一目标。

---

## 10. 状态灯

板载 WS2812（GPIO48）默认作为 DAP 状态灯：

| 颜色 | 含义 |
|---|---|
| 蓝 | 主机已连接，目标处于停止/暂停状态 |
| 绿 | 目标运行 |
| 灭 | 未连接 |

- 亮度宏：`MICROPY_HW_DAP_LED_BRIGHTNESS`（默认 32）。
- 也可在板端直接控制：

```python
import dap
dap.led(0, 0, 32)   # 蓝色
dap.led(0, 255, 0)  # 绿色
```

---

## 11. MicroPython API 参考

### 11.1 `usbmode`

```python
usbmode.get()                  # 0=SJTAG，1=TinyUSB
usbmode.set(mode)              # 存 NVS，重启生效
usbmode.wifi()                 # 无线 DAP 开关，默认 0
usbmode.wifi(0/1)              # 存 NVS；重启后决定是否自动启动无线 DAP
usbmode.msc()                  # MSC 开关，默认 0
usbmode.msc(0/1)               # 存 NVS，重启生效
usbmode.reboot()               # 释放 USB PHY 后重启
usbmode.serial()               # 16 位十六进制 USB 序列号
usbmode.new_serial()           # 重新生成序列号（重启生效）
```

### 11.2 `dap`

```python
dap.info()
# {'version','packet_size','protocol','swclk','swdio','clock','reset','packet_count'}

dap.set_pins(swclk=10, swdio=8, reset=-1)  # 立即生效
dap.get_pins()                            # (swclk, swdio, reset)
dap.process(request_bytes)                # 发送一条原始 CMSIS-DAP 命令

dap.connect(mode=1)   # 0=自动, 1=SWD, 2=JTAG；返回选中的端口
dap.disconnect()
dap.reset_target()    # -> (ok, custom_sequence)
dap.set_clock(1000000)
dap.transfer_configure(retry=100, match_retry=0, match_mask=0)
dap.led(r, g, b)      # 0..255
```

> `dap.set_pins()` 不传 `reset` 时默认值为 `-1`，即关闭 nRESET；需要保留复位脚请显式传 `reset=6`。
> 默认 SWD 时钟为 1 MHz；`dap.set_clock()` 的值是内核实际接受后的值，过高会被位带实现限制。

### 11.3 `dap_uart`

```python
dap_uart.start(tx=4, rx=5, baud=115200)
dap_uart.stop()
dap_uart.status()

# 原始接口，通常由 wifi_dap 使用
dap_uart.acquire(tx=4, rx=5, baud=115200)
dap_uart.release()
dap_uart.any()
dap_uart.read(n)
dap_uart.write(data)
```

### 11.4 `wifi_dap`

```python
wifi_dap.save_credentials(ssid, password)
wifi_dap.load_credentials()
wifi_dap.erase_credentials()

wifi_dap.auto_start(port=5555, ssid=None, password=None, wait_s=10,
                    uart_port=5556, uart_tx=4, uart_rx=5, uart_baud=115200)
wifi_dap.start(...)      # 阻塞版，参数同 auto_start
wifi_dap.stop(wait_s=3)
wifi_dap.status()        # DAP 服务状态
wifi_dap.uart_status()   # 目标 UART 服务状态
```

常量：`PORT=5555`、`PACKET_SIZE=512`、`UART_PORT=5556`、`UART_TX=4`、`UART_RX=5`、`UART_BAUD=115200`。

### 11.5 `offline_flash`

见第 9.3 节。

---

## 12. PC 端工具

| 文件 | 用途 | 状态 |
|---|---|---|
| [`pyocd_wifi.py`](pyocd_wifi.py) | 给 pyOCD 增加 WiFi CMSIS-DAP Interface | 可用 |
| [`pyocd_gd32_pll.py`](pyocd_gd32_pll.py) | pyOCD user script：GD32F303 复位后拉 120 MHz，加速有线烧录 | 可用（GD32F303 / 8 MHz HXTAL） |
| [`gd32f303_pll120.cfg`](gd32f303_pll120.cfg) | OpenOCD target 配置：GD32F303CC 120 MHz + SWD 20 MHz，可用于 EIDE | 可用（8 MHz HXTAL） |
| [`wifi_serial.py`](wifi_serial.py) | 无线虚拟串口 TCP 终端 | 可用 |
| [`offline_flash_boot.py`](offline_flash_boot.py) | 旧的离线烧录/多路调度模板（参考） | 可用 |
| [`tools/hex2bin.py`](tools/hex2bin.py) | Intel HEX 转 flat bin | 可用 |
| [`dap_smoke.py`](dap_smoke.py) | 旧冒烟测试，含 HID 时代字符串匹配 | 需更新后才能可靠判断 Bulk v2 |
| [`dap_vendor.py`](dap_vendor.py) | 旧的 HID 厂商命令工具 | 不适用于当前 Bulk v2（固件已移除 HID） |

常用示例：

```powershell
# 无线探针列表
python pyocd_wifi.py --host <ip> list

# GD32F303 有线加速烧录
pyocd flash -t gd32f303cc -e chip -f 20000000 \
    --script pyocd_gd32_pll.py firmware.bin

# 无线 CPUID
python pyocd_wifi.py --host <ip> cmd -t gd32f303cc \
    -u wifi-<ip>-5555 -c "read32 0xE000ED00"

# 无线烧录
python pyocd_wifi.py --host <ip> flash -t gd32f303cc \
    -u wifi-<ip>-5555 -e chip firmware.bin

# 无线目标串口
python wifi_serial.py --host <ip>
python wifi_serial.py --host <ip> --send AT --duration 2

# HEX 转 BIN
python tools/hex2bin.py app.hex app.bin
```

---

## 13. 构建与烧录

环境：

- WSL Ubuntu 22.04
- ESP-IDF：`<ESP-IDF 5.5.6 install dir>`
- 激活：`source ~/.espressif/tools/activate_idf_v5.5.6.sh`（不要用 `export.sh`）
- 构建：在仓库根目录执行 `./scripts/build.sh`（会先拉取并覆盖 MicroPython 基础源码）

关键构建选项（板级）：

```text
MICROPY_HW_ENABLE_USBDEV=1
MICROPY_HW_ESP_USB_SERIAL_JTAG=1
MICROPY_HW_USB_DUAL_MODE=1
MICROPY_HW_USB_DAP=1
MICROPY_HW_USB_MSC=1
MICROPY_HW_USB_MSC_RUNTIME=1
```

- USB 端点预算决定了不能同时再加 CDC/HID 而不移除现有功能。
- 板级 `MICROPY_HW_USB_MSC_RUNTIME=1` 表示 MSC 编入固件，但运行期默认关闭。
- 改动 `DAP_PACKET_SIZE` 会影响 USB Bulk 的短包终止行为，非必要不要随意改动（当前 508）。

---

## 14. 性能与限制

### 性能

| 场景 | 实测 |
|---|---|
| USB pyOCD flash @ 8 MHz | 约 18.62 kB/s |
| USB pyOCD flash @ 1 MHz | 约 9.69 kB/s |
| 无线 pyOCD flash（GD32FOC.bin） | 约 8.8 s / 27648 bytes |
| 离线烧录 256 KB（`pll=True`，verify 批量读） | 约 5.2 s（program 约 79 KB/s，verify 约 1.63 s） |
| pyOCD USB 256 KB（20 MHz，实测） | 约 12.0 s total，program 约 27.1 KB/s |
| pyOCD USB 256 KB（20 MHz + `pyocd_gd32_pll.py`） | 约 7.5 s total，program 约 50.8 KB/s |
| OpenOCD 256 KB（stock `gd32f30x.cfg`，64 MHz / 8 MHz SWD） | 约 8.9 s total |
| OpenOCD 256 KB（`gd32f303_pll120.cfg`，120 MHz / 20 MHz SWD） | 约 5.2 s total |
| WiFi ping（关闭 modem sleep） | 5–9 ms，0 丢包 |

### 有线下载速度说明

- pyOCD USB 实测：`GD32FOC.bin`（27 KB）约 3.7–3.8 s；256 KB 镜像在 20 MHz 下总耗时约 12.0 s，
  pyOCD 报告的 program 速度约 27.1 KB/s。
- 仅提高 SWD 时钟收益有限：4 / 8 / 12 / 16 / 20 MHz 时 27 KB 的 program 速度分别为
  16.3 / 18.1 / 18.9 / 19.6 / 19.6 KB/s；但原始内存读写吞吐从 1 MHz 的约 22 KB/s 升到 20 MHz 的约 145 KB/s。
- 因此瓶颈主要在 pyOCD 的 flash loader/目标 FLM 路径，而不是 USB 带宽。
- 目前最快的 PC 一键有线路径：`pyocd flash ... --script pyocd_gd32_pll.py`。
  实测 27 KB 镜像 program 约 34 KB/s（总 3.2 s），256 KB 镜像 program 约 50.8 KB/s（总 7.5 s）；
  相比不加 script 的 27.1 KB/s / 12.0 s 有明显提升。
- OpenOCD 的标准 target 配置在 `reset-init` 会把目标拉到 64 MHz、SWD 8000 kHz；使用
  `gd32f303_pll120.cfg` 则拉到 120 MHz、SWD 20000 kHz。256 KB `program ... verify` 实测约
  8.9 s → 5.2 s。EIDE 只有当选择带 reset-init 钩子的 target 配置时才会自动提频。
- 板端 `offline_flash`（FLM-on-RAM + PLL）256 KB 总耗时约 5.2 s，program 约 79 KB/s、verify 约 1.63 s；
  它仍需要板端 `main.py`/REPL 触发，暂未提供 USB 协议入口。

### 限制

1. **4 个 IN 端点上限**：当前 CDC 2 + DAP 1，MSC 再占 1；不能再随意增加接口。
2. **UART1 独占**：`dap_uart`（USB CDC 桥）和无线串口互斥。
3. **WiFi 2.4 GHz**，不支持 5 GHz。
4. WiFi TCP 无认证/无加密；是否自动启动由内部配置 `usbmode.wifi()` 决定（默认关闭）。
5. MSC 的 `usbmsc` FAT 分区首次需要格式化；无磨损均衡。
6. 离线烧录的 FLM 路径面向 GD32F30x；GD32F303 已验证，STM32F103/多路未实机验证。
7. 原始单条 DAP 命令的响应受 `packet_size=508` 约束；pyOCD 会自动分片，1020 字节主机读操作已支持。
8. 无线服务、离线烧录等大块操作尽量不要和另一个 SWD 主机同时使用同一目标板。

---

## 15. 故障排查

| 现象 | 原因 | 处理 |
|---|---|---|
| `pyocd list` 为空 | 板子在 mode 0 | UART0 REPL 执行 `usbmode.set(1); usbmode.reboot()` |
| 没有无线 DAP | `usbmode.wifi()` 为 0 或没有重启 | `usbmode.wifi(1); usbmode.reboot()`；检查 WiFi 凭据和 `wifi_dap.status()` |
| 没有 `main.py` | VFS 不是首次初始化 | 只有首次初始化会生成；手动部署或格式化 VFS |
| 离线烧录不执行 | `main.py` 的 `AUTO_FLASH=False`，或 `FIRMWARE` 不存在 | 修改 `main.py` 后重启，或在 REPL 执行 `import main; main.flash_all()` |
| USB CDC 不是 REPL | `SERIAL=auto` 且无线关闭/USB mode 1，或 `SERIAL=usb` | 用 UART0；或把 `main.py` 的 `SERIAL` 改为 `none`/`wifi` 后重启 |
| 固件启动后出现重复 DAP | 旧版 `/boot.py` 还在按旧配置启动 | 删除旧 `/boot.py`（默认 boot.py 不启动 DAP） |
| USB 完全消失 | mode 1 下直接重启，未释放 PHY | 断电重插；固件已修复，使用 `usbmode.reboot()` |
| `mpremote: could not enter raw repl` | REPL 卡在 raw REPL | Ctrl-C 或换一个串口发命令 |
| `mpremote` 连不上 | 串口被其他程序占用 | 关闭占用进程 |
| WiFi 启动报 `Wifi SSID Invalid` | 凭据缺失（旧版 `auto_start` bug） | 新版已修；确认 `wifi_dap.load_credentials()` |
| pyOCD WiFi 超时 | WiFi 信号差/后台线程被软复位杀掉 | 检查 `wifi_dap.status()`；用 `mpremote resume` |
| `pyocd_wifi.py` 同时看到两个探针 | USB 探针也在线 | 加 `-u wifi-<ip>-5555` |
| 开启 MSC 后提示格式化 | `usbmsc` 首次使用为空分区 | 格式化一次；见 4.5 |
| 虚拟串口无数据 | `dap_uart`/无线串口冲突 | 先停掉另一个 UART 服务 |
| 写入 SPI Flash 后 USB 消失 | 覆盖 NVS，模式/序列号变了 | 用 UART0 查 `usbmode.get()`；需要时 `usbmode.set(1)` 并重启 |
| 离线烧录全 0 或 0 ms | 用 `hold_reset()` 拉低了 nRESET，AHB-AP 被门住 | 使用 `halt()`，不要长期保持复位 |
| 离线烧录大镜像 MemoryError | 一次性分配大 `bytes` 对象 | 分块 `program()` |
| 无线串口工具打不开 | PC 工具连的是 5556，且板上服务未启动 | `wifi_dap.auto_start()` 后确认 `uart_status()` |
| 无线烧录突然中断 | WiFi 断流 | 检查 AP/信号；改用有线；重试前确认目标状态 |

---

## 16. 已知未完成事项

- DAP/串口自启逻辑在 `main.py` 中，`main.py` 只在 VFS 首次初始化时生成；`/boot.py` 使用 MicroPython 默认文件；没有 `/boot.json`。修改过的 `main.py` 在 VFS 重新初始化后会恢复为模板。
- 多路离线烧录（`CHANNELS`）未做多目标硬件验证。
- STM32F103 目标仅代码支持，未实机验证。
- `wifi_serial.py` 是 TCP 控制台，不是 Windows 虚拟 COM 口；需要 COM 口的软件需另加虚拟串口桥。
- `dap_smoke.py`、`dap_vendor.py` 仍是 HID 时代工具，Bulk v2 下需要适配。
- 无线 TCP 无认证/加密，未做 mDNS/自动发现。
- `pyocd_gd32_pll.py` 和 `gd32f303_pll120.cfg` 只针对 GD32F303 / 8 MHz HXTAL；USB 端还没有复用
  `offline_flash` 的通用快速下载协议（OpenOCD/pyOCD 只能使用自己的 CMSIS-DAP flash loader）。

---

## 17. 主要文件

| 文件 | 说明 |
|---|---|
| [`ports/esp32/boards/ESP32_S3_DAP/mpconfigboard.h`](ports/esp32/boards/ESP32_S3_DAP/mpconfigboard.h) | 板级配置：USB、MSC、LED、I2C |
| [`ports/esp32/mod_dap.c`](ports/esp32/mod_dap.c) | `dap` 模块、请求钳制、核心互斥 |
| [`ports/esp32/mp_usbd_dap.c`](ports/esp32/mp_usbd_dap.c) | USB Bulk v2 DAP 传输 |
| [`ports/esp32/mp_usbd_dyn_desc.c`](ports/esp32/mp_usbd_dyn_desc.c) | MSC 运行期描述符过滤 |
| [`ports/esp32/dap_uart.c`](ports/esp32/dap_uart.c) | 目标 UART 桥与原始 UART 接口 |
| [`ports/esp32/mod_offline_flash.c`](ports/esp32/mod_offline_flash.c) | 离线烧录 C 模块 |
| [`ports/esp32/msc_disk.c`](ports/esp32/msc_disk.c) | 虚拟 U 盘磁盘回调 |
| [`wifi_dap.py`](wifi_dap.py) | WiFi DAP / 无线虚拟串口服务 |
| [`pyocd_wifi.py`](pyocd_wifi.py) | PC 端 WiFi pyOCD 后端 |
| [`pyocd_gd32_pll.py`](pyocd_gd32_pll.py) | pyOCD user script：GD32F303 有线烧录加速 |
| [`gd32f303_pll120.cfg`](gd32f303_pll120.cfg) | OpenOCD target 配置：GD32F303CC 120 MHz / SWD 20 MHz |
| [`wifi_serial.py`](wifi_serial.py) | PC 端无线串口终端 |
| [`boot.py`](boot.py) | MicroPython 默认 boot.py；不再包含自定义逻辑 |
| [`ports/esp32/boards/ESP32_S3_DAP/modules/board_defaults.py`](ports/esp32/boards/ESP32_S3_DAP/modules/board_defaults.py) | 生成的 `main.py` 模板（含 DAP/串口启动和离线烧录代码） |
| [`ports/esp32/modules/_boot.py`](ports/esp32/modules/_boot.py) | VFS 挂载和首次初始化触发 |
| [`offline_flash_boot.py`](offline_flash_boot.py) | 旧的离线烧录单文件模板 |
| [`DAP-HANDOFF.md`](DAP-HANDOFF.md) | 开发记录、踩坑与待办 |
