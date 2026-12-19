#!/usr/bin/env python3
"""
dap_vendor.py - 通过 USB HID 向探针发送 CMSIS-DAP 厂商命令。

ESP32 端口目前只实现了一条命令：

    0x80 <mode>   持久化 USB 模式（0=SJTAG，1=TinyUSB）并重启

这是恢复通道：即使 CDC 控制台卡住，板子仍可仅通过 HID 切换模式，
不需要串口，也不需要重新插拔。

示例：
    python dap_vendor.py --mode 0     # 切换到 USB-Serial/JTAG（供 esptool 使用）
    python dap_vendor.py --mode 1     # 切回 TinyUSB（CDC + HID）
"""

import argparse
import sys
import time

try:
    import hid
except ImportError:
    sys.exit("needs the 'hid' package (pip install hidapi, or use pyocd's env)")

VID = 0x0D28
PID = 0x0204
USAGE_PAGE_VENDOR = 0xFF00
REPORT_SIZE = 64
CMD_SET_MODE = 0x80


def find_probe():
    for info in hid.enumerate(VID, PID):
        # DAP 接口是厂商自定义的 report collection。
        if info.get("usage_page") == USAGE_PAGE_VENDOR:
            return info
    for info in hid.enumerate(VID, PID):
        if info.get("usage_page") in (0, None):
            return info
    return None


def send(dev, payload):
    # hidapi 期望开头有 report ID（我们的描述符没有，因此为 0）。
    buf = [0x00] + list(payload)
    buf += [0] * (REPORT_SIZE + 1 - len(buf))
    dev.write(buf[:REPORT_SIZE + 1])
    resp = dev.read(REPORT_SIZE, timeout_ms=1000)
    return list(resp) if resp else []


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mode", type=int, choices=(0, 1), required=True,
                    help="USB mode to persist before rebooting")
    ap.add_argument("--keep-open", action="store_true",
                    help="stay connected for a second to watch the disconnect")
    args = ap.parse_args()

    info = find_probe()
    if not info:
        sys.exit("probe not found (VID 0d28 PID 0204)")
    print("probe: %s [%s]" % (info.get("product_string"), info.get("path")))

    dev = hid.device()
    dev.open_path(info["path"])
    resp = send(dev, [CMD_SET_MODE, args.mode])
    if len(resp) >= 2 and resp[0] == CMD_SET_MODE and resp[1] == 0x00:
        print("OK: mode=%d persisted, rebooting" % args.mode)
    else:
        print("unexpected response: %r" % (resp[:4],))
        dev.close()
        return 1

    if args.keep_open:
        time.sleep(0.5)
    try:
        dev.close()
    except Exception:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
