#ifndef __APP_GB_H__
#define __APP_GB_H__

/*********************************************************************
 * Game Boy 模拟器 app（Ark 双变体，CONFIG_ARK_HAS_GB）
 *
 * 单 app 跨两层：ROM 列表页是普通 UI 页面（app_shell + LVGL），选中后
 * 调 ui_core_pause() 把面板交给模拟器直绘 —— 160×144 画面二值化、3 倍
 * 放大后走 hal_epd 的 mono 快刷，退出时 ui_core_resume() 重绘列表页。
 * 控制来自 ForFilm 全屏手柄（BLE 0x75 → service_gamepad）；设备物理键
 * 负责列表导航，n4r2 无 BACK 键时双击确认键退出。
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
