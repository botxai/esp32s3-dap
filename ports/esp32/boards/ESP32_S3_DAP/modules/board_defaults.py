# 首次初始化 VFS 时由 inisetup.setup() 写入 /main.py 的内容。
MAIN_PY = """\
# main.py — 上电时会在 boot.py 之后自动执行。
#
# DAP/目标 UART 的自动启动逻辑和离线烧录都放在这里。
# 不再有 JSON 配置文件；/boot.py 使用 MicroPython 默认文件即可。

import os
import _thread

import dap
import offline_flash
import usbmode

# ---- DAP / 目标 UART 启动配置 ----
WIFI_UART_PORT = 5556
SERIAL = "auto"          # auto / usb / wifi / none
UART_TX = 4
UART_RX = 5
UART_BAUD = 115200
QUIET = True              # 静默 wifi_dap 服务日志

# ---- 离线烧录配置 ----
AUTO_FLASH = False        # True = 每次启动自动执行离线烧录
TARGET = "gd32f303"
FIRMWARE = "/firmware.bin"
FLASH_BASE = 0x08000000
PLL = False
HXTAL_MHZ = 8
SWD_HZ = 8_000_000
CHUNK_SIZE = 16384
CHANNELS = [
    {"name": "chan0", "swclk": 10, "swdio": 8, "reset": 6},
]


def _led(r, g, b):
    try:
        dap.led(r, g, b)
    except Exception:
        pass


def _wifi_worker(uart_port, tx, rx, baud, quiet):
    try:
        import wifi_dap
        if hasattr(wifi_dap, "set_quiet"):
            wifi_dap.set_quiet(quiet)
        wifi_dap.start(uart_port=uart_port, uart_tx=tx, uart_rx=rx, uart_baud=baud)
    except Exception as e:
        print("[main] wifi_dap start failed: %r" % (e,))


def start_services():
    usb_mode = usbmode.get()
    wifi_mode = usbmode.wifi()

    serial = SERIAL
    if serial == "auto":
        if wifi_mode:
            serial = "wifi"
        elif usb_mode == 1:
            serial = "usb"
        else:
            serial = "none"
    if serial not in ("usb", "wifi", "none"):
        print("[main] invalid SERIAL=%r; using none" % (serial,))
        serial = "none"

    print("[main] wired DAP %s (USB mode %d)" %
          ("enabled" if usb_mode == 1 else "disabled", usb_mode))

    if wifi_mode:
        _thread.start_new_thread(
            _wifi_worker,
            (WIFI_UART_PORT if serial == "wifi" else None,
             UART_TX, UART_RX, UART_BAUD, QUIET),
        )
        print("[main] wireless DAP enabled")
    else:
        print("[main] wireless DAP disabled")

    if serial == "usb":
        if usb_mode == 1:
            try:
                import dap_uart
                dap_uart.start(tx=UART_TX, rx=UART_RX, baud=UART_BAUD)
            except Exception as e:
                print("[main] dap_uart start failed: %r" % (e,))
        else:
            print("[main] USB CDC serial unavailable in USB mode 0")
    elif serial == "wifi" and not wifi_mode:
        print("[main] TCP UART unavailable: wireless DAP is disabled")


def flash_channel(ch):
    name = str(ch.get("name", "chan0"))
    swclk = int(ch.get("swclk", 10))
    swdio = int(ch.get("swdio", 8))
    reset = int(ch.get("reset", 6))
    print("[main] offline %s: SWCLK=%d SWDIO=%d reset=%d" % (name, swclk, swdio, reset))

    try:
        os.stat(FIRMWARE)
    except OSError as e:
        print("[main] offline %s: cannot read %s: %r" % (name, FIRMWARE, e))
        return False

    dap.set_pins(swclk=swclk, swdio=swdio, reset=reset)
    _led(0, 0, 32)
    ok = False
    try:
        if not offline_flash.init(target=TARGET, pll=PLL, hxtal_mhz=HXTAL_MHZ, swd_hz=SWD_HZ):
            print("[main] offline %s: init failed: %r" % (name, offline_flash.status()))
        elif not offline_flash.halt():
            print("[main] offline %s: halt failed" % name)
        elif not offline_flash.erase_all():
            print("[main] offline %s: erase failed: %r" % (name, offline_flash.status()))
        else:
            with open(FIRMWARE, "rb") as f:
                off = 0
                while True:
                    data = f.read(CHUNK_SIZE)
                    if not data:
                        break
                    offline_flash.program(FLASH_BASE + off, data)
                    off += len(data)

            with open(FIRMWARE, "rb") as f:
                off = 0
                ok = True
                while True:
                    data = f.read(CHUNK_SIZE)
                    if not data:
                        break
                    if not offline_flash.verify(FLASH_BASE + off, data):
                        ok = False
                        break
                    off += len(data)
            if not ok:
                print("[main] offline %s: verify failed: %r" % (name, offline_flash.status()))
    except Exception as e:
        print("[main] offline %s: exception %r" % (name, e))
    finally:
        try:
            offline_flash.reset_run()
        except Exception:
            pass

    _led(0, 255, 0) if ok else _led(255, 0, 0)
    print("[main] offline %s: %s" % (name, "OK" if ok else "FAIL"))
    return ok


def flash_all():
    results = []
    for ch in CHANNELS:
        results.append(flash_channel(ch))
    print("[main] offline done: %r" % (results,))
    return all(results)


if __name__ == "__main__":
    start_services()
    if AUTO_FLASH:
        flash_all()
"""
