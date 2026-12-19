#!/usr/bin/env python3
"""
wifi_serial.py - wifi_dap.py 暴露的目标 UART 的 PC 端控制台。

板子将目标 UART 作为透明 TCP 字节流提供（默认端口 5556，UART1 使用
GPIO4/GPIO5、115200 波特率）。本工具连接该端口，行为类似简单的串口终端：

    python wifi_serial.py --host 192.168.1.5
    python wifi_serial.py --host 192.168.1.5 --send AT --duration 2

交互模式下，stdin 的每一行都会在发送后追加 CRLF（可用 --no-crlf 关闭）。
收到的字节按原样写入 stdout，类似串口监视器；--hex 则以十六进制显示。
发送完成后（或 stdin 到达 EOF）继续接收 --duration 秒，然后退出。
"""

import argparse
import socket
import sys
import threading
import time


def _receiver(sock, stop, hex_output):
    try:
        while not stop.is_set():
            try:
                data = sock.recv(1024)
            except socket.timeout:
                continue
            except OSError:
                break
            if not data:
                break
            if hex_output:
                sys.stdout.write(" ".join("%02x" % b for b in data) + "\n")
                sys.stdout.flush()
            else:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
    finally:
        stop.set()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    parser.add_argument("--host", required=True, help="board IP address")
    parser.add_argument("--port", type=int, default=5556, help="target UART TCP port")
    parser.add_argument("--send", help="send this text instead of reading stdin")
    parser.add_argument("--no-crlf", action="store_true",
                        help="do not append CRLF to --send or stdin lines")
    parser.add_argument("--hex", action="store_true", help="print received bytes as hex")
    parser.add_argument("--duration", type=float, default=1.0,
                        help="seconds to keep receiving after send/EOF (default 1)")
    args = parser.parse_args(argv)

    try:
        sock = socket.create_connection((args.host, args.port), timeout=5)
    except OSError as exc:
        print(f"wifi_serial: connect {args.host}:{args.port} failed: {exc}", file=sys.stderr)
        return 1

    sock.settimeout(0.2)
    stop = threading.Event()
    rx = threading.Thread(target=_receiver, args=(sock, stop, args.hex), daemon=True)
    rx.start()
    print(f"wifi_serial: connected to {args.host}:{args.port}", file=sys.stderr)

    try:
        if args.send is not None:
            payload = args.send.encode()
            if not args.no_crlf:
                payload += b"\r\n"
            sock.sendall(payload)
        else:
            while not stop.is_set():
                line = sys.stdin.buffer.readline()
                if not line:
                    break
                if line.endswith(b"\n"):
                    line = line[:-1]
                if line.endswith(b"\r"):
                    line = line[:-1]
                if not args.no_crlf:
                    line += b"\r\n"
                sock.sendall(line)

        if args.duration > 0:
            deadline = time.monotonic() + args.duration
            while not stop.is_set() and time.monotonic() < deadline:
                time.sleep(0.05)
    except KeyboardInterrupt:
        pass
    except OSError as exc:
        print(f"wifi_serial: {exc}", file=sys.stderr)
    finally:
        stop.set()
        try:
            sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            sock.close()
        except OSError:
            pass
        rx.join(timeout=0.5)
    return 0


if __name__ == "__main__":
    sys.exit(main())
