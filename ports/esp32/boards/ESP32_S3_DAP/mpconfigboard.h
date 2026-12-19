#ifndef MICROPY_HW_BOARD_NAME
#define MICROPY_HW_BOARD_NAME               "ESP32S3 DAP"
#endif
#define MICROPY_HW_MCU_NAME                 "ESP32-S3"

// 板载 WS2812 RGB LED：蓝色 = 主机已连接，绿色 = 目标运行中。
#define MICROPY_HW_DAP_LED_PIN              (48)
#define MICROPY_HW_DAP_LED_BRIGHTNESS       (32)

// 兜底 REPL：两种 USB 模式下 UART0(GPIO43/44) 始终可进
#define MICROPY_HW_ENABLE_UART_REPL         (1)

// 两条 USB 路径都编进固件，运行期用 NVS 二选一启用
#define MICROPY_HW_ENABLE_USBDEV            (1)   // TinyUSB / CDC 线
#define MICROPY_HW_ESP_USB_SERIAL_JTAG      (1)   // USB Serial/JTAG 线（与 TinyUSB 运行期二选一）
#define MICROPY_HW_USB_DUAL_MODE            (1)   // 允许两者同时编译，运行期按 NVS 切换
#define MICROPY_HW_USB_DAP                  (1)   // CMSIS-DAP v2 bulk 接口（USB 有线调试）
#define MICROPY_HW_USB_MSC                  (1)   // 编入虚拟 U 盘（暴露 usbmsc 分区）
#define MICROPY_HW_USB_MSC_RUNTIME          (1)   // MSC 运行期开关，默认关，usbmode.msc(0/1)
#define MICROPY_HW_USB_VID                   (0x0d28)   // ARM mbed VID（DAPLink，pyOCD/OpenOCD 默认识别）
#define MICROPY_HW_USB_PID                   (0x0204)   // DAPLink PID


// 回退开关：如果主机在流水线 HID 路径下工作异常，可取消注释
// 以下宏，让探针恢复为一次只处理一条命令。DAP_config.h 用 #ifndef
// 保护自己的默认值，且本头文件会先被包含。
//#define DAP_PACKET_COUNT                    (1U)

// 端口默认 SCL=9/SDA=8，但 GPIO8 是默认 SWDIO，I2C0 会与调试探针
// 争抢引脚。让 I2C0 避开 SWD、USB、UART0 以及 flash/PSRAM 引脚。
#define MICROPY_HW_I2C0_SCL                 (2)
#define MICROPY_HW_I2C0_SDA                 (1)