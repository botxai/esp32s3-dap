# ESP32-S3 CMSIS-DAP 调试器 — 交接文档

> 最后更新：2026-12-19
> 项目源码仓库：`~/esp32s3-dap`（GitHub: `botxai/esp32s3-dap`）
> 目标板：自定义 `ESP32_S3_DAP`（ESP32-S3）
> 用户说明书：[`DAP-MANUAL.md`](DAP-MANUAL.md)

---

## 开发位置

以后项目源码的修改都在独立仓库 `~/esp32s3-dap`（GitHub: `botxai/esp32s3-dap`）进行；`~/micropython` 只作为完整的 MicroPython 构建树。

日常开发流程：

1. 在 `~/esp32s3-dap` 修改 `ports/`、`shared/`、`wifi_dap.py` 等；
2. 同步到现有构建树：

   ```bash
   cd ~/esp32s3-dap
   ./scripts/apply-overlay.sh ~/micropython
   ```

3. 用现有 ESP-IDF 5.5.6 编译：

   ```bash
   source ~/.espressif/tools/activate_idf_v5.5.6.sh
   make -C ~/micropython/ports/esp32 BOARD=ESP32_S3_DAP
   ```

4. 测试通过后，在 `~/esp32s3-dap` 提交并推送。

注意：`apply-overlay.sh` 会覆盖目标树中的 `ports/`、`shared/` 和 `wifi_dap.py`，不会执行 `git checkout/reset`，也不会更新子模块。


## 0. 现状一句话

**有线（USB Bulk v2）和无线（WiFi TCP）都已经能当 CMSIS-DAP 探针用，虚拟串口（目标 UART 桥）也通了。**
有线已从 HID 升级到 Bulk v2 + WCID（WinUSB）：`pyocd list` 能识别、DAP_Info 可读（packet_size **508**，见坑 19）。

**SWD 已接真实目标 GD32F303 验证：P0 全部完成（CPUID 读 / pyocd flash / nRESET / 虚拟串口）。**
`pyocd cmd -t gd32f303cc -c "read32 0xE000ED00"` → `0x410FC241`；`pyocd flash` 已通（27648 bytes，exit 0）。
AP 写（idle_cycles）、dap_uart DTR/上拉、块读 count mismatch 都已修（坑 17/18/19 + 第 7 节）。

**已完成**：DAP/目标 UART 自启逻辑在 `/main.py` 的 `start_services()` 中，读取内部 NVS 配置（`usbmode.get()` 控制有线 DAP，`usbmode.wifi()` 控制无线 DAP，默认关闭）；`/boot.py` 使用 MicroPython 默认文件，没有 `/boot.json`；`main.py` 只在 VFS 首次初始化时生成，同时包含离线烧录模板（`AUTO_FLASH` 默认 False）。离线烧录、有线/无线真实目标验证、无线虚拟串口均已完成。
**MSC 运行期开关已完成**（默认关，`usbmode.msc(0/1)`，重启生效），见 3.2 / 7。

已验证：
```
$ pyocd list
  #   Probe/Board                          Unique ID     Target
  0   Espressif Systems Espressif Device   <serial>      n/a

$ python pyocd_wifi.py --host <ip> list
  0   Espressif Systems Espressif Device   <serial>      n/a
  1   Espressif WiFi DAP                   wifi-<ip>-5555   n/a
```

---

## 1. 环境与工具

| 项 | 值 |
|---|---|
| 仓库 | 本仓库（overlay） |
| ESP-IDF | 5.5.6（按本机工具链安装） |
| 激活脚本 | `source ~/.espressif/tools/activate_idf_v5.5.6.sh`（**不要用 export.sh**） |
| 构建 | 在仓库根目录执行 `./scripts/build.sh` |
| 干净全量构建 | `make BOARD=ESP32_S3_DAP BUILD=build-verify-ESP32_S3_DAP`（约 100 秒） |
| 产物 | `build-ESP32_S3_DAP/firmware.bin`（完整镜像，约 1.85MB） |
| PC 侧工具 | Python 3 + pyOCD 0.46.1、esptool 5.7、mpremote 1.29（按本机环境安装） |
| 串口 | FTDI UART0（REPL）通常 COM14；mode 1 时 USB CDC 出现（例如 COM18）；mode 0 时 USB-Serial/JTAG（VID:PID `303a:1001`）。**序号会变，永远用 `mpremote connect list` 查** |

**WSL 里没有真实 COM 口**（只有 `/dev/ttyS0-3`），串口/烧录/REPL 全部必须在 Windows 侧做。
编译必须在 WSL（要 IDF 工具链）。

> 激活脚本要写成脚本文件再 `wsl bash /tmp/x.sh`，内联 `bash -lc 'source ...'` 可能静默失效；
> 另外脚本里**不要加 `set -u`**，激活脚本引用了未定义的 `$1` 会直接中断。

---

## 2. 硬件实测事实

esptool `flash-id` 读出来的：

| 项 | 实测值 | 备注 |
|---|---|---|
| 芯片 | ESP32-S3 (QFN56) rev v0.2，40MHz 晶振 | |
| MAC | `<board-mac>` | |
| Flash | **16MB**（Boya，68/4018，eFuse quad） | 文档原先写 4MB 是错的 |
| PSRAM | **8MB** | ✅ 已改 octal 模式（`boards/sdkconfig.spiram_oct`），启动正常，`idf_heap_info(4)` 显示 8MB 可用 |
| USB 端点 | **只有 4 个可用 IN 端点**（EP1–EP4） | 这是硬限制，见坑 5 |

**引脚分配（当前）**

| 用途 | 引脚 | 备注 |
|---|---|---|
| SWCLK | GPIO10 | dedicated GPIO 位带，运行时可改 |
| SWDIO | GPIO8 | 同上 |
| nRESET | GPIO6 | 默认 GPIO6；`dap.set_pins(reset=GPIOx)` 可改、`-1` 禁用 |
| I2C0 | GPIO1 / GPIO2 | 原来的 9/8 与 SWDIO 冲突，已改 |
| 目标 UART（dap_uart） | GPIO4 (TX) / GPIO5 (RX) | 运行时可改 |
| WS2812 | GPIO48 | 板载 RGB |

---

## 3. 已实现的功能与 API

### 3.1 `dap` 模块（C，`ports/esp32/mod_dap.c`）

```python
dap.info()      # {'version','packet_size','packet_count','protocol','swclk','swdio','clock','reset'}
dap.set_pins(swclk=10, swdio=8, reset=-1)   # 改脚立即生效，不用重启
dap.get_pins()  # (swclk, swdio, reset)
dap.process(b'\x00\xf0')  # 原始 CMSIS-DAP 命令
dap.connect() / dap.disconnect()
dap.reset_target()          # -> (ok, custom_sequence)
dap.set_clock(4000000)      # -> bool
dap.transfer_configure(retry=100, match_retry=0, match_mask=0)
dap.led(r, g, b)            # 直接控制 WS2812（自检用）
```

要点：
- **`DAP_Setup()` 由 `dap_core_init_once()` 懒调用**（原来全靠 `swd_init()`，而那个函数没人调）
- 请求会先零填充复制到私有缓冲、并**钳制 Transfer/TransferBlock 的 count**（核心自己不检查 packet size）
- 所有 `DAP_ProcessCommand` 都经过 `dap_process_packet()`，它有互斥锁（USB 回调和 WiFi 线程会在两个核上并发）

