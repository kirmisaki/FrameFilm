/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (c) 2026 kiritro
 *
 * Description: 硬件识别信息（芯片 / Flash / PSRAM / 目标板）
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <string.h>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_psram.h"
#include "esp_system.h"

#include "sys_cfg.h"
#include "sys_hw.h"

/*********************************************************************
 * MACROS
 */
#if defined(CONFIG_SPIRAM_MODE_OCT)
#define SYS_HW_PSRAM_BUS   (2)
#elif defined(CONFIG_SPIRAM_MODE_QUAD)
#define SYS_HW_PSRAM_BUS   (1)
#else
#define SYS_HW_PSRAM_BUS   (1)   /* 未启用外部 PSRAM 时按 quad 记录，实际 size 为 0 */
#endif

/*********************************************************************
 * GLOBAL FUNCTIONS
 */
void sys_hw_get_info(SysHwInfo_t *info)
{
    if(info == NULL)
    {
        return;
    }

    memset(info, 0, sizeof(*info));
    info->target_id = "";

    esp_chip_info_t chip;
    esp_chip_info(&chip);
    info->chip_id = (uint16_t)chip.model;
    info->chip_revision = chip.revision;

    /* get_size() 可能返回镜像头限制；这里用物理 ID 读真实容量 */
    if(esp_flash_get_physical_size(NULL, &info->flash_bytes) != ESP_OK)
    {
        info->flash_bytes = 0;
    }
    info->psram_bytes = (uint32_t)esp_psram_get_size();
    if(info->psram_bytes != 0)
    {
        info->psram_bus = SYS_HW_PSRAM_BUS;
    }

    if(chip.model != CHIP_ESP32S3)
    {
        return;
    }

    /* 机型 + 内存组合标识；与 build.ps1 / CMakePresets 的变体名保持一致 */
#if FRAMEFILM_STD == 1
    if(info->flash_bytes == 16u * 1024 * 1024 && info->psram_bytes == 8u * 1024 * 1024 &&
       info->psram_bus == 2)
    {
        info->target_id = "std-n16r8";
    }
#elif FRAMEFILM_PRO == 1
    if(info->flash_bytes == 4u * 1024 * 1024 && info->psram_bytes == 2u * 1024 * 1024 &&
       info->psram_bus == 1)
    {
        info->target_id = "pro-n4r2";
    }
    else if(info->flash_bytes == 16u * 1024 * 1024 && info->psram_bytes == 8u * 1024 * 1024 &&
            info->psram_bus == 2)
    {
        info->target_id = "pro-n16r8";
    }
#elif FRAMEFILM_MAX == 1
    if(info->flash_bytes == 16u * 1024 * 1024 && info->psram_bytes == 8u * 1024 * 1024 &&
       info->psram_bus == 2)
    {
        info->target_id = "max-n16r8";
    }
#elif FRAMEFILM_STILL == 1
    if(info->flash_bytes == 16u * 1024 * 1024 && info->psram_bytes == 8u * 1024 * 1024 &&
       info->psram_bus == 2)
    {
        info->target_id = "still-n16r8";
    }
#endif

#if defined(SYS_HW_BOARD_TARGET)
    /* 板级工程（如 blu_ink）复用本文件时由 board 头给出目标标识 */
    info->target_id = SYS_HW_BOARD_TARGET;
#endif
}
