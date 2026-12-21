/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (c) 2026 kiritro
 *
 * FileName : /film_ui/inc/lv_attr_ext_ram.h
 * Description : LVGL 属性覆盖头（由 CONFIG_LV_ATTRIBUTE_USE_CUSTOM_INCLUDE 引入）
 *
 * LVGL 内置内存池 work_mem_int（CONFIG_LV_MEM_SIZE，默认 64KB）默认是内部
 * DRAM 的 .bss，是固件内部 RAM 占用最大的静态项之一。这里把它重定向到
 * .ext_ram.bss，由 CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY 负责链路
 * 放置与启动清零；配置未开时 EXT_RAM_BSS_ATTR 展开为空，行为退回原样。
 *
 *********************************************************************/

#ifndef __LV_ATTR_EXT_RAM_H__
#define __LV_ATTR_EXT_RAM_H__

#include "esp_attr.h"

#define LV_ATTRIBUTE_LARGE_RAM_ARRAY    EXT_RAM_BSS_ATTR

#endif /* __LV_ATTR_EXT_RAM_H__ */
