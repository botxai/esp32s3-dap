"""
wifi_dap.py - 通过 WiFi 提供 CMSIS-DAP 探针。

运行在 ESP32-S3 上，将 DAP 核心以 *原始 CMSIS-DAP 数据包* 的形式暴露在
TCP 端口上：每个请求/应答都是一个固定的 512 字节帧。PC 侧通过一个小的
Interface 后端（见 pyocd_wifi.py）接入 pyOCD，因此所有 DAP 语义都留在
pyOCD 中。

第二个 TCP 端口（默认 5556）将目标 UART 作为透明字节流暴露，供
wifi_serial.py 使用。默认使用 UART1 的 GPIO4(TX) / GPIO5(RX)，波特率
115200，并独占 dap_uart 驱动；使用前请先停止 USB CDC 桥。

板子仍是普通的 MicroPython 板：在主动调用之前，这里的代码不会运行。
可以在 boot.py 中放置任意策略：

    import wifi_dap
    wifi_dap.auto_start()          # 立即返回，在后台线程中提供服务

凭据保存在 NVS 中，绝不写入本文件：

    import wifi_dap
    wifi_dap.save_credentials("myssid", "mypassword")   # 只需一次
    wifi_dap.load_credentials()                         # -> (ssid, password)
    wifi_dap.erase_credentials()                        # 清除凭据

在 REPL 中查看状态或关闭服务：

    wifi_dap.status()      # DAP 服务器状态
    wifi_dap.uart_status() # 目标 UART 服务器状态
    wifi_dap.stop()        # 停止两个服务器，恢复为普通开发板
"""

import select
import socket
import time

import esp32

try:
    import network
except ImportError:  # pragma: no cover - 主机侧导入
    network = None

try:
    import _thread
except ImportError:  # pragma: no cover - 主机侧导入
    _thread = None

import dap

PORT = 5555
PACKET_SIZE = 512
UART_PORT = 5556
UART_TX = 4
UART_RX = 5
UART_BAUD = 115200

_NVS_NAMESPACE = "wifi_dap"
_KEY_SSID = "ssid"
_KEY_PASS = "pass"

_state = {
    "running": False,
    "ip": None,
    "port": PORT,
    "connections": 0,
    "requests": 0,
    "error": None,
}

_server_sock = None
_stop_requested = False

_uart_state = {
    "running": False,
    "port": UART_PORT,
    "connections": 0,
    "from_uart": 0,
    "from_host": 0,
    "tx": UART_TX,
    "rx": UART_RX,
    "baud": UART_BAUD,
    "error": None,
}
_uart_server_sock = None
_uart_stop_requested = False
_quiet = False


def _log(*args):
    if not _quiet:
        print(*args)


def set_quiet(quiet=True):
    """静默服务器状态输出，例如从 boot.py 启动时使用。"""
    global _quiet
    _quiet = bool(quiet)


# ---------------------------------------------------------------------------
# 凭据（NVS）
# ---------------------------------------------------------------------------
def save_credentials(ssid, password):
    """将 WiFi 凭据保存到 NVS。"""
    nvs = esp32.NVS(_NVS_NAMESPACE)
    nvs.set_blob(_KEY_SSID, ssid.encode())
    nvs.set_blob(_KEY_PASS, password.encode())
    nvs.commit()
    return True


def _read_blob(nvs, key, max_len=128):
    """esp32.NVS.get_blob() 需要可写缓冲区，并返回读取的长度。"""
    buf = bytearray(max_len)
    length = nvs.get_blob(key, buf)
    return bytes(buf[:length])


def load_credentials():
    """从 NVS 读取 (ssid, password)，未配置时返回 None。"""
    nvs = esp32.NVS(_NVS_NAMESPACE)
    try:
        ssid = _read_blob(nvs, _KEY_SSID)
        password = _read_blob(nvs, _KEY_PASS)
    except OSError:
        return None
    return ssid.decode(), password.decode()


def erase_credentials():
    """清除已保存的凭据。"""
    nvs = esp32.NVS(_NVS_NAMESPACE)
    for key in (_KEY_SSID, _KEY_PASS):
        try:
            nvs.erase_key(key)
        except OSError:
            pass
    nvs.commit()
    return True


