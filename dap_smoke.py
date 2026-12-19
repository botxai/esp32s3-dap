#!/usr/bin/env python3
"""
dap_smoke.py - ESP32-S3 CMSIS-DAP 探针的端到端冒烟测试。

在 Windows 上运行，通过 pyOCD（USB HID）和 mpremote（UART0 控制台）
驱动探针。每一步都打印 PASS/FAIL，失败时打印原始命令。

步骤：
  1. 探针枚举        pyocd list               不需要目标板
  2. REPL 基本检查   mpremote exec            不需要目标板
  3. SWD 连接 + CPUID pyocd cmd               需要目标板
  4. 烧录耗时        pyocd flash              需要目标板

示例：
  python dap_smoke.py                       # 仅探针检查（步骤 1 和 2）
  python dap_smoke.py --port COM14          # 显式指定控制台端口
  python dap_smoke.py --target gd32f303cc   # 针对 GD32F303 完整运行
  python dap_smoke.py --target auto         # 尝试常见的 GD32F303 后缀
"""

import argparse
import re
import shutil
import subprocess
import sys
import time

PYOCD_FALLBACK = None
MPREMOTE_FALLBACK = None

# GD32F303 提供 LQFP48/64/100/144 封装和 64KB..3MB flash。型号未知时
# 尝试常见型号；第一个读出有效 Cortex-M CPUID 的即成功。
GD32F303_CANDIDATES = [
    "gd32f303cc", "gd32f303rc", "gd32f303vc", "gd32f303cb",
    "gd32f303rb", "gd32f303vb", "gd32f303ce", "gd32f303re",
    "gd32f303ve", "gd32f303cg", "gd32f303rg", "gd32f303vg",
]

CPUID = 0xE000ED00
# Cortex-M4 / M4F（GD32F303），以及较老的 GD32F101 系列所用的 M3 回退。
KNOWN_CPUID = {0x410FC241: "Cortex-M4", 0x410FC231: "Cortex-M3", 0x412FC231: "Cortex-M3 r2p1"}

failures = []


def find_tool(name, fallback):
    path = shutil.which(name)
    if path:
        return path
    import os
    if fallback and os.path.exists(fallback):
        return fallback
    return None


def run(cmd, timeout=90):
    """运行命令，返回 (rc, 合并后的输出)。"""
    try:
        proc = subprocess.run(
            cmd, capture_output=True, text=True, timeout=timeout,
            encoding="utf-8", errors="replace",
        )
        return proc.returncode, (proc.stdout or "") + (proc.stderr or "")
    except subprocess.TimeoutExpired:
        return 124, "<timeout after %ds>" % timeout


def header(step, title):
    print()
    print("=" * 62)
    print("[%s] %s" % (step, title))
    print("=" * 62)


def check(ok, msg, detail=""):
    print(("  PASS  " if ok else "  FAIL  ") + msg)
    if not ok:
        if detail:
            for line in detail.strip().splitlines()[-15:]:
                print("        | " + line)
        failures.append(msg)
    return ok


def step_probe(pyocd):
    header(1, "probe enumeration (pyocd list)")
    rc, out = run([pyocd, "list"])
    print(out.strip())
    if not check(rc == 0, "pyocd list ran"):
        return None
    if "DAP HID" in out:
        return "probe found"
    if "0d28" in out.lower() and "0204" in out:
        return "probe found (by VID/PID)"
    check(False, "probe not listed - is the board in mode 1 (usbmode.set(1)) and plugged in?")
    return None


def detect_port(mpremote):
    rc, out = run([mpremote, "connect", "list"], timeout=30)
    if rc != 0:
        return None
    fallback = None
    for line in out.splitlines():
        m = re.match(r"\s*(COM\d+)", line)
        if not m:
            continue
        # 真正的 USB-UART 桥是最稳定的控制台。
        if re.search(r"FTDI|CP210|CH340|0403:|10c4:|1a86:", line, re.I):
            return m.group(1)
        # 其次是板子自带的 CDC 或 USB-Serial/JTAG。
        if re.search(r"0d28:0204|303a:1001", line, re.I):
            if fallback is None:
                fallback = m.group(1)
        elif fallback is None and "0000:0000" not in line:
            fallback = m.group(1)
    return fallback


