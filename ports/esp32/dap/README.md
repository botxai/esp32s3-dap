# CMSIS-DAP probe core (vendored from ESP32-DAPLink)

These files are copied from the `debug_probe` component of **ESP32-DAPLink**
(Espressif). They provide the CMSIS-DAP command layer plus an ESP32-specific
"dedicated GPIO" backend that bit-bangs SWD.

- Upstream: Espressif ESP32-DAPLink
- License: Apache-2.0, see the SPDX headers in each file

## What was changed

- **Layout**: upstream keeps the ARM CMSIS-DAP core under `DAP/{Config,Include,Source}`;
  here it is flattened into this one directory.
- `DAP.c`, `DAP.h`, `DAP_vendor.c`, `JTAG_DP.c`, `SW_DP.c`: **byte-for-byte
  identical to upstream.**
- `DAP_config.h`: Kconfig symbols replaced with fixed values -- `DAP_SWD 1`,
  `DAP_JTAG 0`, `DAP_DEFAULT_SWJ_CLOCK 1000000U`.
- `debug_gpio.h`, `debug_gpio_dedic.c/.h`: the Kconfig pin numbers
  (`CONFIG_DEBUG_PROBE_GPIO_*`) became runtime variables
  (`g_dap_swclk_pin` / `g_dap_swdio_pin`) so the `dap` module can change them;
  the JTAG branch is compiled out (`#if 0`); added
  `debug_probe_deinit_swd_pins()` so the SWD bundles can be rebuilt on new pins
  without a reboot.
- `swd.c`: the `CONFIG_DEBUG_PROBE_IFACE_SWD` guards were removed.
- `DAP_config.h`: `PIN_nRESET_IN()` / `PIN_nRESET_OUT()` were stubs; they now
  drive an optional open-drain reset pin (`g_dap_reset_pin`, set from the `dap`
  module).  `RESET_TARGET()` still reports "no custom sequence", so the host
  performs the reset through `DAP_SWJ_Pins`.

## Not copied

- `esp_usb_jtag.c` -- the upstream USB bridge. This port instead calls
  `DAP_ProcessCommand()` directly from a TinyUSB HID callback
  (`ports/esp32/mp_usbd_hid.c`).
- `Kconfig`, `CMakeLists.txt` -- the component is built by
  `ports/esp32/esp32_common.cmake` instead.
- `noflash.lf` -- no IRAM placement yet (known limitation, see DAP-HANDOFF.md).
- `include/` -- upstream's exported headers; `debug_probe.h` covers what is used.

## Notes

- `swd_init()` / `debug_probe_init()` and the FreeRTOS task in `swd.c` are
  **not used** by this port: everything runs synchronously through
  `DAP_Setup()` and `DAP_ProcessCommand()`. See `ports/esp32/mod_dap.h`.
- `debug_gpio_reg.c/.h` come along from upstream but are not compiled.
