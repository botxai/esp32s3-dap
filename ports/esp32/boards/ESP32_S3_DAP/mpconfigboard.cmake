include(boards/mpconfigboard_esp32s3_common.cmake)
set(MICROPY_HW_USB_DAP ON)   # CMSIS-DAP v2 bulk 接口
set(MICROPY_HW_USB_MSC ON)   # 虚拟 USB 驱动器（usbmsc 分区）
set(MICROPY_HW_USB_MSC_RUNTIME ON)   # 运行期通过 usbmode.msc() 开关 MSC
set(MICROPY_FROZEN_MANIFEST ${MICROPY_BOARD_DIR}/manifest.py)
list(APPEND SDKCONFIG_DEFAULTS
    ${CMAKE_CURRENT_LIST_DIR}/sdkconfig.board
    boards/sdkconfig.flash_qio_80m
    boards/sdkconfig.csi
    boards/sdkconfig.spiram_oct   # 板载为 octal（OPI）PSRAM，而非 quad
)