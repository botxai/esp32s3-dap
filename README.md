# ESP32-S3 CMSIS-DAP 调试器

[简体中文](README.md) | [English](README.en.md)

一个基于 MicroPython 的 ESP32-S3 CMSIS-DAP 调试探针，支持：

- 有线 **USB Bulk v2 CMSIS-DAP**；
- **WiFi CMSIS-DAP**（TCP 5555）；
- **目标 UART 桥**（USB CDC 或 TCP 5556）；
- **离线目标烧录**（FLM-on-RAM）和 USB MSC；
- 正常的 MicroPython REPL 和 NVS 运行时配置。

这是一个 **overlay 项目**，不是完整的 MicroPython fork。仓库只保存 ESP32-S3 DAP 的板级文件、探针代码、PC 工具和文档，并固定一个上游 MicroPython 基础提交；构建脚本会自动拉取该提交、初始化子模块、应用覆盖文件并构建固件。

> 本项目采用 **GNU General Public License v3.0（GPL-3.0）**：允许免费使用、修改、分发和商业使用；分发修改版或衍生作品时必须继续按 GPL-3.0 开源并提供对应源码；详见[许可证与致谢](#许可证与致谢)。

> 详细中文使用手册见 [DAP-MANUAL.md](DAP-MANUAL.md)，开发记录、实测数据和踩坑说明见 [DAP-HANDOFF.md](DAP-HANDOFF.md)。

## 功能特性

- 通过 ESP32-S3 USB OTG 实现 CMSIS-DAP v2（Bulk），带 MS OS 2.0/WCID，Windows 下自动绑定 WinUSB，无需手动安装驱动。
- 无线 CMSIS-DAP 通过 TCP 5555 提供，配合 [pyocd_wifi.py](pyocd_wifi.py) 使用。
- 目标 UART 桥：USB CDC 或 TCP 5556，配合 [wifi_serial.py](wifi_serial.py) 使用。
- 有线与无线 DAP 可独立运行：USB mode 控制有线 DAP，`usbmode.wifi()` 控制无线 DAP。
- 支持 pyOCD、OpenOCD 和 EIDE 烧录/调试目标。
- 支持从 `/main.py` 进行离线烧录，包含 FLM-on-RAM 和目标 PLL 加速选项。
- USB MSC 虚拟磁盘（8 MB `usbmsc` FAT 分区）。
- 使用 NVS 保存配置：`usbmode.get()`、`usbmode.wifi()`、`usbmode.msc()`。
- `/main.py` 模板在 VFS 首次初始化时自动生成；`/boot.py` 使用 MicroPython 默认文件。

## 硬件

测试板：自定义 **ESP32-S3**，16 MB Flash，8 MB Octal PSRAM。

| ESP32-S3 GPIO | 功能 |
|---|---|
| GPIO10 | 目标 SWCLK |
| GPIO8 | 目标 SWDIO |
| GPIO6 | 目标 nRESET（可选） |
| GPIO4 | 目标 UART TX |
| GPIO5 | 目标 UART RX |
| GPIO2 / GPIO1 | I2C0 SCL / SDA |
| GPIO48 | 板载 WS2812 状态 LED |
| GPIO43 / GPIO44 | UART0（FTDI）REPL |

已验证目标：**GD32F303CCT6**（Cortex-M4，SWD，8 MHz HXTAL）。STM32F103 有代码路径，但尚未做硬件验证。

## 仓库结构

| 路径 | 用途 |
|---|---|
| `ports/`、`shared/` | 覆盖到固定 MicroPython 源码树上的板级/探针文件 |
| `wifi_dap.py` | 冻结进固件的 WiFi CMSIS-DAP 和 TCP UART 服务 |
| `boot.py` | MicroPython 默认 `boot.py` 的参考副本 |
| `pyocd_wifi.py` | 给 pyOCD 增加无线 DAP 的 Interface 后端 |
| `pyocd_gd32_pll.py` | GD32F303 复位后拉高 PLL 的 pyOCD 用户脚本 |
| `gd32f303_pll120.cfg` | OpenOCD 的 GD32F303 配置，支持 120 MHz / SWD 20 MHz |
| `wifi_serial.py` | PC 端无线目标串口终端 |
| `tools/hex2bin.py` | Intel HEX 转 flat binary |
| `offline_flash_boot.py` | 旧的单文件离线烧录模板（参考） |
| `dap_smoke.py`、`dap_vendor.py` | 旧 HID 时代工具，见“限制”说明 |
| `scripts/bootstrap.sh` | 拉取 MicroPython、初始化子模块、应用 overlay |
| `scripts/build.sh` | 自动 bootstrap 后构建固件 |
| `scripts/apply-overlay.sh` | 把 overlay 同步到已有 MicroPython 构建树（不 reset） |
| `micropython-base.txt` | 固定的 MicroPython 上游提交 |
| `DAP-MANUAL.md` | 详细中文使用手册 |
| `DAP-HANDOFF.md` | 开发记录、实测数据和踩坑说明 |

本仓库有意 **不包含** 原开发环境中的 TinyUSB 本地 override、子模块指针改动和第三方源码压缩包；构建使用固定 MicroPython 基础提交自带的依赖版本。

## 构建

依赖：

- Linux 或 WSL（推荐），git、make、Python 3
- 已激活的 **ESP-IDF 5.5.6**
- ESP-IDF 需要的 C/C++ 主机工具链

```bash
git clone <your-fork-url>/esp32s3-dap.git
cd esp32s3-dap

# 先按你的 EIM/ESP-IDF 环境激活 5.5.6，例如：
# source ~/.espressif/tools/activate_idf_v5.5.6.sh

./scripts/build.sh
```

`build.sh` 会调用 `bootstrap.sh`，按 `micropython-base.txt` 中的基础提交（`ea71abfc106cee861e35d1b910df593782f2d843`）检出 MicroPython、初始化子模块、复制 overlay，然后执行：

```text
make -C .deps/micropython/ports/esp32 BOARD=ESP32_S3_DAP
```

产物：

```text
.deps/micropython/ports/esp32/build-ESP32_S3_DAP/firmware.bin
.deps/micropython/ports/esp32/build-ESP32_S3_DAP/micropython.bin
```

可用环境变量：

- `MPY_DIR`：使用已有的专用 MicroPython 检出目录，而不是 `.deps/micropython`；
- `MPY_URL`：覆盖 MicroPython 的 clone 地址；
- `JOBS`：并行构建数。

`MPY_DIR` 会被当作一次性的构建目录：`bootstrap.sh` 会把受版本控制的文件重置到固定基础提交，再应用 overlay。不要把它指向包含未提交修改的工作目录。

### 使用已有的 MicroPython 构建树

如果你已经有 `~/micropython` 和 ESP-IDF 环境，只想把本仓库的代码同步过去编译，不需要重新 clone：

```bash
# 在 esp32s3-dap 仓库根目录执行；默认目标是 $HOME/micropython
./scripts/apply-overlay.sh

# 也可以显式指定路径
./scripts/apply-overlay.sh ~/micropython

# 或者使用 MPY_DIR
MPY_DIR=~/micropython ./scripts/apply-overlay.sh
```

脚本会覆盖目标树中的 `ports/`、`shared/` 和 `wifi_dap.py`，不会执行 `git checkout/reset`，也不会更新子模块；如果目标树不包含固定基础提交，脚本会给出警告。之后用现有 ESP-IDF 环境编译：

```bash
source ~/.espressif/tools/activate_idf_v5.5.6.sh
make -C ~/micropython/ports/esp32 BOARD=ESP32_S3_DAP
```

也可以在仓库根目录执行 `make sync`（默认同步到 `~/micropython`）。

第一次 bootstrap 会下载 MicroPython 和子模块，时间可能较长；第一次构建还需要网络访问，因为 ESP-IDF 组件管理器要从 GitHub 拉取固定版本的 TinyUSB fork。

## 烧录

完整镜像（bootloader + 分区表 + 应用）：

```powershell
esptool --chip esp32s3 --port <PORT> --baud 460800 write-flash 0x0 firmware.bin
```

完整烧录会覆盖 NVS（包括 WiFi 凭据、USB mode、USB 序列号），可能需要重新配置。

仅更新应用（保留 NVS 和 VFS）：

```powershell
esptool --chip esp32s3 --port <PORT> --baud 460800 write-flash 0x10000 micropython.bin
```

应用镜像必须能放入现有的 `factory` app 分区。

## 首次启动与配置

- `/boot.py` 是 MicroPython 默认文件。
- `/main.py` 只在 VFS 首次初始化时生成，包含 DAP/UART 启动逻辑和离线烧录代码。
- 没有 `/boot.json`，也没有 JSON 配置。
- `usbmode.get()` 选择 USB mode：`1` 表示 TinyUSB（CDC + 有线 DAP），`0` 表示 USB Serial/JTAG（没有有线 DAP）。
- `usbmode.wifi()` 选择是否启动无线 DAP，默认 `0`（关闭）。
- 目标 UART 默认使用 UART1（TX=GPIO4，RX=GPIO5，115200），由 `/main.py` 中的 `SERIAL` 选择。

启用无线 DAP：

```python
import usbmode
usbmode.wifi(1)
usbmode.reboot()
```

WiFi 凭据通过 `wifi_dap.save_credentials(...)` 保存在 NVS 中，不会进入本仓库。

如果从旧开发固件升级，删除板子上的旧 `/boot.py` 和 `/boot.json`，并上传新的 `/main.py` 模板或重新初始化 VFS。旧的定制 `boot.py` 可能会按旧逻辑启动第二个 DAP 服务。

## 使用方法

有线 DAP（USB）：

```powershell
pyocd list
pyocd cmd -t gd32f303cc -c "read32 0xE000ED00"
```

在 **EIDE** 中选择 PyOCD 或 OpenOCD，使用 USB 探针即可；OpenOCD 可以使用本仓库的 `gd32f303_pll120.cfg`。EIDE 不能直接选择无线 DAP。

无线 DAP（先 `usbmode.wifi(1)` 并重启）：

```powershell
python pyocd_wifi.py --host <board-ip> list
python pyocd_wifi.py --host <board-ip> cmd -t gd32f303cc `
    -u wifi-<board-ip>-5555 -c "read32 0xE000ED00"
```

目标串口（WiFi）：

```powershell
python wifi_serial.py --host <board-ip>
```

离线烧录：在 `/main.py` 中修改 `AUTO_FLASH`、`FIRMWARE`、`TARGET`、`CHANNELS`、`FLASH_BASE`、`PLL` 等常量。设置 `AUTO_FLASH = True` 后每次开机都会烧录；也可以在 REPL 中调用：

```python
import main
main.flash_all()
```

MSC：

```python
import usbmode
usbmode.msc(1)
usbmode.reboot()
```

## 限制

- 无线 DAP 是 TCP/网络服务，**不会**作为 USB 设备枚举；EIDE 不能直接选择它。
- OpenOCD 没有接入本项目的无线 TCP 传输；需要使用 OpenOCD/EIDE 时请走有线 USB。
- 无线 TCP 没有认证也没有加密，只在可信的 2.4 GHz 网络中使用。
- 同一时间只能有一个调试主机或离线烧录任务访问目标。
- 仅支持 SWD；没有实现 JTAG 调试和 SWO trace。
- ESP32-S3 可用的 USB IN endpoint 只有 4 个；目标 UART 桥同一时间只能属于 USB CDC 或 WiFi TCP。
- 无线 DAP 与 MicroPython 共享 GIL，较重的 Python 任务可能导致 pyOCD 超时。
- 离线烧录只在 GD32F303CCT6 上验证；多通道和 STM32F103 路径尚未做硬件验证。
- `dap_smoke.py` 和 `dap_vendor.py` 是旧 HID 时代工具，不适用于当前的 Bulk v2 固件。

完整说明请见 [DAP-MANUAL.md](DAP-MANUAL.md)，开发历史和故障排查请见 [DAP-HANDOFF.md](DAP-HANDOFF.md)。

## 许可证与致谢

本项目原创代码和文档采用 **GNU General Public License v3.0（GPL-3.0）**，完整条款见 [LICENSE](LICENSE)。这是 OSI 认可的开源许可证，允许免费使用、修改、分发和商业使用；但如果你分发修改版或衍生作品，必须继续按 GPL-3.0 开源并提供对应源码，不能闭源换壳分发。

如果发布固件二进制，请同时提供本仓库、固定 MicroPython 基础提交以及构建所需的第三方源码和许可证，以满足 GPL 的对应源码要求。

第三方组件保留各自的许可证，见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 和 [LICENSES/](LICENSES)。`ports/esp32/dap/` 下的 CMSIS-DAP 核心来自 Espressif ESP32-DAPLink 和 ARM CMSIS-DAP（Apache-2.0）；MicroPython 和 TinyUSB 使用 MIT License；ESP-IDF 使用 Apache-2.0。这些第三方许可证的声明要求仍需遵守；MIT 与 Apache-2.0 通常与 GPL-3.0 兼容。

离线烧录模块内嵌的 `GD32F30x_HD.FLM` 来自 GigaDevice DFP，属于厂商代码，不属于本项目原创；在 GPL 项目中再分发它之前，需要确认 GigaDevice DFP 的许可条款是否允许。