### 3.2 `usbmode` 模块

```python
usbmode.get()        # 0=SJTAG, 1=TinyUSB(CDC+DAP bulk)；NVS 无记录时默认 1
usbmode.set(1)       # 写入 NVS，重启后生效
usbmode.wifi()       # 无线 DAP 启动开关（默认 0=关）
usbmode.wifi(1)      # 0/1，写入 NVS，重启后决定是否自动启动无线 DAP
usbmode.msc()        # 查 MSC 虚拟 U 盘开关（默认 0=关）
usbmode.msc(1)       # 开启/关闭（0/1），写入 NVS，重启后生效
usbmode.reboot()
usbmode.serial()     # 读 USB 序列号（16 位随机 hex，首次上电生成、存 NVS）
usbmode.new_serial() # 重新生成序列号（存 NVS，重启后生效）
```

`reboot()` 在 mode 1 下会先 `tud_disconnect()` + `usb_usj_mode()` 把 PHY 交还 Serial/JTAG，**否则重启后整个 USB 都不出现**。

序列号是烧录后第一次上电由 `esp_random()` 生成的 16 位随机 hex，存 NVS；重烧固件（清 NVS）会再生成一个新的。

### 3.3 `dap_led`（WS2812 状态灯）

- 蓝 = 主机已连接、目标停止；绿 = 目标运行；灭 = 未连接
- 由 `DAP_config.h` 的 `LED_CONNECTED_OUT` / `LED_RUNNING_OUT` 驱动
- 用 RMT 驱动，**非阻塞**（绝不 `wait_all_done`，否则会饿死 USB 任务）
- 亮度 `MICROPY_HW_DAP_LED_BRIGHTNESS` 默认 32

### 3.4 `dap_uart`（虚拟串口）

```python
dap_uart.start(tx=4, rx=5, baud=115200)
dap_uart.status()   # {'active','tx','rx','baud','connected','from_host','from_uart','loops',...}
dap_uart.stop()
```

- 把目标芯片 UART 桥到**现有的那个 CDC**（PC 上就是一个普通 COM 口）
- 桥接期间 REPL 自动退到 UART0（FTDI），`stop()` 后 CDC 立刻还给 REPL
- **不能开第二个 CDC**：S3 只有 4 个 IN 端点（见坑 5）

### 3.5 `wifi_dap`（无线，纯 Python，在板子上）

```python
import wifi_dap
wifi_dap.save_credentials("<ssid>", "<password>")  # 一次，存 NVS
wifi_dap.load_credentials()                       # ('<ssid>', '<password>')
wifi_dap.erase_credentials()

wifi_dap.auto_start()   # 自动读 NVS 凭据并连接 WiFi，后台线程，返回 True/False
wifi_dap.status()       # {'running','ip','port','connections','requests','error'}
wifi_dap.stop()
wifi_dap.start()        # 阻塞版
wifi_dap.set_quiet(True) # 静默服务日志，避免打断 UART0 raw REPL
```

开机自启由 `/main.py` 的 `start_services()` 根据 `usbmode.wifi()` 决定（默认关闭），见 [`DAP-MANUAL.md`](DAP-MANUAL.md) 4.6 节。
手动启动仍可使用：

```python
import wifi_dap
wifi_dap.auto_start()
```

`auto_start()`（以及 `start()`）会自动从 NVS 读取 WiFi 凭据，并关闭 WiFi modem sleep
（`wlan.config(pm=network.WLAN.PM_NONE)`；否则 TCP 丢包/延迟很大，pyOCD 会超时）。
`/main.py` 的 `start_services()` 使用 `main.py` 中的 `QUIET` 常量（默认 True）调用 `set_quiet()`，
把 WiFi 服务的 IP/监听/连接日志静默掉，避免后台线程在 UART0 上输出、干扰 `mpremote`
raw REPL 握手。

第二个 TCP 端口（默认 5556）把目标 UART 暴露给 `wifi_serial.py`：

```python
wifi_dap.uart_status()  # {'running','port','tx','rx','baud','connections','from_uart','from_host','error'}
```

它使用 `dap_uart` 的 UART1（默认 TX=GPIO4 / RX=GPIO5 / 115200），通过 `dap_uart.acquire()`
独占 UART，并与 USB CDC 桥 `dap_uart.start()` 互斥（先停止一个再用另一个）。
`auto_start(uart_port=5556, uart_tx=4, uart_rx=5, uart_baud=115200)` 可改参数，
传 `uart_port=None` 可关闭第二个端口。

### 3.6 PC 侧工具

| 文件 | 作用 |
|---|---|
| `pyocd_wifi.py` | 给 pyOCD 加一个 Interface 后端，走 TCP 连板子：`python pyocd_wifi.py --host <ip> list` / `cmd` / `flash`；板子同时插着 USB 时用 `-u wifi-<ip>-5555` 指定无线探针 |
| `pyocd_gd32_pll.py` | pyOCD user script：GD32F303 每次 flash 复位后把目标拉 120 MHz，`--script` 使用，可把 256KB 烧录从约 12s 降到 7.5s |
| `wifi_serial.py` | 无线虚拟串口 PC 端终端：`python wifi_serial.py --host <ip> [--hex] [--send AT --duration 2]`（默认连 TCP 5556，交互模式每行自动加 CRLF） |
| `dap_vendor.py` | **旧 HID 工具，不适用于当前 Bulk v2**（固件已移除 HID 接口）；切模式请走 UART0/REPL 的 `usbmode.set()` |
| `dap_smoke.py` | 旧冒烟脚本；探针枚举仍匹配 `DAP HID` 字符串，Bulk v2 下需要适配后才能可靠使用 |

> `dap_vendor.py` / `dap_smoke.py` 是 HID 时代的 PC 工具，升级到 Bulk v2 后没有同步修改。

---

## 4. 构建 / 烧录 / 测试

### 4.1 构建（WSL）

```bash
# 在 esp32s3-dap 仓库根目录
source ~/.espressif/tools/activate_idf_v5.5.6.sh
./scripts/build.sh
```

### 4.2 烧录（Windows）

**烧 `firmware.bin`，地址 0x0**。两种通道：

```powershell
# A. 走 UART（FTDI，最稳；DTR/RTS 已接自动下载电路，不用按 BOOT）
esptool --chip esp32s3 --port COM14 --baud 460800 write-flash 0x0 <firmware.bin>

# B. 走原生 USB 的 USB-Serial/JTAG（要先切 mode 0，更快，8 秒）
esptool --chip esp32s3 --port COM17 --baud 460800 write-flash 0x0 <firmware.bin>
```

> esptool 5.x 语法：全局选项（`--chip/--port/--baud`）在子命令前，子命令用连字符 `write-flash`。

**烧完恢复 WiFi 凭据**（NVS 被覆盖了）：
```python
import wifi_dap
wifi_dap.save_credentials("<ssid>", "<password>")
# usbmode 默认已是 mode 1；若要 USB Serial/JTAG，再 usbmode.set(0)+reboot
```

> NVS 清空后默认是 mode 1（TinyUSB/CDC + DAP）。若下一条烧录要走 B（USB Serial/JTAG），
> 先用 UART0 REPL 执行 `usbmode.set(0); usbmode.reboot()`。

### 4.3 常用 REPL 操作

```powershell
mpremote connect COM14 exec "import dap; print(dap.info())"
mpremote connect COM14 cp local.py :local.py      # 传文件
```

