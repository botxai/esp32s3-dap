# Third-party notices

## Project license

Project-owned original code and documentation are licensed under the
**PolyForm Noncommercial License 1.0.0** (see `LICENSE`): non-commercial use is
free, while commercial or profit-making use is not permitted without separate
permission. This license applies only to copyrights held by this project and
does not change the licenses of the third-party components below.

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
