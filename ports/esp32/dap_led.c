/*
 * CMSIS-DAP 探针的 WS2812 状态灯驱动（见 dap_led.h）。
 *
 * 颜色：
 *   未连接                灭
 *   已连接、目标已停止    蓝
 *   目标运行中            绿
 */
#include "py/mpconfig.h"

#if defined(MICROPY_HW_DAP_LED_PIN) && MICROPY_HW_USB_DAP

#include "soc/soc_caps.h"

#if SOC_RMT_SUPPORTED

#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_log.h"

#include "dap_led.h"

static const char *TAG = "dap_led";

#define LED_BRIGHTNESS MICROPY_HW_DAP_LED_BRIGHTNESS

// WS2812 位时序，单位为 100ns tick（RMT 分辨率 10 MHz）：
//   0 -> 高电平 300ns，低电平 900ns
//   1 -> 高电平 900ns，低电平 300ns
#define LED_T0H 3
#define LED_T0L 9
#define LED_T1H 9
#define LED_T1L 3

static rmt_channel_handle_t s_chan = NULL;
static rmt_encoder_handle_t s_encoder = NULL;

static bool s_connected;
static bool s_running;

static bool dap_led_init(void) {
    if (s_chan != NULL) {
        return true;
    }

    rmt_tx_channel_config_t tx_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .gpio_num = MICROPY_HW_DAP_LED_PIN,
        .mem_block_symbols = 48,
        .resolution_hz = 10 * 1000 * 1000,
        .trans_queue_depth = 4,
    };
    if (rmt_new_tx_channel(&tx_cfg, &s_chan) != ESP_OK) {
        ESP_LOGE(TAG, "cannot create RMT TX channel");
        s_chan = NULL;
        return false;
    }

    rmt_bytes_encoder_config_t enc_cfg = {
        .bit0 = { .level0 = 1, .duration0 = LED_T0H, .level1 = 0, .duration1 = LED_T0L },
        .bit1 = { .level0 = 1, .duration0 = LED_T1H, .level1 = 0, .duration1 = LED_T1L },
        .flags.msb_first = 1,
    };
    if (rmt_new_bytes_encoder(&enc_cfg, &s_encoder) != ESP_OK) {
        ESP_LOGE(TAG, "cannot create RMT bytes encoder");
        rmt_del_channel(s_chan);
        s_chan = NULL;
        return false;
    }
    if (rmt_enable(s_chan) != ESP_OK) {
        ESP_LOGE(TAG, "cannot enable RMT channel");
        return false;
    }
    ESP_LOGI(TAG, "WS2812 status LED on GPIO%d", MICROPY_HW_DAP_LED_PIN);
    return true;
}

// RMT 编码器会异步读取缓冲区，因此轮换使用几个槽位，而不是阻塞等待发送完成。
#define LED_TX_SLOTS (4)
static uint8_t s_tx_buf[LED_TX_SLOTS][3];
static uint8_t s_tx_slot;

void dap_led_rgb(uint8_t r, uint8_t g, uint8_t b) {
    if (!dap_led_init()) {
        return;
    }

    // 该函数会在 TinyUSB 回调中调用，因此绝不能阻塞：等待 RMT 传输完成
    //（通常 30us，但出错时可能等到超时）会阻塞 USB 任务，进而卡死 CDC 接口。
    uint8_t *buf = s_tx_buf[s_tx_slot];
    s_tx_slot = (uint8_t)((s_tx_slot + 1) % LED_TX_SLOTS);
    buf[0] = g;     // WS2812 需要 GRB 顺序。
    buf[1] = r;
    buf[2] = b;

    rmt_transmit_config_t tx_cfg = {
        .loop_count = 0,
        .flags.eot_level = 0,
    };
    // 如果队列已满则丢弃本次更新；这只会出现在极端情况下。
    (void)rmt_transmit(s_chan, s_encoder, buf, sizeof(s_tx_buf[0]), &tx_cfg);
}

static void dap_led_refresh(void) {
    if (!s_connected) {
        dap_led_rgb(0, 0, 0);
    } else if (s_running) {
        dap_led_rgb(0, LED_BRIGHTNESS, 0);
    } else {
        dap_led_rgb(0, 0, LED_BRIGHTNESS);
    }
}

void dap_led_connected(int on) {
    if (s_connected == (bool)on) {
        return;
    }
    s_connected = on;
    dap_led_refresh();
}

void dap_led_running(int on) {
    if (s_running == (bool)on) {
        return;
    }
    s_running = on;
    dap_led_refresh();
}

#endif // SOC_RMT_SUPPORTED

#endif // MICROPY_HW_DAP_LED_PIN && MICROPY_HW_USB_DAP
