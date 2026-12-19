# ESP32-S3 CMSIS-DAP Debug Probe

[English](README.en.md) | [简体中文](README.md)

A MicroPython-based CMSIS-DAP debug probe for ESP32-S3, with:

- wired **USB Bulk v2 CMSIS-DAP**;
- **WiFi CMSIS-DAP** over TCP;
- a **target UART bridge** over USB CDC or TCP;
- **offline target flashing** (FLM-on-RAM) and USB MSC;
- a normal MicroPython REPL and NVS-backed runtime configuration.

This is an **overlay project**, not a full MicroPython fork: the ESP32-S3 DAP board, probe, tools and documentation are kept here as an overlay on a pinned upstream MicroPython commit. The build script checks out that commit, initializes its submodules, applies the overlay, and builds the firmware.

> This project is licensed under the **GNU General Public License v3.0 (GPL-3.0)**: free use, modification, distribution and commercial use are allowed, but modified or derivative distributions must remain open under GPL-3.0 and provide the corresponding source code. See [License and credits](#license-and-credits).

> 中文完整说明见 [README.md](README.md)，详细中文使用手册见 [DAP-MANUAL.md](DAP-MANUAL.md)。

## Features

- CMSIS-DAP v2 (Bulk) over the ESP32-S3 USB OTG peripheral, with MS OS 2.0/WCID so Windows binds WinUSB without a driver.
- Wireless CMSIS-DAP over TCP port 5555; use [pyocd_wifi.py](pyocd_wifi.py).
- Target UART bridge: USB CDC or TCP port 5556 ([wifi_serial.py](wifi_serial.py)).
- Wired and wireless DAP can run independently; USB mode controls the wired DAP, while `usbmode.wifi()` controls the wireless DAP.
- Target flashing through pyOCD, OpenOCD or EIDE.
- Offline flashing from `main.py`, including FLM-on-RAM support and optional target PLL.
- USB MSC virtual drive (8 MB `usbmsc` FAT partition).
- NVS-backed configuration (`usbmode.get()`, `usbmode.wifi()`, `usbmode.msc()`).
- MicroPython `/main.py` template is generated automatically at first VFS initialization; `/boot.py` uses the stock MicroPython default.

## Hardware

Tested board: custom **ESP32-S3**, 16 MB flash, 8 MB octal PSRAM.

| ESP32-S3 GPIO | Function |
|---|---|
| GPIO10 | target SWCLK |
| GPIO8 | target SWDIO |
| GPIO6 | target nRESET (optional) |
| GPIO4 | target UART TX |
| GPIO5 | target UART RX |
| GPIO2 / GPIO1 | I2C0 SCL / SDA |
| GPIO48 | onboard WS2812 status LED |
| GPIO43 / GPIO44 | UART0 (FTDI) REPL |

Verified target: **GD32F303CCT6** (Cortex-M4, SWD, 8 MHz HXTAL). STM32F103 has code paths but is not hardware-verified.

## Repository layout

| Path | Purpose |
|---|---|
| `ports/`, `shared/` | overlay source files copied over the pinned MicroPython tree |
| `wifi_dap.py` | frozen WiFi CMSIS-DAP and TCP UART service |
| `boot.py` | reference copy of the stock MicroPython boot.py |
| `pyocd_wifi.py` | pyOCD Interface backend for the wireless DAP |
| `pyocd_gd32_pll.py` | pyOCD user script for GD32F303 PLL speed-up |
| `gd32f303_pll120.cfg` | OpenOCD target config for GD32F303 at 120 MHz / SWD 20 MHz |
| `wifi_serial.py` | PC-side TCP console for the target UART |
| `tools/hex2bin.py` | Intel HEX to flat binary converter |
| `offline_flash_boot.py` | legacy single-file offline-flash template (reference) |
| `dap_smoke.py`, `dap_vendor.py` | legacy HID-era tools; see limitations |
| `scripts/bootstrap.sh` | fetch MicroPython, initialize submodules, apply overlay |
| `scripts/build.sh` | bootstrap and build the firmware |
| `scripts/apply-overlay.sh` | sync the overlay into an existing MicroPython build tree (no reset) |
| `micropython-base.txt` | pinned upstream MicroPython commit |
| `DAP-MANUAL.md` | detailed user manual (Chinese) |
| `DAP-HANDOFF.md` | development notes, measured results and pitfalls (Chinese) |

The overlay deliberately does **not** include the local TinyUSB component override, submodule pointer changes or third-party source archives from the original development checkout. The build uses the upstream dependency pins from the pinned MicroPython base.

## Build

Prerequisites:

- Linux or WSL (recommended), git, make, Python 3
- **ESP-IDF 5.5.6** activated in the shell
- a C/C++ host toolchain as required by ESP-IDF

```bash
git clone <your-fork-url>/esp32s3-dap.git
cd esp32s3-dap

# Activate ESP-IDF 5.5.6 first, for example with your EIM activation script:
# source ~/.espressif/tools/activate_idf_v5.5.6.sh

./scripts/build.sh
```

`build.sh` calls `bootstrap.sh`, checks out the MicroPython base commit from `micropython-base.txt` (`ea71abfc106cee861e35d1b910df593782f2d843`), initializes submodules, copies the overlay, and runs:

```text
make -C .deps/micropython/ports/esp32 BOARD=ESP32_S3_DAP
```

Outputs:

```text
.deps/micropython/ports/esp32/build-ESP32_S3_DAP/firmware.bin
.deps/micropython/ports/esp32/build-ESP32_S3_DAP/micropython.bin
```

Useful environment variables:

- `MPY_DIR`: use an existing dedicated MicroPython checkout instead of `.deps/micropython`;
- `MPY_URL`: clone URL override;
- `JOBS`: build parallelism.

`MPY_DIR` is treated as a disposable build tree: `bootstrap.sh` resets tracked files to the pinned base and applies the overlay. Do not point it at a working tree containing uncommitted changes.

### Use an existing MicroPython build tree

If you already have a `~/micropython` checkout and an ESP-IDF environment, you can sync the overlay into that tree without cloning again:

```bash
# run from the esp32s3-dap repository root; default target is $HOME/micropython
./scripts/apply-overlay.sh

# or pass an explicit path
./scripts/apply-overlay.sh ~/micropython

# or use MPY_DIR
MPY_DIR=~/micropython ./scripts/apply-overlay.sh
```

The script overwrites `ports/`, `shared/` and `wifi_dap.py` in the target tree. It does not run `git checkout/reset` or update submodules, and warns if the pinned base commit is not in the target history. Then build with your existing ESP-IDF environment:

```bash
source ~/.espressif/tools/activate_idf_v5.5.6.sh
make -C ~/micropython/ports/esp32 BOARD=ESP32_S3_DAP
```

You can also run `make sync` from the repository root (default target `~/micropython`).

The first bootstrap downloads MicroPython and its submodules and can take a while. The first build also needs network access, because the ESP-IDF component manager fetches the pinned TinyUSB fork from GitHub.

## Flash

Full image (bootloader + partition table + application):

```powershell
esptool --chip esp32s3 --port <PORT> --baud 460800 write-flash 0x0 firmware.bin
```

Full flashing overwrites NVS (including WiFi credentials, USB mode and serial number) and may require reconfiguration.

Application-only update (preserves NVS and VFS):

```powershell
esptool --chip esp32s3 --port <PORT> --baud 460800 write-flash 0x10000 micropython.bin
```

The application image must fit the existing `factory` app partition.

## First boot and configuration

- `/boot.py` is the stock MicroPython default file.
- `/main.py` is generated only when VFS is first initialized. It contains DAP/UART startup and offline-flashing code.
- There is no `/boot.json` and no JSON configuration.
- `usbmode.get()` selects USB mode: `1` = TinyUSB (CDC + wired DAP), `0` = USB Serial/JTAG (no wired DAP).
- `usbmode.wifi()` selects wireless DAP startup; default is `0` (off).
- Target UART defaults to UART1 (TX=GPIO4, RX=GPIO5, 115200), selected by `SERIAL` in `main.py`.

Enable wireless DAP:

```python
import usbmode
usbmode.wifi(1)
usbmode.reboot()
```

Wireless credentials are stored in NVS with `wifi_dap.save_credentials(...)` and are never part of this repository.

If you are upgrading from an older development firmware, remove old `/boot.py` and `/boot.json` from the board and upload the new `/main.py` template or reinitialize VFS. The old custom `boot.py` can otherwise start a second DAP service.

## Usage

Wired DAP (USB):

```powershell
pyocd list
pyocd cmd -t gd32f303cc -c "read32 0xE000ED00"
```

In **EIDE**, select PyOCD or OpenOCD with the USB probe. For OpenOCD, the
provided `gd32f303_pll120.cfg` can be used as the target configuration. EIDE
cannot select the wireless DAP directly.

Wireless DAP (after `usbmode.wifi(1)` and reboot):

```powershell
python pyocd_wifi.py --host <board-ip> list
python pyocd_wifi.py --host <board-ip> cmd -t gd32f303cc `
    -u wifi-<board-ip>-5555 -c "read32 0xE000ED00"
```

Target UART over WiFi:

```powershell
python wifi_serial.py --host <board-ip>
```

Offline flashing: edit constants in `/main.py` (`AUTO_FLASH`, `FIRMWARE`, `TARGET`, `CHANNELS`, `FLASH_BASE`, `PLL`, ...). Set `AUTO_FLASH = True` to flash on each boot, or call:

```python
import main
main.flash_all()
```

from the REPL.

MSC:

```python
import usbmode
usbmode.msc(1)
usbmode.reboot()
```

## Limitations

- Wireless DAP is a TCP/network service; it does **not** enumerate as a USB device and EIDE cannot select it directly.
- OpenOCD has no direct support for the wireless TCP transport in this project; use wired USB with OpenOCD/EIDE.
- Wireless TCP is unauthenticated and unencrypted; use it only on a trusted 2.4 GHz network.
- Only one DAP host / offline-flash operation may access a target at the same time.
- SWD only; JTAG debug and SWO trace are not implemented.
- ESP32-S3 has four usable USB IN endpoints; the UART bridge can only be owned by USB CDC or WiFi TCP, not both.
- Wireless DAP shares the MicroPython GIL; heavy Python tasks can cause pyOCD timeouts.
- Offline flashing is verified on GD32F303CCT6; multi-channel and STM32F103 paths are not hardware-verified.
- `dap_smoke.py` and `dap_vendor.py` are legacy HID-era tools and do not match the current Bulk v2 firmware.

See [DAP-MANUAL.md](DAP-MANUAL.md) for the complete Chinese manual and [DAP-HANDOFF.md](DAP-HANDOFF.md) for development history and troubleshooting details.

## License and credits

Project-owned original code and documentation are licensed under the **GNU General Public License v3.0 (GPL-3.0)**; see [LICENSE](LICENSE). This is an OSI-approved open-source license that permits free use, modification, distribution and commercial use, but modified or derivative distributions must continue to be licensed under GPL-3.0 and provide the corresponding source code; closed-source redistribution of modifications is not permitted.

If you distribute firmware binaries, provide the complete corresponding source as required by GPL-3.0, including this repository, the pinned MicroPython base, and the third-party sources and licenses needed by the build.

Third-party components remain under their own licenses; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and [LICENSES/](LICENSES). The CMSIS-DAP core under `ports/esp32/dap/` is derived from Espressif's ESP32-DAPLink and ARM's CMSIS-DAP (Apache-2.0); MicroPython and TinyUSB are MIT-licensed; ESP-IDF is Apache-2.0. Their notice requirements still apply; MIT and Apache-2.0 are generally compatible with GPL-3.0.

The offline-flash module embeds the vendor flash algorithm `GD32F30x_HD.FLM` from the GigaDevice GD32F30x DFP; it is not project-owned. Before redistributing it in a GPL project, verify that the GigaDevice DFP license permits that.
