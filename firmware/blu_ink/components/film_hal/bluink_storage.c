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

        esp_flash_spi_device_config_t dev_cfg = {
            .host_id = STORAGE_SPI_HOST,
            .cs_io_num = FLASH_PIN_CS,
            .io_mode = SPI_FLASH_SLOWRD,
            .input_delay_ns = 0,
            .cs_id = 0,
            .freq_mhz = FLASH_FREQ_MHZ,
            .clock_source = SPI_CLK_SRC_DEFAULT,
        };

        ret = spi_bus_add_flash_device(&s_flash, &dev_cfg);
        if (ret != ESP_OK)
        {
            sys_loge(STORAGE_TAG, "add flash device failed: %s", esp_err_to_name(ret));
            s_flash = NULL;
            return;
        }

        ret = esp_flash_init(s_flash);
        if (ret != ESP_OK)
        {
            sys_loge(STORAGE_TAG, "flash init failed: %s", esp_err_to_name(ret));
            spi_bus_remove_flash_device(s_flash);
            s_flash = NULL;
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
                 flash_size, STORAGE_SPI_HOST, FLASH_PIN_CS);
    }

    if (!s_mounted)
    {
        /* 与 SD 版本一致：开机不自动格式化，只有明确的格式化命令才重建文件系统 */
        esp_err_t ret = storage_mount(false);
        if (ret != ESP_OK)
        {
            sys_loge(STORAGE_TAG, "mount failed: %s (format is disabled on boot)", esp_err_to_name(ret));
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