⚠️ `mpremote exec` **会先软复位板子**——会杀掉 `/tmp` 之外的后台线程（比如 wifi_dap 服务）。
想保留服务用 `mpremote resume`，或干脆别在服务运行时用 exec。

### 4.4 PC 侧 pyOCD

```powershell
# 有线
pyocd list
pyocd cmd -t gd32f303cc -c "read32 0xE000ED00"

# 无线（板子同时插着 USB 时用 -u 指定无线探针）
python pyocd_wifi.py --host <ip> cmd -t gd32f303cc -u wifi-<ip>-5555 -c "read32 0xE000ED00"

# 无线虚拟串口（目标 UART，TCP 5556）
python wifi_serial.py --host <ip>
python wifi_serial.py --host <ip> --send AT --duration 2

# 一键冒烟（探针 + REPL，不需要目标板）
python dap_smoke.py
```

GD32F303 的 target 名：`gd32f303cb/cc/ce/cg/rb/rc/re/rg/ri/rk/vb/vc/ve/vg/vi/vk/zc/ze/zg/zi/zk`
（pack `GigaDevice.GD32F30x_DFP` 2.2.1 已装；封装字母 C/R/V/Z，容量字母 C=256KB/E=512KB 等）

---

## 5. 坑清单（按踩坑代价排序）

1. **烧 `firmware.bin` 到 0x0 会覆盖 NVS 分区** → `usbmode` 回落到 0、WiFi 凭据丢失。
   每次烧完都要重设（见 4.2）。
2. **mode 1 下 `usbmode.reboot()` 会把 USB 整个弄没**（CDC 和 SJTAG 都不出现，只能断电）。
   必须在 `esp_restart()` 前调 `usb_usj_mode()`（`usb.c` 里的现成函数，`machine.bootloader()` 也用它）。
   **只调 `tud_disconnect()` 不够**——实测无效。
3. **`mpremote exec` 默认软复位**：会清掉后台服务线程，别把它当成服务在跑的证据。
4. **CDC"假死"其实是 REPL 卡在 raw REPL**：mpremote 会话异常中断后板子停在 raw REPL，
   后续 mpremote 报 `could not enter raw repl`。发一次 Ctrl-C（或走 UART 发任意命令）就恢复。
   **不是供电/USB 硬件问题**。
5. **ESP32-S3 只有 4 个可用 IN 端点**（EP1–EP4）：
   `HID(1) + CDC(2) + CDC(2) = 5` 装不下，Windows 报 `Code 10`。
   把 CDC 缓冲从 256 降到 64 也无效 —— 是端点预算，不是 1024 字节 USB FIFO。
   **这决定了以后加接口的余量**（现在用了 3 个，留 1 个）。
6. **MicroPython 会抢 CDC 数据**：`tud_cdc_rx_cb` 在数据到达时立刻把 TinyUSB FIFO 搬进
   `stdin_ringbuf`，任何想直读 CDC 的代码都会看到空。解法是 `mp_usbd_cdc_rx_filter` 钩子
   （桥接激活时让回调直接返回）。
7. **`tud_cdc_n_read_flush()` 是丢弃数据**，不是"重新武装端点"。加错一次会把数据清空。
8. **`DAP_Setup()` 必须调用**：原代码只在 `swd_init()` 里调，而 `swd_init()` 没有任何调用者。
   不调用时 `DAP_Data` 全零 → retry/turnaround/clock 全是 0，SWD 基本没法用。
9. **DAP 核心不钳制 transfer count**：`TransferBlock` 按请求里的 16-bit count 直接写
   `3+4*count` 字节。必须在调用前钳制（现在由 `dap_clamp_request()` 做，HID 路径上限 15 字）。
10. **弱符号覆盖在同一个 archive 里不生效**：`DAP_ProcessVendorCommand` 是 `__WEAK`，
    强定义在 `DAP_vendor.c` 里**永远不会被链接器抽出来**（`DAP.c` 已经在同一个 libmain.a 里
    满足了引用）。同理，HID 回调必须用 `-Wl,-u,...` 强拉。
11. **`MP_QSTR_task` 和冻结模块里的枚举重名**，编译报 `redeclaration of enumerator`；换个名字。
12. **esptool 5.x 改了语法**：`write_flash` → `write-flash`，全局选项在前。
13. **WSL 没有真实 COM 口**，串口相关全部走 Windows 侧。
14. **DSH 的 write 建新文件可以，edit/覆盖已存在的 WSL 文件报 `GetFileSecurityW EIO`**：
    改已有文件要写个 Python 脚本到 `/tmp/` 再 `wsl python3 /tmp/x.py` 执行。
15. **RMT 驱动 WS2812 不能阻塞**：在 USB 回调里 `rmt_tx_wait_all_done()` 会饿死 USB 任务。
16. **重启后 mpremote 立刻连接经常失败**（板子还在打启动日志）：重试几次或等 6 秒。
17. **`dap_uart`「主机→目标」方向被 `tud_cdc_n_connected()` 卡住**：该函数只有主机拉高 DTR 才
    返回真，很多串口助手不拉 DTR，于是主机发的字节卡在 CDC RX FIFO 里出不去；接收方向没这个
    判断，所以症状是「只能收、不能发」。已去掉该门控（`tud_cdc_n_available()` 没数据时本来就
    返回 0，这个门控多余且有害），提交 `f5e7bea4c`。
18. **`dap_uart` 的 RX 脚没上拉**：`uart_set_pin()` 不会给 RX 加上拉。目标复位/启动期间 TX 脚
    悬空，ESP32 RX 也悬空，接收器把线上噪声解成乱码（表现为目标启动打印前面一串 `�`）。解法：
    配好 UART 引脚后 `gpio_set_pull_mode((gpio_num_t)rx, GPIO_PULLUP_ONLY)`，提交 `b469938db`。
19. **`pyocd flash` 卡在「块读 count mismatch」**：`dap_clamp_request()` 原来按「总传输数」钳制
    DAP_Transfer 的 count，但响应只对每个 READ 带 4 字节数据（WRITE 不带）；pyOCD 会把 CSW/TAR 写
    和 DRW 读批在同一条 DAP_Transfer 里，按总 count 钳制就会把末尾的读截掉、返回的 count 比主机期望
    少，报 count mismatch。改法：解析请求数 READ 数，只钳 READ（提交 `c5de5b6cf`）。
    另：逻辑包大小 512 会让满块读响应正好 512 字节（8×64 整包），Windows/WinUSB 无短包无法判结束，
    且 TinyUSB 的 ZLP 又发在下一个响应之后。把 `DAP_PACKET_SIZE`/`DEBUG_PROBE_PACKET_SIZE` 降到 508
    让满块读响应以短包收尾（同提交）。

20. **`pyocd_wifi.py` 的 TCP 帧长不能跟随 pyOCD 的 `Interface.packet_size`**：板端 `wifi_dap.py` 每帧固定
    512 字节；pyOCD 拿到 DAP_Info 后会把 interface.packet_size 改成 508。若 write/read 用这个值，
    会和板端 512 帧错位并超时。现在用独立的 `TRANSPORT_PACKET_SIZE = 512`，逻辑包大小仍由 pyOCD 协商。
21. **`wifi_dap.auto_start()` 之前没有读取 NVS 凭据**：只有 `start()` 读了，boot.py 里 `auto_start()`
    会把 `None` 传给 `_connect()` → `Wifi SSID Invalid`。已修，auto_start 现在和 start 一样读 NVS。
