#ifndef __APP_GB_H__
#define __APP_GB_H__

/*********************************************************************
 * Game Boy 模拟器 app（Ark 双变体，CONFIG_INK_HAS_GB）
 *
 * 单 app 跨两层：ROM 列表页是普通 UI 页面（app_shell + LVGL），选中后
 * 调 ui_core_pause() 把面板交给模拟器直绘 —— 160×144 画面按设置页选的
 * 渲染模式转换成 1bpp、3 倍放大后走 hal_epd 的 mono 快刷，退出时
 * ui_core_resume() 重绘列表页。控制来自 ForFilm 全屏手柄（BLE 0x75 →
 * service_gamepad）；设备物理键负责列表导航，n4r2 无 BACK 键时双击确认键退出。
 *********************************************************************/

#include "app_interface.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 参数通道契约（payload = TLV 列表）----
 * TAG / 取值范围放在 app 自己的头文件里：设置页（app_manager_param_get/set）
 * 直接按这套语义读写；GB 目前没有 BLE 参数通道（param_ch = 0）。 */

/* 画面渲染模式（落盘值即候选下标，与设置页候选表同序） */
#define APP_GB_RENDER_BINARY    (0)     /* 160×144 阈值二值化 → 3× 放大（块状纯黑白） */
#define APP_GB_RENDER_COARSE    (1)     /* 160×144 Atkinson 抖动 → 3× 放大（粗网点） */
#define APP_GB_RENDER_FINE      (2)     /* 3× 放大到 480×432 再 Atkinson 抖动（细网点） */
#define APP_GB_RENDER_NUM       (3)

/* TAG */
#define APP_GB_TAG_RENDER_MODE  (0x01)  /* 1B：APP_GB_RENDER_* */

extern const app_entry_t g_app_gb_entry;

#ifdef __cplusplus
}
#endif

#endif /* __APP_GB_H__ */
