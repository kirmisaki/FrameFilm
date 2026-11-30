/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FileName : bluink_storage.c
 * Description: 用板载 W25Q64（8MB SPI NOR）替代 TF 卡，向上沿用 hal_sd.h 接口
 *
 * 方案（IDF 的 ext_flash_fatfs 模式）：
 *   spi_bus_initialize(SPI3) -> spi_bus_add_flash_device -> esp_flash_init
 *   -> esp_partition_register_external -> esp_vfs_fat_spiflash_mount_rw_wl
 * 挂载点仍是 /sdcard，经典 service_file / service_film 一行不用改。
 *
 * 硬件注意：W25Q64 的 /WP、/HOLD 必须上拉到 3V3，CS 建议外部上拉；
 * 40MHz 下若读写出错，先把 FLASH_FREQ_MHZ 降到 20 并给 input_delay_ns 留裕量。
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdbool.h>
#include <stdint.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_flash.h"
#include "esp_flash_spi_init.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"

#include "sys_log.h"
#include "hal_sd.h"

/*********************************************************************
 * MACROS
 */
#define STORAGE_TAG             "HAL_STORE"

#define STORAGE_SPI_HOST        SPI3_HOST
#define STORAGE_PART_LABEL      "bluink_fs"

#define FLASH_PIN_SCLK          (14)
#define FLASH_PIN_MOSI          (15)
#define FLASH_PIN_MISO          (16)
#define FLASH_PIN_CS            (17)

#define FLASH_FREQ_MHZ          (40)

/*********************************************************************
 * TYPEDEFS
 */

/*********************************************************************
 * CONSTANTS
 */

/*********************************************************************
 * LOCAL VARIABLES
 */
static esp_flash_t *s_flash;
static const esp_partition_t *s_part;
static wl_handle_t s_wl = WL_INVALID_HANDLE;
static bool s_bus_ready;
static uint8_t s_mounted;

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static esp_err_t storage_bus_start(void);
static esp_err_t storage_mount(bool format_if_mount_failed);
static bool storage_partition_is_blank(void);
static void storage_log_raw_id(void);
static esp_err_t storage_probe_flash(void);

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

void hal_sd_init(void)
{
    if (s_flash == NULL)
    {
        esp_err_t ret = storage_bus_start();
        if (ret != ESP_OK)
        {
            return;
        }

        /* 先用 1MHz 做一次裸 RDID：能区分“芯片没响应”和“驱动/频率问题”。
           返回 FF FF FF 或 00 00 00 说明硬件侧没回数据（未贴片/供电/CS/MISO 断）。 */
        storage_log_raw_id();

        if (storage_probe_flash() != ESP_OK)
        {
            sys_loge(STORAGE_TAG,
                     "external flash not detected; check U5 power/solder, /WP /HOLD tied to 3V3, CS pull-up and SPI wiring");
            return;
        }

        uint32_t flash_size = 0;
        ret = esp_flash_get_size(s_flash, &flash_size);
        if (ret != ESP_OK || flash_size == 0)
        {
            sys_loge(STORAGE_TAG, "get flash size failed: %s", esp_err_to_name(ret));
            spi_bus_remove_flash_device(s_flash);
            s_flash = NULL;
            return;
        }

        ret = esp_partition_register_external(s_flash, 0, flash_size, STORAGE_PART_LABEL,
                                              ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT,
                                              &s_part);
        if (ret != ESP_OK)
        {
            sys_loge(STORAGE_TAG, "register external partition failed: %s", esp_err_to_name(ret));
            s_part = NULL;
            spi_bus_remove_flash_device(s_flash);
            s_flash = NULL;
            return;
        }

        sys_logi(STORAGE_TAG, "external flash ready: %" PRIu32 " bytes on SPI%d, CS=%d",
                 flash_size, (int)STORAGE_SPI_HOST + 1, FLASH_PIN_CS);
    }

    if (!s_mounted)
    {
        /* 全新/刚擦除的 Flash 没有 FAT 文件系统：只在分区为空白时允许格式化一次。
           已有数据但损坏的分区不自动重建，避免误清用户图片。 */
        bool blank = storage_partition_is_blank();
        if (blank)
        {
            sys_logi(STORAGE_TAG, "blank external flash, format on first mount");
        }

        esp_err_t ret = storage_mount(blank);
        if (ret != ESP_OK)
        {
            sys_loge(STORAGE_TAG, "mount failed: %s", esp_err_to_name(ret));
        }
    }
}

