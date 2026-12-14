#ifndef __APP_GB_H__
#define __APP_GB_H__

/*********************************************************************
 * Game Boy 模拟器 app（仅 Ark n16r8）
 *
 * 走 DIRECT 直绘层：模拟器把 160×144 画面二值化、3 倍放大后直接交给
 * hal_epd 的 mono 快刷上屏，不经过 LVGL。控制来自 ForFilm 全屏手柄
 * （BLE 0x75 → service_gamepad），本机三按键作为兜底方向输入。
 *********************************************************************/

#include "app_interface.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const app_entry_t g_app_gb_entry;

#ifdef __cplusplus
}
#endif

#endif /* __APP_GB_H__ */