22. **ESP32 WiFi modem sleep 会让无线 DAP 超时**：默认 `pm=1` 实测 50% ping 丢包、约 861ms 延迟，
    pyocd 直接超时；`wifi_dap._connect()` 已设 `wlan.config(pm=network.WLAN.PM_NONE)`，之后 5–9ms、0 丢包。
23. **USB 和 WiFi 探针同时存在**：`pyocd_wifi.py list` 会列出两个探针，`cmd`/`flash` 会交互式要求选择；
    用 `-u wifi-<ip>-5555`（或 `--uid`）指定 WiFi 探针，或拔掉 USB。

24. **无线虚拟串口和 USB `dap_uart` 共用 UART1，不能同时开**：`wifi_dap` 通过 `dap_uart.acquire()`
    独占 UART1（GPIO4/5，默认 115200），USB CDC 桥用 `dap_uart.start()`；后启动者会报
    `UART is in use by wireless serial` / `UART CDC bridge active`，先 `stop()`/`release()` 掉另一个。
25. **USB DAP 响应不能按“已写入 TX FIFO”就认为发完**：TinyUSB vendor stream 一次只发 64 字节，
    `tud_vendor_tx_cb(sent_bytes)` 是分包回调。按“已写入 FIFO”清 `s_tx_busy` 会让排队命令的下一条响应拼进上一条
    的 bulk IN 包（`pyocd read32 1020` 报 `memory transfer failed`，日志里上一条响应多出下一条的命令字节）。
    现在按 `s_tx_done += sent_bytes` 判断；响应长度是 64 的整数倍时等 ZLP 完成（`sent_bytes == 0`）后再发下一条。

---

## 6. 代码状态

`git log --oneline`（本次工作的全部提交，29 个）：

```
e2d1b3c90 ports/esp32/dap: count write data bytes in DAP_Transfer framing
a32669b95 ports/esp32/dap: make the SWD bit-bang delay loop volatile
fa9e8f358 boards/ESP32_S3_DAP: default the nRESET pin to GPIO6
7eb77b912 ports/esp32/dap: fix DAP_TransferBlock framing for reads
b0c16ecdb boards/ESP32_S3_DAP: freeze wifi_dap.py into the firmware
367561b61 ports/esp32: random USB serial number, persisted in NVS
fd0fad98c ports/esp32: put the MSC drive on a dedicated usbmsc partition
8795ffb94 ports/esp32: expose the vfs partition as a USB MSC drive
a4051851f boards/ESP32_S3_DAP: use octal (OPI) PSRAM mode
cda11d34d ports/esp32: upgrade CMSIS-DAP to v2 bulk (WinUSB + WCID)
fef458eda DAP-HANDOFF: rewrite as a self-contained handoff for a fresh session
5f8aa91a4 dap_uart: make the target UART bridge actually pass bytes
d1660f5dd ports/esp32: add dap_uart, a target UART bridge on the CDC port (WIP)
37b3a50ab wifi_dap: non-blocking auto_start(), status() and stop()
5f505dd88 ports/esp32: serialise access to the CMSIS-DAP core
c2e88afcf wifi_dap: keep the WiFi credentials in NVS instead of the source
eac44ef33 tools: CMSIS-DAP over WiFi (raw DAP packets on TCP + pyOCD interface)
321572a24 DAP-HANDOFF: the CDC wedge is a stuck raw REPL, not a hardware fault
6d86687ad ports/esp32: recover the DAP probe over HID (vendor command + non-blocking LED)
9cd6e21d0 ports/esp32: release the USB PHY before restarting in usbmode.reboot()
24e2e1b08 ports/esp32: drive the onboard WS2812 as a DAP status LED
c3b1beae5 dap_smoke: add --set-mode and prefer the board console over Bluetooth ports
f59bb177a DAP-HANDOFF: record the HID/multi-packet bring-up results
29df470b1 tools: add dap_smoke.py and record the probe's real hardware
a44a4516c ports/esp32: make DAP_PACKET_COUNT overridable from the board config
3d7195939 ports/esp32: pipeline CMSIS-DAP HID requests (DAP_PACKET_COUNT=8)
fa54ea87a ports/esp32: add high-level helpers to the dap module
2d9d56dc8 ports/esp32: implement CMSIS-DAP nRESET
c628d64c7 ports/esp32: add ESP32-S3 CMSIS-DAP debug probe over USB HID
```

**独立项目说明**：
- 本仓库以 overlay + 固定 MicroPython 基础提交构建，不包含原开发环境中的子模块指针改动、TinyUSB 本地 override 或第三方源码压缩包。

新增/改动的关键文件：

| 文件 | 说明 |
|---|---|
| `ports/esp32/dap/` | 从 ESP32-DAPLink 拷来的 CMSIS-DAP 核心（见该目录 README 的来源说明） |
| `ports/esp32/mod_dap.c/.h` | `dap` 模块 + 核心互斥锁 + 厂商命令 |
| `ports/esp32/mp_usbd_dyn_desc.c` | 运行期按 `usbmode.msc()` 过滤 MSC 接口的 USB 配置描述符 |
| `ports/esp32/mp_usbd_hid.c` | HID 回调 + 响应 FIFO（命令流水线） |
| `ports/esp32/dap_led.c/.h` | WS2812 状态灯 |
| `ports/esp32/dap_uart.c/.h` | 目标 UART ↔ CDC 桥 |
| `ports/esp32/esp32_modusbmode.c/.h` | `usbmode` + PHY 释放 |
| `wifi_dap.py`、`pyocd_wifi.py`、`pyocd_gd32_pll.py`、`gd32f303_pll120.cfg`、`wifi_serial.py`、`dap_vendor.py`、`dap_smoke.py` | 仓库根目录的工具/服务 |

---

## 7. 待做（按优先级）

### SWD 实测（GD32F303CCT6，进行中）— 2026-12-14

目标板已到货（GD32F303CCT6，Cortex-M4），买了成品 DAP 对照（确认能烧、DPIDR 0x2BA01477）。
**测试时成品 DAP 要断开**，避免两根 SWD 线争抢目标。

**结论：DP 读/写、AP 读/写全通。AP 写 bug 已定位并修复（根因 = 默认 `idle_cycles=0`，GD32F303 需要 ≥2）。**

#### 已修复（本次 4 个提交）

| 提交 | 修复 | 现象 |
|---|---|---|
| `7eb77b912` | DAP_TransferBlock 读命令长度：读(RnW=1)不该有 count*4 数据字节 | pyocd `command mismatch` / `Timeout reading from probe` |
| `a32669b95` | `PIN_DELAY_SLOW` 的空 `while(--count)` 被 -O2 优化掉 → 加 `volatile` | SWD 时钟快几十倍 → `No ACK` |
| `e2d1b3c90` | DAP_Transfer 长度解析漏算每个写(RnW=0)后面的 4 字节数据 | pyocd `expected DAP_SWJ_SEQUENCE`（AP 发现失败） |
| `fa9e8f358` | nRESET 默认 GPIO6 | （顺带） |

#### 当前状态矩阵（用 `dap.process` 裸命令实测）