int hal_sd_get_status(void)
{
    return s_mounted ? SD_MOUNT : SD_UNMOUNT;
}

void hal_sd_deinit(void)
{
    if (s_mounted && s_wl != WL_INVALID_HANDLE)
    {
        (void)esp_vfs_fat_spiflash_unmount_rw_wl(MOUNT_POINT, s_wl);
        s_wl = WL_INVALID_HANDLE;
        s_mounted = 0;
    }

    if (s_part != NULL)
    {
        (void)esp_partition_deregister_external(s_part);
        s_part = NULL;
    }

    if (s_flash != NULL)
    {
        (void)spi_bus_remove_flash_device(s_flash);
        s_flash = NULL;
    }

    if (s_bus_ready)
    {
        (void)spi_bus_free(STORAGE_SPI_HOST);
        s_bus_ready = false;
    }

    sys_logi(STORAGE_TAG, "storage deinitialized");
}

int hal_sd_format(void)
{
    if (s_flash == NULL)
    {
        /* 首次使用或挂载失败时，允许通过 BLE 0x2B 主动格式化 */
        hal_sd_init();
        if (s_flash == NULL)
        {
            return -1;
        }
    }

    esp_err_t ret = esp_vfs_fat_spiflash_format_rw_wl(MOUNT_POINT, STORAGE_PART_LABEL);
    if (ret != ESP_OK)
    {
        sys_loge(STORAGE_TAG, "format failed: %s", esp_err_to_name(ret));
        return -1;
    }

    if (!s_mounted)
    {
        ret = storage_mount(true);
        if (ret != ESP_OK)
        {
            sys_loge(STORAGE_TAG, "remount after format failed: %s", esp_err_to_name(ret));
            return -1;
        }
    }

    sys_logi(STORAGE_TAG, "storage formatted");
    return 0;
}

int hal_sd_get_space(uint64_t *total, uint64_t *free_bytes)
{
    if (!s_mounted || total == NULL || free_bytes == NULL)
    {
        return -1;
    }

    return esp_vfs_fat_info(MOUNT_POINT, total, free_bytes) == ESP_OK ? 0 : -1;
}

/* ------------------------------ 内部实现 ------------------------------ */

/* 以 1MHz 直接读 3 字节 JEDEC ID，不依赖 esp_flash 驱动：
   返回 FF FF FF / 00 00 00 说明硬件侧完全没有回数据。

   先发 0xAB（Release Power-down / Read ID）：
   上一版固件如果用过 0xB9 让 Flash 进入 deep power-down，复位或重新烧录
   并不会给 Flash 断电，它会一直不应答 RDID；0xAB 是单线命令，能把这种
   状态直接救回来，正常待机时发送也无副作用。 */
static void storage_log_raw_id(void)
{
    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = 1000000,
        .mode = 0,
        .spics_io_num = FLASH_PIN_CS,
        .queue_size = 1,
    };
    spi_device_handle_t dev = NULL;
    esp_err_t ret = spi_bus_add_device(STORAGE_SPI_HOST, &dev_cfg, &dev);
    if (ret != ESP_OK)
    {
        sys_loge(STORAGE_TAG, "raw RDID probe: add device failed: %s", esp_err_to_name(ret));
        return;
    }

    uint8_t rdpd[4] = {0xAB, 0x00, 0x00, 0x00};
    spi_transaction_t wake = {
        .length = sizeof(rdpd) * 8,
        .tx_buffer = rdpd,
    };
    (void)spi_device_transmit(dev, &wake);
    vTaskDelay(pdMS_TO_TICKS(2));   /* tRES1，给 Flash 退出掉电的时间 */

    uint8_t tx[4] = {0x9F, 0x00, 0x00, 0x00};
    uint8_t rx[4] = {0};
    spi_transaction_t t = {
        .length = sizeof(tx) * 8,
        .tx_buffer = tx,
        .rx_buffer = rx,
    };

    ret = spi_device_transmit(dev, &t);
    if (ret != ESP_OK)
    {
        sys_loge(STORAGE_TAG, "raw RDID probe failed: %s", esp_err_to_name(ret));
    }
    else
    {
        sys_logi(STORAGE_TAG, "raw RDID (1MHz) = %02X %02X %02X", rx[1], rx[2], rx[3]);
    }

    (void)spi_bus_remove_device(dev);
}

