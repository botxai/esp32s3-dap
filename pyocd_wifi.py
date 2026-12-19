#!/usr/bin/env python3
"""
pyocd_wifi.py - 通过 WiFi CMSIS-DAP 探针（wifi_dap.py）运行 pyOCD。

板子通过 TCP 提供原始 CMSIS-DAP 数据包，每帧固定 512 字节；
本脚本为该套接字添加一个 pyOCD Interface 后端，因此所有 DAP 语义
仍由 pyOCD 处理，并复用与 USB HID 探针相同的代码路径。

示例：
    python pyocd_wifi.py --host 192.168.137.36 list
    python pyocd_wifi.py --host 192.168.137.36 cmd -t gd32f303cc -c "read32 0xE000ED00"
    python pyocd_wifi.py --host 192.168.137.36 flash -t gd32f303cc app.bin
"""

import sys
import socket

DEFAULT_HOST = "192.168.137.36"
DEFAULT_PORT = 5555

# wifi_dap.py 在 TCP 流上交换固定的 512 字节帧。这与 CMSIS-DAP 逻辑包
# 大小（508，通过 DAP_Info 协商）无关；pyOCD 在查询后会把
# Interface.packet_size 改为 508，因此传输层不能使用该值来分帧。
TRANSPORT_PACKET_SIZE = 512


def _split_args(argv):
    """从 pyOCD 命令行中提取本脚本自己的 --host/--port 参数。"""
    host, port = DEFAULT_HOST, DEFAULT_PORT
    rest = []
    i = 0
    while i < len(argv):
        arg = argv[i]
        if arg == "--host" and i + 1 < len(argv):
            host = argv[i + 1]
            i += 2
        elif arg.startswith("--host="):
            host = arg.split("=", 1)[1]
            i += 1
        elif arg == "--port" and i + 1 < len(argv):
            port = int(argv[i + 1])
            i += 2
        elif arg.startswith("--port="):
            port = int(arg.split("=", 1)[1])
            i += 1
        else:
            rest.append(arg)
            i += 1
    return host, port, rest


def install(host, port):
    from pyocd.probe.pydapaccess.interface import INTERFACE
    from pyocd.probe.pydapaccess.interface.interface import Interface
    import pyocd.probe.pydapaccess.dap_access_cmsis_dap as dacd

    class WiFiDAPInterface(Interface):
        def __init__(self):
            super().__init__()
            self.vid = 0x0D28
            self.pid = 0x0204
            self.vendor_name = "Espressif"
            self.product_name = "WiFi DAP"
            self.serial_number = "wifi-%s-%d" % (host, port)
            self.packet_size = TRANSPORT_PACKET_SIZE
            self._sock = None
            self._buf = b""

        # --- 设备发现 -------------------------------------------------
        @classmethod
        def get_all_connected_interfaces(cls):
            try:
                probe = socket.create_connection((host, port), timeout=3)
                probe.close()
            except OSError:
                return []
            return [cls()]

        # --- Interface 接口 --------------------------------------------
        def open(self):
            if self._sock is None:
                self._sock = socket.create_connection((host, port), timeout=10)
                self._buf = b""

        def close(self):
            if self._sock is not None:
                try:
                    self._sock.close()
                finally:
                    self._sock = None

        @property
        def is_bulk(self):
            return True

        def write(self, data):
            self.open()
            buf = bytes(data)
            if len(buf) < TRANSPORT_PACKET_SIZE:
                buf += bytes(TRANSPORT_PACKET_SIZE - len(buf))
            self._sock.sendall(buf[:TRANSPORT_PACKET_SIZE])

        def read(self):
            self.open()
            while len(self._buf) < TRANSPORT_PACKET_SIZE:
                chunk = self._sock.recv(TRANSPORT_PACKET_SIZE - len(self._buf))
                if not chunk:
                    raise IOError("wifi probe closed the connection")
                self._buf += chunk
            packet, self._buf = self._buf[:TRANSPORT_PACKET_SIZE], self._buf[TRANSPORT_PACKET_SIZE:]
            return packet

        def read_swo(self):
            return b""

        def get_serial_number(self):
            return self.serial_number

    INTERFACE["wifi"] = WiFiDAPInterface
    dacd.USB_BACKEND = "wifi"


def main():
    host, port, rest = _split_args(sys.argv[1:])
    install(host, port)
    from pyocd.__main__ import main as pyocd_main
    try:
        return pyocd_main(rest)
    except TypeError:
        sys.argv = ["pyocd"] + rest
        return pyocd_main()


if __name__ == "__main__":
    sys.exit(main() or 0)