| 操作 | 请求字节 | 结果 |
|---|---|---|
| DPIDR 读 | `[0x05,0,1,0x02]` | ✅ 0x2BA01477 |
| ABORT 写 | `[0x05,0,1,0x00,0x1e,0,0,0]` | ✅ |
| CTRL/STAT 读 | `[0x05,0,1,0x06]` | ✅ 0xF0000040 |
| CTRL/STAT 写 | `[0x05,0,1,0x04,...]` | ✅ |
| SELECT 写 | `[0x05,0,1,0x08,0,0,0,0]` | ✅（check-write 的 RDBUFF 回读也 OK） |
| AP IDR 读 | `[0x05,0,1,0x0F]`（先 SELECT=0x000000F0） | ✅ 0x24770011 |
| **CSW 写** | `[0x05,0,1,0x01,0x12,0,0,0]` | ✅ 050101（默认 idle_cycles=8 后；修复前 idle=0 时 ❌ 050105） |

**关键现象**：CSW 写（AP 写）返回 `050105`（count=1、status=5）。count=1 说明 ACK 是 OK、
写数据已被目标接收；status=5 来自写完之后 CMSIS-DAP 核心**自动做的 check-write 验证**
（读 RDBUFF 0x0E，`DAP.c` 第 941-947 行），那条 RDBUFF 读变成了 NO_ACK(0b111)。之后目标对
任何读都不再应答（全 NO_ACK）。

对照：DP 写（SELECT 写 data=0x12）返回 `050101`、RDBUFF 回读 `050101...`（OK）。也就是说
**同一段写数据相位代码对 DP 写没问题、对 AP 写有问题** —— 所以不是写数据 parity / 数据值 /
时钟 / 回转周期的问题，而是「AP 写」这个组合特有的。

#### 已排除的因素（都试过、无影响）

- CSW 值：`0x02` / `0x12` / `0x23000052` / `0xA2000052` / `0xA2000012`（含 DbgSwEnable 位）——都失败
- SWD 时钟：1 MHz 和 100 kHz 都失败
- `turnaround`（DAP_SWD_Configure 值 0 / 1）、`data_phase`（值 0 / 4）——都失败
- 写数据值：SELECT 写 data=0x12 正常 → 不是 data 值问题
- 上电：写 CTRL/STAT 的 CDBGPWRUPREQ/CSYSPWRUPREQ 后再试 —— 无影响
- SELECT/APSEL：AP IDR 读成功证明 APSEL=0 正确

#### 根因与修复（2026-12-14 已解决）

**根因**：GD32F303 的 SWD-DP 在收到一次 AP 写后需要 ≥2 个时钟周期才能消化 posted write。
CMSIS-DAP 在每次写之后自动做 check-write（读 RDBUFF 0x0E 验证写入，`DAP.c` 941-947 行）。
默认 `idle_cycles=0` 时，check-write 的 RDBUFF 读紧接着 AP 写发出，目标还没准备好 → ACK 读成
`0b101`（protocol error，不是干净 NO_ACK），随后目标对任何读都不再应答。DP 写很快、AP 读是
posted read，都不受影响，所以现象只出现在「AP 写」这一种组合。

**验证**（`dap.process` 裸命令 + `DAP_TransferConfigure` 设 `idle_cycles`）：

| idle_cycles | CSW 写响应 | 随后 RDBUFF 读 |
|---|---|---|
| 0 | `050105` ❌ | `050007` NO_ACK |
| 1 | `050105` ❌ | `050007` NO_ACK |
| 2 | `050101` ✅ | `050101...` ✅ |
| 4 / 8 | `050101` ✅ | `050101...` ✅ |

**修复**（两层，缺一不可）：
1. `ports/esp32/mod_dap.c` 的 `dap_core_init_once()` 在 `DAP_Setup()` 之后把
   `DAP_Data.transfer.idle_cycles` 默认值设为 8 —— 修「裸 `dap.process` 不显式设 idle」的路径。
2. `ports/esp32/dap/DAP.c` 的 `DAP_TransferConfigure()` 把主机请求的 `idle_cycles` 下限钳到 2 ——
   因为 **OpenOCD 会发 `DAP_TransferConfigure` 且 idle=0**，会覆盖掉上面的默认值，所以光改默认值
   对 OpenOCD 无效。pyOCD 发 idle=2（本来就能用）、裸 `dap.process` 走默认 8、OpenOCD 被钳到 2。

**结果**：
- `pyocd cmd -t gd32f303cc -c "read32 0xE000ED00"` → `410fc241`（CPUID，符合 Cortex-M4）✅
- TAR 写 `0x12345678` 后回读 = `0x12345678`（AP 写确实落到目标）✅
- OpenOCD `gd32f30x.cfg`：`Cortex-M4 r0p1 processor detected`；`program GD32FOC.hex verify` →
  `Verified OK` ✅（修复前报 `examination failed` / `AP write error` / `Unable to reset target`）
  > 2026-12-15 修复并复测：旧固件在 MSC 关闭时接口为 CDC(0,1)+DAP(3)，接口号有空洞；
  > 本机 OpenOCD 0.12.0-rc2（32 位）+ libusb 1.0.26 在 Windows 上会报
  > `could not claim interface: Entity not found` / `CMD_INFO failed`。把 DAP vendor 调到 MSC 前面后，
  > DAP=2、MSC=3（MSC 关闭时为 0,1,2；开启时为 0,1,2,3），OpenOCD 的连接和 `program ... verify`
  > 都已通过，pyOCD 也正常；EIDE 旧日志使用的接口号也是 2。
  > 自动提频：stock `target/gd32f30x.cfg` 的 reset-init 为 HSI PLL 64 MHz / SWD 8 MHz；EIDE 原来
  > `[gd32f303.cpu]` / 256 KiB 的目标配置如果没有 reset-init 就仍是 1000 kHz / 8 MHz（已用同配置模拟确认）。
  > 新增 `gd32f303_pll120.cfg`（HXTAL 120 MHz / SWD 20 MHz / 256 KiB bank）；256KB `program ... verify`
  > 实测 5.2 s（stock 8.9 s）。放到 EIDE 工程根目录后可在 Target 下拉选择。

> 附：pyocd 连接时还会报两个**独立、无害**的警告，都不是 DAP 固件问题（2026-12-14 已查清）：
> - `Invalid coresight component, cidr=0x0`：GD32F303 的 ROM 表（`0xe00ff000`）第 5 项
>   （值 `0xfff42003`）把 ETM 槽位 `0xe0041000` 标成 present，但这颗 Cortex-M4 没实现 ETM，
>   读回全 0。内存读写不受影响，只是 pyocd 发现不了 ETM（trace）。ROM 表一共 6 项：
>   SCS/DWT/FPB/ITM/TPIU 都正常，第 6 项 0x00000000 结束。
> - `load-svd` 线程 `XML or text declaration not at start of entity`：GD32F30x DFP 的 SVD
>   文件在 `<?xml` 前多了两个空格，Python `ElementTree` 解析失败。只影响 pyocd 的 SVD 外设
>   寄存器视图，不影响内存读写/烧录。

#### 裸命令测试方法（走 REPL，`dap.process` 直接发 DAP_Transfer）

```python
# mpremote connect COM14 后：
import dap
dap.connect(1); dap.set_clock(1000000)
dap.process(bytes([0x13,0x00]))                                   # SWD Configure（turnaround=1, data_phase=0）
dap.process(bytes([0x12,0x33,0xff,0xff,0xff,0xff,0xff,0xff,0xff]))  # line reset 51 bit
dap.process(bytes([0x12,0x08,0x00]))                               # idle 8 bit
dap.process(bytes([0x05,0,1,0x02]))        # DPIDR 读 → 0501017714a02b (0x2BA01477)
dap.process(bytes([0x05,0,1,0x08,0,0,0,0]))  # SELECT 写（APSEL=0, bank=0）
dap.process(bytes([0x05,0,1,0x01,0x12,0,0,0]))  # CSW 写 → 050101（已修复，默认 idle=8）
dap.process(bytes([0x05,0,1,0x0E]))        # RDBUFF 读 → 050101...
```