/* 40/20/10MHz 逐级重试：40MHz 对走线与焊接较敏感，降频可排除信号完整性问题 */
static esp_err_t storage_probe_flash(void)
{
    static const int freqs[] = {FLASH_FREQ_MHZ, 20, 10};

    for (size_t i = 0; i < sizeof(freqs) / sizeof(freqs[0]); i++)
    {
        esp_flash_spi_device_config_t dev_cfg = {
            .host_id = STORAGE_SPI_HOST,
            .cs_io_num = FLASH_PIN_CS,
            .io_mode = SPI_FLASH_SLOWRD,
            .input_delay_ns = 0,
            .cs_id = 0,
            .freq_mhz = freqs[i],
            .clock_source = SPI_CLK_SRC_DEFAULT,
        };

        esp_err_t ret = spi_bus_add_flash_device(&s_flash, &dev_cfg);
        if (ret != ESP_OK)
        {
            sys_loge(STORAGE_TAG, "add flash device (%d MHz) failed: %s", freqs[i], esp_err_to_name(ret));
            s_flash = NULL;
            continue;
        }

        ret = esp_flash_init(s_flash);
        if (ret == ESP_OK)
        {
            sys_logi(STORAGE_TAG, "external flash responded at %d MHz", freqs[i]);
            return ESP_OK;
        }

        sys_loge(STORAGE_TAG, "flash init at %d MHz failed: %s", freqs[i], esp_err_to_name(ret));
        (void)spi_bus_remove_flash_device(s_flash);
        s_flash = NULL;
    }

    return ESP_FAIL;
}

/* 判断分区是否为空白（全 0xFF/0x00）：区分“新 Flash”和“有数据但损坏” */
static bool storage_partition_is_blank(void)
{
    if (s_part == NULL)
    {
        return false;
    }

    uint8_t buf[512];
    if (esp_partition_read(s_part, 0, buf, sizeof(buf)) != ESP_OK)
    {
        return false;
    }

    for (size_t i = 0; i < sizeof(buf); i++)
    {
        if (buf[i] != 0xFF && buf[i] != 0x00)
        {
            return false;
        }
    }
    return true;
}

static esp_err_t storage_bus_start(void)
{
    if (s_bus_ready)
    {
        return ESP_OK;
    }

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = FLASH_PIN_MOSI,
        .miso_io_num = FLASH_PIN_MISO,
        .sclk_io_num = FLASH_PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };

    esp_err_t ret = spi_bus_initialize(STORAGE_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK)
    {
        sys_loge(STORAGE_TAG, "spi bus init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    s_bus_ready = true;
    return ESP_OK;
}

static esp_err_t storage_mount(bool format_if_mount_failed)
{
    esp_vfs_fat_mount_config_t mount_cfg = {
        .format_if_mount_failed = format_if_mount_failed,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    esp_err_t ret = esp_vfs_fat_spiflash_mount_rw_wl(MOUNT_POINT, STORAGE_PART_LABEL,
                                                     &mount_cfg, &s_wl);
    if (ret == ESP_OK)
    {
        s_mounted = 1;
        sys_logi(STORAGE_TAG, "mounted at %s", MOUNT_POINT);
    }

    return ret;
}
