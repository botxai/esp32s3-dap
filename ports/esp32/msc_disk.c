/*
 * ESP32 端口的 USB 大容量存储（MSC）支持。
 *
 * 将专用的 "usbmsc" FAT 分区暴露为虚拟 USB 驱动器。该分区与 MicroPython
 * 的 "/" 文件系统（"vfs"，LittleFS）相互独立，因此主机可随时读写该驱动器，
 * 不会与 MicroPython 冲突。
 */
#include "py/mphal.h"

#if MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_MSC

#include <string.h>
#include "tusb.h"
#include "esp_partition.h"

#define MSC_BLOCK_SIZE (4096)

static const esp_partition_t *msc_partition;
static uint8_t msc_cache[MSC_BLOCK_SIZE];

static void msc_disk_init(void) {
    if (msc_partition == NULL) {
        // "usbmsc" 分区在启动时（main.c）以 FAT 子类型创建。
        msc_partition = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "usbmsc");
        if (msc_partition == NULL) {
            msc_partition = esp_partition_find_first(
                ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "usbmsc");
        }
    }
}

static bool msc_disk_ready(void) {
    msc_disk_init();
    return msc_partition != NULL;
}

// 收到 SCSI_CMD_INQUIRY 时调用。
void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16], uint8_t product_rev[4]) {
    (void)lun;
    const char *s;

    memset(vendor_id, ' ', 8);
    memset(product_id, ' ', 16);
    memset(product_rev, ' ', 4);

    s = MICROPY_HW_USB_MSC_INQUIRY_VENDOR_STRING;
    memcpy(vendor_id, s, strlen(s) > 8 ? 8 : strlen(s));
    s = MICROPY_HW_USB_MSC_INQUIRY_PRODUCT_STRING;
    memcpy(product_id, s, strlen(s) > 16 ? 16 : strlen(s));
    s = MICROPY_HW_USB_MSC_INQUIRY_REVISION_STRING;
    memcpy(product_rev, s, strlen(s) > 4 ? 4 : strlen(s));
}

// 收到 Test Unit Ready 命令时调用。
bool tud_msc_test_unit_ready_cb(uint8_t lun) {
    (void)lun;
    return msc_disk_ready();
}

// 收到 SCSI_CMD_READ_CAPACITY_10 和 SCSI_CMD_READ_FORMAT_CAPACITY 时调用。
void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size) {
    (void)lun;
    msc_disk_init();
    *block_size = MSC_BLOCK_SIZE;
    *block_count = (msc_partition == NULL) ? 0 : (uint32_t)(msc_partition->size / MSC_BLOCK_SIZE);
}

// 收到 Start Stop Unit 命令时调用。
bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject) {
    (void)lun;
    (void)power_condition;
    (void)start;
    (void)load_eject;
    return true;
}

// 收到 READ10 命令时调用。
int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize) {
    (void)lun;
    if (!msc_disk_ready()) {
        return -1;
    }
    uint32_t addr = (uint32_t)lba * MSC_BLOCK_SIZE + offset;
    if (esp_partition_read(msc_partition, addr, buffer, bufsize) != ESP_OK) {
        return -1;
    }
    return (int32_t)bufsize;
}

// 收到 WRITE10 命令时调用。
int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize) {
    (void)lun;
    if (!msc_disk_ready()) {
        return -1;
    }

    uint32_t addr = (uint32_t)lba * MSC_BLOCK_SIZE + offset;
    uint32_t remaining = bufsize;
    const uint8_t *src = buffer;

    // esp_partition_erase_range 会擦除整个 4 KiB 页，因此非页对齐的写入
    // 需要通过缓存做读-改-写。
    while (remaining > 0) {
        uint32_t block_addr = (addr / MSC_BLOCK_SIZE) * MSC_BLOCK_SIZE;
        uint32_t block_off = addr - block_addr;
        uint32_t chunk = MSC_BLOCK_SIZE - block_off;
        if (chunk > remaining) {
            chunk = remaining;
        }

        if (block_off == 0 && chunk == MSC_BLOCK_SIZE) {
            // 整页：先擦除再直接写入。
            if (esp_partition_erase_range(msc_partition, block_addr, MSC_BLOCK_SIZE) != ESP_OK) {
                return -1;
            }
            if (esp_partition_write(msc_partition, block_addr, src, chunk) != ESP_OK) {
                return -1;
            }
        } else {
            // 部分页：读-改-写。
            if (esp_partition_read(msc_partition, block_addr, msc_cache, MSC_BLOCK_SIZE) != ESP_OK) {
                return -1;
            }
            memcpy(msc_cache + block_off, src, chunk);
            if (esp_partition_erase_range(msc_partition, block_addr, MSC_BLOCK_SIZE) != ESP_OK) {
                return -1;
            }
            if (esp_partition_write(msc_partition, block_addr, msc_cache, MSC_BLOCK_SIZE) != ESP_OK) {
                return -1;
            }
        }

        src += chunk;
        addr += chunk;
        remaining -= chunk;
    }

    return (int32_t)bufsize;
}

// 收到不在内置列表中的 SCSI 命令时调用。
int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize) {
    (void)buffer;
    (void)bufsize;
    int32_t resplen = 0;
    switch (scsi_cmd[0]) {
        case SCSI_CMD_PREVENT_ALLOW_MEDIUM_REMOVAL:
            break;

        default:
            tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
            resplen = -1;
            break;
    }
    return resplen;
}

#endif // MICROPY_HW_ENABLE_USBDEV && MICROPY_HW_USB_MSC