# ---------------------------------------------------------------------------
# WiFi / TCP 通信
# ---------------------------------------------------------------------------
def _connect(ssid, password, timeout_s=20):
    wlan = network.WLAN(network.STA_IF)
    wlan.active(True)
    # Modem sleep 会让到 DAP 的 TCP 链路丢包/延迟严重（实测约 50% ping
    # 丢失并停顿数秒），导致 pyOCD 超时。提供服务期间保持射频唤醒。
    try:
        wlan.config(pm=network.WLAN.PM_NONE)
    except (AttributeError, ValueError):
        pass
    if wlan.isconnected():
        return wlan.ifconfig()[0]

    wlan.connect(ssid, password)
    deadline = time.ticks_add(time.ticks_ms(), timeout_s * 1000)
    while not wlan.isconnected():
        if time.ticks_diff(deadline, time.ticks_ms()) <= 0:
            raise OSError("wifi timeout (ssid=%r)" % (ssid,))
        time.sleep_ms(200)
    return wlan.ifconfig()[0]


def _recv_exactly(conn, size):
    buf = b""
    while len(buf) < size:
        chunk = conn.recv(size - len(buf))
        if not chunk:
            return None
        buf += chunk
    return buf


def _handle(conn):
    while True:
        request = _recv_exactly(conn, PACKET_SIZE)
        if request is None:
            return
        response = dap.process(request)
        # 始终补齐到一个完整报告，与 HID 传输保持一致。
        if len(response) < PACKET_SIZE:
            response = response + bytes(PACKET_SIZE - len(response))
        conn.send(response[:PACKET_SIZE])
        _state["requests"] += 1


def _serve(ssid, password, port):
    global _server_sock, _stop_requested, _uart_stop_requested

    try:
        _state["error"] = None
        _state["ip"] = _connect(ssid, password)
        _log("wifi_dap: IP", _state["ip"])

        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("0.0.0.0", port))
        srv.listen(1)
        srv.settimeout(1.0)          # 让 stop() 能在一秒内生效
        _server_sock = srv
        _state["port"] = port
        _state["running"] = True
        _log("wifi_dap: listening on tcp/%d" % port)

        while not _stop_requested:
            try:
                conn, addr = srv.accept()
            except OSError:
                continue             # accept 超时，重新检查停止标志
            _log("wifi_dap: connection from", addr)
            _state["connections"] += 1
            try:
                _handle(conn)
            except Exception as exc:
                _log("wifi_dap: connection error:", exc)
            finally:
                try:
                    conn.close()
                except Exception:
                    pass
            _log("wifi_dap: disconnected")
    except Exception as exc:
        _state["error"] = str(exc)
        _log("wifi_dap: error:", exc)
    finally:
        _state["running"] = False
        _stop_requested = False
        _uart_stop_requested = True
        if _server_sock is not None:
            try:
                _server_sock.close()
            except Exception:
                pass
            _server_sock = None
        _log("wifi_dap: stopped")


def _handle_uart(conn, dap_uart):
    while not _uart_stop_requested:
        # 目标 UART -> TCP
        while True:
            avail = dap_uart.any()
            if avail <= 0:
                break
            data = dap_uart.read(avail if avail < 256 else 256)
            if not data:
                break
            conn.sendall(data)
            _uart_state["from_uart"] += len(data)

        # TCP -> 目标 UART
        readable, _, _ = select.select([conn], [], [], 0.02)
        if not readable:
            continue
        data = conn.recv(256)
        if not data:
            return
        dap_uart.write(data)
        _uart_state["from_host"] += len(data)


