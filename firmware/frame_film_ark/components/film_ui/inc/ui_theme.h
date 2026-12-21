#ifndef __UI_THEME_H__
#define __UI_THEME_H__

/*********************************************************************
 * frame_film_ark 主题层：假彩色通行证 UI 的语义色（ColorFast 8bpp 调色板索引）
 *
 * 设计约束（见 docs/INK_CHANGELOG.md 与实现计划 §6.2）：
 *   · 彩底只用 ColorFast 55 色色板里的**纯色**，不做任何网点/棋盘抖动
 *     （1px 抖点在 480x720 上整屏发毛发脏）；
 *   · 黄卡（索引 63）是 mono 活区：所有会变的内容只能落在黄卡里，
 *     因为 mono 波形的"白"实际是黄，擦掉黑墨会在原位留下黄色；
 *   · 彩印区（纸板底 / 白卡套 / 藕粉挂绳）上的墨迹必须永不变动。
 *
 * 本头不依赖 ESP-IDF / LVGL，便于主机单测与预览渲染共用。
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>

/*********************************************************************
 * MACROS
 */
/* 逻辑画布（与 ui_conf.h 的 UI_LOGICAL_W/H 一致） */
#define UI_THEME_W                      (480)
#define UI_THEME_H                      (720)
#define UI_THEME_BYTES                  (UI_THEME_W * UI_THEME_H)

/* ColorFast 8bpp 调色板索引（数值即色板下标，勿改） */
typedef enum
{
    UI_COL_INK   = 0,    /* 墨黑（也用于彩底里的静态黑线/黑字） */
    UI_COL_PAPER = 21,   /* 纯白：白卡套 / 月亮 / 白贴纸 / 白字 */
    UI_COL_CARD  = 63,   /* 黄卡：mono 活区（唯一允许放动态内容的底色） */
    UI_COL_BOARD = 19,   /* 纸板底 / 挂孔扣（暖浅灰，代原型"奶油底"） */
    UI_COL_ROSE  = 31,   /* 暖藕粉：挂绳 / 粉点 / 十字（代原型"粉"） */
    UI_COL_SAGE  = 39,   /* 灰绿：薄荷点（代原型"薄荷"） */
    UI_COL_NIGHT = 29,   /* 夜紫：休眠底（代原型"藕紫"） */
    UI_COL_RED   = 46,   /* 印章红:红章双圈 */
    UI_COL_GOLD  = 59,   /* 芥末黄：星 / 淡黄点 */
    /* 以下为色板内备用实色（M3 换皮用，当前页面未取用） */
    UI_COL_SAND  = 15,
    UI_COL_BRICK = 47,
    UI_COL_TEAL  = 49,
    UI_COL_GRASS = 52,
} ui_color_t;

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 调色板索引 → 24bit RGB（0xRRGGBB）
 *
 * 供主机单测 / 预览渲染把 8bpp 帧转成真机色 PNG；固件页面不调用。
 * 与 tools/ForFilm/js/convert.js 的 CF_PALETTE_FAST 表逐项一致。
 *
 * @param index ColorFast 色板下标 0..63
 * @return 0xRRGGBB
 */
uint32_t ui_theme_rgb(uint8_t index);

#ifdef __cplusplus
}
#endif

#endif /* __UI_THEME_H__ */