请求字节编码：`bit0=APnDP, bit1=RnW, bit2=A2, bit3=A3`。DP 寄存器 A[3:2]：
DPIDR/ABORT=0b00、CTRL_STAT=0b01、SELECT=0b10、RDBUFF=0b11。AP：CSW=0b00、TAR=0b01、
DRW/IDR=0b11（IDR 要先 SELECT bank 0xF）。请求字节 = APnDP | (RnW<<1) | (A2<<2) | (A3<<3)。

关键文件：`ports/esp32/dap/DAP.c` 的 `DAP_SWD_Transfer`（check-write 在 941-947 行）、
`ports/esp32/dap/SW_DP.c` 的 `SWD_TransferFunction`（写数据相位 200-228 行，ACK 读取 170-176 行）。

### P0 — 接目标板验证 ✅ 已完成（2026-12-14）
1. ✅ `pyocd cmd -t gd32f303cc -c "read32 0xE000ED00"` 得 CPUID `0x410FC241`（AP 写 bug 已修复）
2. ✅ `pyocd flash` 烧镜像 + 测吞吐：`Erased chip, programmed 27648 bytes`，
   1 MHz → 9.69 kB/s、8 MHz → 18.62 kB/s（`-e chip` 强制擦写；默认 smart flash 会跳过已一致页）
3. ✅ nRESET 硬件复位实测：`pyocd reset -t gd32f303cc -m hw` 后目标打印 `[外部引脚复位] 复位次数: 1`（GPIO6 → GD32 nRST 连通确认）
4. ✅ 虚拟串口接真实目标 UART（收发 + 乱码已修，见坑 17/18）

### P1 — 有线升级 Bulk v2 ✅ 已完成（2026-12-12）
- 已把 CMSIS-DAP **v1 over HID** 换成 **v2 bulk**（512 字节包），`pyocd list` 识别为
  `Espressif Systems Espressif Device`，DAP_Info 可读（packet_size 512 / count 8 / caps 0x11）。
- 实现要点（含踩坑，务必看）：
  - **替换 HID**（不是共存）：CDC(2 IN) + bulk(1 IN) = 3 IN，`0x83` 留给 MSC。
  - **WCID 必须带 `DeviceInterfaceGUIDs` 注册表属性**：只写 `WINUSB` 兼容 ID 会让 Windows
    绑了 WinUSB 却不注册设备接口 GUID，libusb/pyocd 打不开接口（现象：`no DeviceInterfaceGUID registered`）。
  - **bcdUSB 要 ≥ 0x0210**：否则 Windows 不查 BOS、不走 WCID。
  - ⚠️ **v2 帧格式不是「命令计数首字节」**（之前写错）：pyOCD `pyusb_v2` 每个 bulk OUT 传输
    发一条**裸 DAP 命令**（无计数字节），每个 bulk IN 读一条裸响应；命令靠自身长度字段分段
    重组（见 `mp_usbd_dap.c` 的 `dap_command_length`）。
  - **Windows 按 VID/PID+序列号缓存 WCID 结果**：改描述符后要换序列号才重新生效。
    序列号现在是**随机 16 位 hex**（首次上电生成，见 `usb.c` / `usbmode.serial()`）。
  - TinyUSB 已有 `TUD_BOS_MS_OS_20_DESCRIPTOR` / `TUD_VENDOR_DESCRIPTOR` 宏，直接用。
- 新增 `ports/esp32/mp_usbd_dap.c`（替换 `mp_usbd_hid.c`）；pyOCD 侧不用改（0.46 自带 `pyusb_v2` + `libusb_package`）。

### P2 — 离线烧录 / 多路烧录（已实现，硬件验证通过）

**架构（2026-12-14 定，2026-12-18 调整）**：C 管「怎么烧得快」，main.py 管「烧什么 / 用哪组脚 / 何时烧」。

- **C 模块 `offline_flash`（新增，复用 dap 核心的 SWD）**：
  - `offline_flash.init()`：SWD 写 RCU 把目标 PLL 拉起来（GD32F303→120MHz / STM32F103→72MHz）
  - `offline_flash.unlock()`：FPEC 解锁（写两把 KEY）
  - `offline_flash.erase_all()` / `erase_page(addr)`
  - `offline_flash.program(addr, data, len)`：**快速编程**逐字写（STM32F1 系 Fast Programming ~12µs/半字）
  - `offline_flash.verify(addr, data, len)`：回读校验
- **main.py（调度层，只做薄薄一层）**：代码在 `board_defaults.MAIN_PY` 模板里，读常量（引脚 / 固件文件名 / 是否自动），`dap.set_pins()` 换脚，
  `open()` 读镜像，调 C 模块，`dap.led()` 显示进度/结果。触发方式在 main.py 决定：
  `AUTO_FLASH=True` 上电自动，或 REPL 里调用 `flash_all()`。
- **多路**：main.py 里 `for ch in CHANNELS: ...` 串行切换。

**速度目标**：当前 pyocd flash 只有 18.62 kB/s@8MHz，瓶颈是 GD32F30x 的 FLM 在复位后 HSI 8MHz 下写、
没用快速编程。离线烧录自己「拉 PLL + 快速编程」后理论能到 ~100+ kB/s（flash 硬件写时间下限，725KB≈7s）。
参照：商业调试器（猛龙/J-Link）把 725KB 压进 20s，靠的就是「FLM 先拉 PLL 到目标最高时钟 + Fast Programming」，
SWD 快不是决定因素。

**实现状态（2026-12-14，已提交）**：
- 新增 C 模块 `ports/esp32/mod_offline_flash.c`（`MP_REGISTER_MODULE`，复用 dap 核心 SWD，已挂进
  `esp32_common.cmake` 的 `MICROPY_HW_USB_DAP` 块）。API：`connect/init/halt/hold_reset/release_reset/`
  `reset_run/unlock/relock/erase_all/erase_page/program/verify/read/status/id`。
- `mod_dap.h/.c` 新增 `dap_core_lock()/dap_core_unlock()`，供 offline_flash 直接调 `SWD_Transfer()`。
- 寄存器序列来自 DFP 包里的 `GD32F30x_HD.FLM` 反汇编 + `gd32f30x_fmc.h/rcu.h`：
  解锁 `0x45670123/0xCDEF89AB` → 页擦 PER+ADDR+START / 全擦 MER+START → 字编程 PG+写+清 PG；
  GD32F303 按 32-bit 字、STM32F103 按 16-bit 半字；页 2KiB（STM32F1 中容量是 1KiB，用 `page_size=` 改）。
- PLL 可选（`init(pll=True, hxtal_mhz=8)`）：GD32→120MHz / STM32→72MHz，**默认关**。
  2026-12-14 实测 GD32F303（8 MHz 晶振）`pll=True` 可用：256KB erase≈198ms、program≈3.33s（≈79KB/s）；
  2026-12-15 verify 改为 1KB 分块 auto-increment 批量读后 verify≈1.63s，合计≈5.2s。