def _serve_uart(port, tx, rx, baud):
    global _uart_server_sock, _uart_stop_requested
    uart = None
    try:
        import dap_uart as uart

        _uart_state["error"] = None
        _uart_state["port"] = port
        _uart_state["tx"] = tx
        _uart_state["rx"] = rx
        _uart_state["baud"] = baud
        uart.acquire(tx=tx, rx=rx, baud=baud)

        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("0.0.0.0", port))
        srv.listen(1)
        srv.settimeout(1.0)
        _uart_server_sock = srv
        _uart_state["running"] = True
        _log("wifi_dap: uart listening on tcp/%d (tx=%d rx=%d baud=%d)" % (port, tx, rx, baud))

        while not _uart_stop_requested:
            try:
                conn, addr = srv.accept()
            except OSError:
                continue
            _log("wifi_dap: uart connection from", addr)
            _uart_state["connections"] += 1
            try:
                _handle_uart(conn, uart)
            except Exception as exc:
                _log("wifi_dap: uart connection error:", exc)
            finally:
                try:
                    conn.close()
                except Exception:
                    pass
            _log("wifi_dap: uart disconnected")
    except Exception as exc:
        _uart_state["error"] = str(exc)
        _log("wifi_dap: uart error:", exc)
    finally:
        _uart_state["running"] = False
        _uart_stop_requested = False
        if _uart_server_sock is not None:
            try:
                _uart_server_sock.close()
            except Exception:
                pass
            _uart_server_sock = None
        if uart is not None:
            try:
                uart.release()
            except Exception:
                pass
        _log("wifi_dap: uart stopped")


def _start_uart_server(port, tx, rx, baud):
    global _uart_stop_requested
    if port is None or _uart_state["running"]:
        return False
    _uart_stop_requested = False
    _uart_state["error"] = None
    _thread.start_new_thread(_serve_uart, (port, tx, rx, baud))
    return True


def start(port=PORT, ssid=None, password=None, uart_port=UART_PORT, uart_tx=UART_TX, uart_rx=UART_RX, uart_baud=UART_BAUD):
    """连接 WiFi（除非显式传入参数，否则使用 NVS 中的凭据）并持续服务，直到调用 stop()。"""
    global PORT
    PORT = port

    if ssid is None:
        creds = load_credentials()
        if creds is None:
            raise OSError("no WiFi credentials in NVS; call save_credentials() first")
        ssid, password = creds

    _start_uart_server(uart_port, uart_tx, uart_rx, uart_baud)
    try:
        _serve(ssid, password, port)
    finally:
        global _uart_stop_requested
        _uart_stop_requested = True


def auto_start(port=PORT, ssid=None, password=None, wait_s=10, uart_port=UART_PORT, uart_tx=UART_TX, uart_rx=UART_RX, uart_baud=UART_BAUD):
    """在后台线程中启动服务并立即返回。

    服务器开始监听（或原本已在监听）后返回 True；启动失败返回 False
    （原因保存在 status()['error'] 中）。
    """
    global _stop_requested

    if _state["running"]:
        return True
    if _thread is None:
        raise OSError("threading not available")

    if ssid is None:
        creds = load_credentials()
        if creds is None:
            raise OSError("no WiFi credentials in NVS; call save_credentials() first")
        ssid, password = creds

    _stop_requested = False
    _state["error"] = None
    _thread.start_new_thread(_serve, (ssid, password, port))

    deadline = time.ticks_add(time.ticks_ms(), wait_s * 1000)
    while time.ticks_diff(deadline, time.ticks_ms()) > 0:
        if _state["running"]:
            break
        if _state["error"]:
            return False
        time.sleep_ms(100)
    if not _state["running"]:
        return False

    if uart_port is not None:
        _start_uart_server(uart_port, uart_tx, uart_rx, uart_baud)
        # 返回前等待 UART 监听就绪（或失败）。
        deadline = time.ticks_add(time.ticks_ms(), wait_s * 1000)
        while time.ticks_diff(deadline, time.ticks_ms()) > 0:
            if _uart_state["running"] or _uart_state["error"]:
                break
            time.sleep_ms(50)
    return True


def stop(wait_s=3):
    """停止两个 TCP 服务器，恢复为普通开发板。"""
    global _stop_requested, _uart_stop_requested

    if not _state["running"] and not _uart_state["running"]:
        return True
    _stop_requested = True
    _uart_stop_requested = True

    deadline = time.ticks_add(time.ticks_ms(), wait_s * 1000)
    while _state["running"] or _uart_state["running"]:
        if time.ticks_diff(deadline, time.ticks_ms()) <= 0:
            return False
        time.sleep_ms(100)
    return True


def status():
    """获取 DAP 服务器状态的快照（可在 REPL 中安全调用）。"""
    return dict(_state)


def uart_status():
    """获取目标 UART 服务器状态的快照。"""
    return dict(_uart_state)
