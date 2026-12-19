# Third-party notices

## Project license

Project-owned original code and documentation are licensed under the
**GNU General Public License v3.0 (GPL-3.0)**, version 3 (see `LICENSE`). This
license applies to project-owned copyrights; third-party components remain
under their own licenses. MIT and Apache-2.0 are generally compatible with
GPL-3.0, and their notice requirements must still be satisfied when the
combined work is distributed.

## Project-owned original work

Examples of project-owned original work include:

- the ESP32_S3_DAP board port and its integration into the MicroPython ESP32 port;
- the USB mode/NVS configuration, DAP USB integration, WiFi DAP and target UART bridge;
- the offline-flash scheduler in the `/main.py` template and the FLM loading, execution and verification logic in `ports/esp32/mod_offline_flash.c`, excluding the third-party SWD core and GD32 FLM;
- the PC-side tools and the documentation.

## GigaDevice GD32F30x FLM

`ports/esp32/mod_offline_flash.c` embeds the vendor flash algorithm
`GD32F30x_HD.FLM` from the GigaDevice GD32F30x DFP (2.2.1) as `s_flm_blob`.
This vendor-supplied flash algorithm is not project-owned code and is not
covered by the project's GPL-3.0 license. Before using or redistributing it in
a GPL-licensed project, check the license terms supplied with the GigaDevice
DFP and confirm that they permit that distribution.

## Third-party components

This project builds on and redistributes modified copies of the following
components. Their original license terms continue to apply to their files.

## MicroPython

- License: MIT
- Upstream: https://github.com/micropython/micropython
- Copyright: Damien P. George and MicroPython contributors
- License text: `LICENSES/MIT-MicroPython.txt`

The files under `ports/` and `shared/` are modified copies/overlays of files
from MicroPython, applied to a pinned upstream commit. The upstream license is
included in the MicroPython source tree fetched by the build scripts.

## CMSIS-DAP core (ESP32-DAPLink / ARM CMSIS-DAP)

- License: Apache-2.0
- Location: `ports/esp32/dap/`
- Source: Espressif ESP32-DAPLink, derived from ARM CMSIS-DAP
- License text: `LICENSES/Apache-2.0.txt`

The original copyright and SPDX headers are retained in those files.

## TinyUSB

- License: MIT
- Upstream: https://github.com/hathach/tinyusb
- MicroPython fork used by the build: https://github.com/micropython/tinyusb-espressif
- License text: `LICENSES/MIT-TinyUSB.txt`

TinyUSB is not vendored in this repository; the pinned MicroPython build
fetches it through the ESP-IDF component manager.

## ESP-IDF

- License: Apache-2.0
- Upstream: https://github.com/espressif/esp-idf
- License text: `LICENSES/Apache-2.0.txt`

Required to build and flash the ESP32-S3 firmware. ESP-IDF is not vendored in
this repository.

## Host tools

pyOCD and OpenOCD are optional host-side tools and are not bundled. Their
respective licenses apply to those tools.