- 调度层现在内嵌在 `main.py` 模板（`board_defaults.MAIN_PY`）：读常量 → `dap.set_pins()` 换脚 →
  `halt()` → `init()` → `erase_all/program/verify` → `reset_run()`，`CHANNELS` 里 `for` 串行多路，
  `dap.led()` 显示进度/结果。旧的 `offline_flash_boot.py` 保留作单文件参考。
- 编译产物 `build-ESP32_S3_DAP/firmware.bin`（1.85MB）。

**硬件验证（2026-12-14，已通过）**：DPIDR=`0x2ba01477`/APIDR=`0x24770011` 读取 OK；
`GD32FOC.bin`（26748B，由 `<project>/GD32FOC.hex` 转出）全流程 `erase_all→program→verify` 通过；
256KB 大镜像（`bytes(range(256))*64` 分块写）`verify True`，稳定性 OK。
**速度（纯直接 MEM-AP 路径；后升级为 FLM 混合，见下）**：mass erase ≈ 244–363ms；
program ≈ 12.5 KB/s（≈313µs/字）；verify ≈ 53 KB/s。升级后 program 到 74 KB/s。

**踩坑（都已修，务必看）**：
1. **CSW 的 AddrInc 编码是反的**：`0x10`（bit4）= 自动递增、`0x00` = 单地址不递增（pyocd `ap.py`
   `CSW_SADDRINC=0x10`/`CSW_NADDRINC=0x00`）。之前 `CSW_WORD_SINGLE/AUTO` 写反了 → 块读同一字重复。
2. **自动递增块读会在 MEM-AP 的 auto-increment 页边界回卷**（GD32F303 约 4KB）：跨页长块读返回错数据。
   2026-12-15：`verify()` 改为按 1KiB 边界分块批量读（每块一次 TAR 写入 + 流水读，最后用 DP RDBUFF
   取最后一个字，避免多读越过块尾）。1KB 分块小于回卷边界，256KB verify 从 4.34s 降到 1.63s；
   27KB 从 484ms 降到 167ms，错误数据仍返回 False。`read()` 仍是逐字读。
   另：`of_connect_locked()` 现在会自动尝试 SWD line reset、JTAG→SWD（0xE79E）以及 dormant 回退，
   目标在 JTAG 状态下不需要先用 pyOCD/OpenOCD 切换。
3. **`hold_reset()`（拉低 nRESET）会把 AHB-AP 门住**：目标复位期间，AHB-AP 读 flash 返回 0、FMC 写被忽略
   （DP/AP 本身可读，但内存访问不通），表现为 erase 0ms、读写全是 0。**改用 `halt()`（写 DHCSR）**停核、
   总线保持活跃。main.py 模板已改。
4. **SWD 传输要重试 WAIT**：目标 flash 控制器忙时 AP 回 `WAIT`（0b010），DAP 核心会重试，直接调
   `SWD_Transfer()` 不会。`swd_wr/swd_rd` 现各重试 100 次。
5. MicroPython 一次性 `bytes` 大对象（256KB）分配会 MemoryError（GC 堆大对象路径），大镜像要分块
   `program()`（如 16KB 块循环）。
6. **目标应用运行时 FLM `program()` 偶发 15s 超时（`flash program failed`）**：`init/halt/erase` 都正常，
   但目标应用有 1ms SysTick 及 DMA/USART IRQ，FLM 执行期间会打断编程。修法：`of_program()` 自己调用
   `flash_unlock_locked()`；FLM 运行期间设置 DHCSR.C_MASKINTS（先写 `C_DEBUGEN|C_HALT|C_MASKINTS`
   再写 `C_DEBUGEN|C_MASKINTS` 清 C_HALT），结束后用 `C_DEBUGEN|C_HALT` 清掉 mask。
   实测连续 3 轮 `init→erase→program` 均成功（27KB 约 362ms）。

**FLM-on-RAM 实测（2026-12-14，已修通并启用）**：把 `GD32F30x_HD.FLM` 灌进目标 SRAM、halt 后设
r0-r3/PC/SP/r9/xPSR/LR 在目标上跑 `Init/ProgramPage`。**真正坑是 FMC_WS**：FLM 的 `Init()` 会把 FMC_WS
设成 0，我一开始在 Init 后又把它改回 2 —— FMC_WS=2 会让 CPU 跑 FLM 写 flash 慢 ~9×（program 3.9KB/s），
而 MEM-AP 直接写只慢 ~8%。**保持 FMC_WS=0（对齐 pyocd）后 FLM program 到 ~74KB/s（~53µs/字）**，
且 MEM-AP 读/verify 不受 FMC_WS 影响（verify 仍 True）。
**最终采用混合方案：erase 走直接 MEM-AP（181ms 稳定），program 走 FLM（快）。** 256KB 全量：
erase 181ms + program 3.5s（74KB/s）+ verify 1.63s（批量读后），共 ~5.2s（纯直接路径 ~25s）。
注意：FLM 的 `EraseChip` 偶发 15s 超时——**不是** IWDG 喂狗（把 0x5c 的 `str r1,[r2]` NOP 掉仍超时），疑似
CPU 读 `FMC_STAT0` 在擦除期间某种死锁/长时间 stall，所以 erase 用直接 MER（184ms 稳定）、只 program 走 FLM。
踩的坑：Cortex-M 写核心寄存器要**先写 DCRDR 再写 DCRSR**（DCRSR 写才触发传输），先 DCRSR 后 DCRDR 写不进去。
最终数字（256KB 全量，verify 批量读后）：erase 198ms + program 3.33s（79KB/s）+ verify 1.63s ≈ 5.2s。

### P2.5 — 无线与杂项待做（2026-12-14 记录）

- ✅ **无线验证（已完成，2026-12-14）**：`pyocd_wifi.py` 接真实 GD32F303 验证通过：
  - `read32 0xE000ED00` → `0x410FC241`；
  - `flash -e chip GD32FOC.bin` → exit 0，约 8.8s，27648 bytes（27 pages）；
  - `pyocd_wifi.py list` 能列出 USB 和 WiFi 两个探针，用 `-u wifi-<ip>-5555` 指定无线探针。
  - 本轮修掉的坑：TCP 传输帧必须固定 512 字节（不要用 pyOCD 协商后的 `Interface.packet_size=508`）；
    `wifi_dap.auto_start()` 之前没读 NVS 凭据会报 `Wifi SSID Invalid`；ESP32 WiFi modem sleep
    会让 TCP DAP 50% 丢包/约 861ms 延迟（已设 `PM_NONE`，之后 5–9ms、0 丢包）。
- ✅ **无线虚拟串口（已完成，2026-12-14）**：`wifi_dap` 在 TCP 5555 之外再开 5556 端口，把目标 UART
  （默认 UART1 GPIO4/TX、GPIO5/RX、115200）作为透明字节流转发；PC 端用 `wifi_serial.py` 当串口终端。
  `dap_uart` 新增原始接口 `acquire/release/any/read/write`，与 USB CDC 桥 `start()` 互斥（UART1 不能同时被两端占用）。
  实测：`--send AT --duration 2` 收到 GD32 返回 562 字节、`from_host=4/from_uart=562`，连续 5 次连接均正常关闭。