def step_repl(mpremote, port):
    header(2, "REPL sanity over %s" % port)

    code = (
        "import dap,sys;"
        "i=dap.info();"
        "print('DAPINFO', i);"
        "print('DAPPINS', dap.get_pins());"
        "print('DAPPROC', bytes(dap.process(b'\\x00\\xf0')).hex());"
    )
    rc, out = run([mpremote, "connect", port, "exec", code], timeout=60)
    print(out.strip()[-800:] if rc == 0 else out.strip())

    if not check(rc == 0, "mpremote connected and ran code"):
        return False

    ok = True
    ok &= check("DAPINFO" in out, "dap module importable (dap.info() works)")
    m = re.search(r"'version':\s*'([^']+)'", out)
    if m:
        print("        firmware protocol version: %s" % m.group(1))
    m = re.search(r"'packet_count':\s*(\d+)", out)
    if m:
        ok &= check(int(m.group(1)) >= 1, "packet_count advertised = %s" % m.group(1))
    m = re.search(r"'swclk':\s*(\d+),\s*'swdio':\s*(\d+)", out)
    if m:
        print("        swclk=GPIO%s swdio=GPIO%s" % (m.group(1), m.group(2)))
    m = re.search(r"DAPPROC\s+([0-9a-fA-F]+)", out)
    ok &= check(bool(m) and m.group(1).lower().startswith("000211"),
                "DAP_Info returns SWD + Atomic capabilities"
                + (" (%s)" % m.group(1) if m else " (no DAPPROC line)"))
    return ok


def probe_cpuid(pyocd, target):
    rc, out = run([pyocd, "cmd", "-t", target, "-c", "read32 0x%08X" % CPUID], timeout=120)
    found = None
    for m in re.finditer(r"\b([0-9a-fA-F]{8})\b", out):
        val = int(m.group(1), 16)
        if val in KNOWN_CPUID:
            found = val
            break
    return rc, out, found


def step_target(pyocd, target):
    header(3, "SWD connect + CPUID read (target=%s)" % target)

    candidates = GD32F303_CANDIDATES if target == "auto" else [target]
    for cand in candidates:
        print("  trying target '%s' ..." % cand)
        rc, out, cpuid = probe_cpuid(pyocd, cand)
        if cpuid is not None:
            check(True, "target '%s' connected" % cand)
            print("        CPUID 0x%08X (%s)" % (cpuid, KNOWN_CPUID[cpuid]))
            print("        use --target %s for pyocd flash etc." % cand)
            return cand
        if rc != 0:
            print("        rc=%d" % rc)
            for line in out.strip().splitlines()[-4:]:
                print("        | " + line)

    check(False, "no target answered the CPUID read",
          "check: target powered? SWCLK->GPIO10, SWDIO->GPIO8, GND common? "
          "probe in mode 1? try --target gd32f303cc / gd32f303rc")
    return None


def step_flash(pyocd, target, image):
    header(4, "flash timing (%s -> %s)" % (image, target))
    if not image:
        print("  SKIP  no --image given")
        return
    t0 = time.time()
    rc, out = run([pyocd, "flash", "-t", target, image], timeout=600)
    dt = time.time() - t0
    if check(rc == 0, "pyocd flash completed in %.1fs" % dt, out):
        print(out.strip()[-500:])


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pyocd", default=None, help="path to pyocd.exe")
    ap.add_argument("--mpremote", default=None, help="path to mpremote.exe")
    ap.add_argument("--port", default=None, help="console port, e.g. COM14 (auto-detect if omitted)")
    ap.add_argument("--target", default=None,
                    help="pyOCD target, e.g. gd32f303cc, or 'auto' to probe the usual suffixes")
    ap.add_argument("--image", default=None, help="optional .bin/.hex to time a flash write")
    ap.add_argument("--set-mode", type=int, choices=(0, 1), default=None,
                    help="switch USB mode (0=SJTAG, 1=TinyUSB) and reboot, then continue")
    args = ap.parse_args()

    pyocd = args.pyocd or find_tool("pyocd", PYOCD_FALLBACK)
    mpremote = args.mpremote or find_tool("mpremote", MPREMOTE_FALLBACK)
    print("pyocd    : %s" % pyocd)
    print("mpremote : %s" % mpremote)

    if not pyocd:
        print("pyocd not found - install it: pip install pyocd")
        return 2

    if args.set_mode is not None:
        if not mpremote:
            print("--set-mode needs mpremote")
            return 2
        port = args.port or detect_port(mpremote)
        if not port:
            print("--set-mode: no serial port found")
            return 2
        print("switching USB mode to %d on %s ..." % (args.set_mode, port))
        run([mpremote, "connect", port, "exec",
             "import usbmode; usbmode.set(%d); usbmode.reboot()" % args.set_mode], timeout=60)
        time.sleep(4)

    probe_ok = step_probe(pyocd)
    if not probe_ok:
        print("\n  (continuing anyway: the console checks below only need the UART)")

    port = args.port or detect_port(mpremote) if mpremote else args.port
    if mpremote and port:
        step_repl(mpremote, port)
    else:
        print("\n[2] SKIP  mpremote not available or no port detected (--port COM14)")

    if args.target:
        found = step_target(pyocd, args.target)
        if found and args.image:
            step_flash(pyocd, found, args.image)
    else:
        print("\n[3] SKIP  no --target given (try --target auto)")

    print()
    print("=" * 62)
    if not probe_ok:
        failures.append("probe not visible over USB (HID)")
    if failures:
        print("FAILED %d check(s):" % len(failures))
        for f in failures:
            print("  - " + f)
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