- ✅ **MSC 运行期开关（已完成）**：板级 `MICROPY_HW_USB_MSC_RUNTIME=1` 把 MSC 编译进固件，但运行期默认关；
  配置存在 NVS（`usb`/`msc`），`usbmode.msc()` 查询、`usbmode.msc(0/1)` 设置、`usbmode.reboot()` 后生效。
  USB 配置描述符由 `ports/esp32/mp_usbd_dyn_desc.c` 在启动枚举时从编译期描述符中过滤掉 MSC 接口：
  VENDOR 已按顺序排在 MSC 前面，关闭时 = CDC(0,1) + DAP vendor(2)，`wTotalLength=98`；
  开启时 = CDC(0,1) + DAP vendor(2) + MSC(3)，`wTotalLength=121`。
  DAP vendor 保持接口 2、EP4 不变，切换 MSC 无需换 USB 序列号，Windows 的 WCID 缓存仍有效；
  同时避免了旧固件 0,1,3 的稀疏接口号（本机旧 OpenOCD/libusb 无法 claim 接口 3）。
  实测两种状态下 `pyocd` 读 GD32 CPUID 均通过；开启后 Windows 出现 8MB FAT 盘，关闭后盘消失。
  `usbmsc` 分区始终保留（8MB），不会因 MSC 开关改变分区布局；首次使用是空分区（全 0xFF），需格式化一次：
  主机格式化，或板端 `p = esp32.Partition.find(esp32.Partition.TYPE_DATA, label='usbmsc')[0]; os.VfsFat.mkfs(p)`。
- ✅ **开机自动启动（2026-12-17 重构，2026-12-18 无 JSON 化，2026-12-18 再移入 main.py）**：
  DAP/目标 UART 的启动逻辑现在放在 `/main.py`（模板在 `board_defaults.MAIN_PY`），由 `start_services()` 读取
  `usbmode.get()`（有线 DAP：1=启用，0=不启用）和 `usbmode.wifi()`（无线 DAP，默认 0），两者互不影响；
  UART 参数在 `main.py` 顶部配置。`/boot.py` 使用 MicroPython 默认文件，不再有 `/boot.json`；
  `main.py` 仅在 VFS 首次初始化时写入，同时包含离线烧录代码（`AUTO_FLASH` 默认 False）。
  旧版 `/boot.py` 和 `/boot.json` 请删除。详见 [`DAP-MANUAL.md`](DAP-MANUAL.md)。
- ✅ **1020 字节块读边界（已完成，2026-12-14）**：`pyocd read32 0x08000000 1020` 之前报 `memory transfer failed`。
  实际根因不是 255 字 count，而是 `mp_usbd_dap.c` 的响应完成判断：`tud_vendor_tx_cb` 以前用“写入 TinyUSB TX FIFO
  的字节数”清 `s_tx_busy`，但 TinyUSB 会把 FIFO 拆成 64 字节 USB transfer 发送；上一条响应还没发完就处理下一条排队命令，
  下一条响应的开头会被拼进上一条 bulk IN 包，回复流整体错位（日志里上一条收到 508 字节、下一条从第二个字节开始）。
  修法：`s_tx_done += sent_bytes` 按实际发送字节数判断完成；响应长度是 64 的整数倍时，等 TinyUSB 的 ZLP 完成回调
  （`sent_bytes == 0`）后再处理下一条。验证：`pyocd read32 0x08000000 1020` → exit 0，输出到 `0x080003f8`（255 字）。
  另把 `DAP_TransferBlock` 的钳制改成按完整 4 字节响应头计算 `max_count`（容量 1023 时 255 字会多溢出 1 字节）。
- **有线下载速度现状（2026-12-14 实测）**：pyOCD USB 27KB（GD32FOC.bin）约 3.7–3.8s；256KB @20MHz
  总耗时约 12.0s（program 约 27.1KB/s）。SWD 时钟 4/8/12/16/20MHz 对 27KB program 只从 16.3→19.6KB/s，
  但内存吞吐 1MHz≈22KB/s、8MHz≈103KB/s、20MHz≈145KB/s；瓶颈是 pyOCD flash loader/目标 FLM 路径。
  已加 `pyocd_gd32_pll.py`（GD32F303 user script，复位后拉 PLL 120MHz）：27KB program≈34KB/s、总≈3.2s；
  256KB program≈50.8KB/s、总≈7.5s。OpenOCD 侧新增 `gd32f303_pll120.cfg`：目标 120MHz / SWD 20MHz，
  256KB program+verify≈5.2s（stock 64MHz / 8MHz 约 8.9s），并可用于 EIDE target 下拉。
  板端 `offline_flash`（PLL + verify 批量读）256KB≈5.2s（program≈79KB/s，verify≈1.63s），但需要板端触发；
  离线的直连 SWD 协议不能直接给 OpenOCD 用。

### P3 — 杂项
- ✅ 修 PSRAM 配置（已改 octal，8MB 可用）
- ✅ 虚拟 U 盘（MSC）：独立 `usbmsc` 分区（8MB FAT）做 U 盘，`vfs`（6MB LittleFS）仍是板子 `/`，两者互不干扰。
  U 盘 FAT 走裸 flash 访问、无磨损均衡（写频率低，可接受）；main.c 动态把空闲 flash 切成 usbmsc+vfs 两块。
- ✅ `wifi_dap.py` 已冻进固件（`boards/ESP32_S3_DAP/manifest.py` 里 `module()` 引入），文件系统里不再需要它。
  `dap_uart` 本来就是 C 模块，无 .py 可冻。

---

## 8. 新会话快速上手

```powershell
# 1. 板子在不在
mpremote connect list          # 期望看到 FTDI(COM14) 和/或 0d28:0204 的 CDC
pyocd list                      # 期望看到 Espressif Systems Espressif Device（bulk v2）

# 2. 看板子状态
mpremote connect COM14 exec "import usbmode,dap; print(usbmode.get(), usbmode.wifi(), dap.info())"

# 3. 跑冒烟
python dap_smoke.py
```

**故障对照**

| 现象 | 原因 | 处理 |
|---|---|---|
| `pyocd list` 什么都没有 | 板子在 mode 0（SJTAG） | UART 上 `usbmode.set(1)` 然后断电/`usb_usj_mode` 重启 |
| USB 完全消失（CDC 和 SJTAG 都没有） | 在 mode 1 下直接 `esp_restart()` | 断电重插；固件已修，`usbmode.reboot()` 现在会释放 PHY |
| `mpremote: could not enter raw repl` | REPL 卡 raw REPL | 发 Ctrl-C，或走另一个串口发任意命令 |
| mpremote 连不上 COM14 | 上一个进程还占着 | 确认没有后台 job 持有端口 |
| 板子反复重启 | 可能用了有 bug 的固件 | 用 UART 烧回上一个版本 |

**编译改动注意事项**：`ports/esp32/dap/` 里的核心文件是从 ESP32-DAPLink 拷来的，
`DAP.c / DAP.h / DAP_vendor.c / JTAG_DP.c / SW_DP.c` 与上游逐字节相同；
改行为优先改 `mod_dap.c` / `mp_usbd_hid.c` / `DAP_config.h`，别直接改核心。

---

## 9. 参考源码

- Espressif ESP32-DAPLink 源码压缩包（上游参考，不在本仓库中）
- `DAPLink-main.zip`（原开发环境中的第三方压缩包，不包含在本仓库中）
- pyOCD 源码：`<Python>/Lib/site-packages/pyocd/`
  （看 `pydapaccess/` 下的 v1/v2 后端和 `interface/` 抽象层）
- GD32 pack：`GigaDevice.GD32F30x_DFP` 2.2.1（pyocd pack 已安装）
