#ifndef __UI_DRAW8_H__
#define __UI_DRAW8_H__

/*********************************************************************
 * 8bpp 索引画布（逻辑竖屏 480x720）基础图元
 *
 * 彩底层（ui_bg）用它程序化绘制：全部是**实色**填充，无抗锯齿、无网点
 * （设计与像素约定见 ui_theme.h）。纯 C、不依赖 ESP-IDF / LVGL，
 * 主机单测直接编译本文件即可。
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>

#include "ui_theme.h"

/*********************************************************************
 * TYPEDEFS
 */
typedef struct
{
    uint8_t *px;    /* 索引缓冲：px[y * w + x]，8bpp ColorFast 索引 */
    int w;
    int h;
} ui_canvas_t;

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 整屏填一个索引色
 */
void ui_draw8_clear(ui_canvas_t *c, uint8_t color);

/**
 * @brief 轴对齐实心矩形（含端点：x..x+w-1）
 */
void ui_draw8_rect(ui_canvas_t *c, int x, int y, int w, int h, uint8_t color);

/**
 * @brief 轴对齐实心圆
 */
void ui_draw8_circle(ui_canvas_t *c, int cx, int cy, int r, uint8_t color);

/**
 * @brief 圆环（外半径 r，线宽 t 向内长）
 */
void ui_draw8_circle_ring(ui_canvas_t *c, int cx, int cy, int r, int t, uint8_t color);

/**
 * @brief 粗线段（圆头圆角：线宽 width，两端半圆帽）
 */
void ui_draw8_line(ui_canvas_t *c, int x0, int y0, int x1, int y1, int width, uint8_t color);

/**
 * @brief 轴对齐圆角矩形填充（外接框 x..x+w-1, y..y+h-1，圆角半径 r）
 */
void ui_draw8_round_rect(ui_canvas_t *c, int x, int y, int w, int h, int r, uint8_t color);

/**
 * @brief 轴对齐圆角矩形描边（线宽 t 向内长）
 */
void ui_draw8_round_rect_ring(ui_canvas_t *c, int x, int y, int w, int h, int r, int t,
                              uint8_t color);

/**
 * @brief 旋转圆角矩形填充：绕中心 (cx,cy) 旋转 angle_deg 度（屏幕坐标 y 向下，正值顺时针）
 */
void ui_draw8_round_rect_rot(ui_canvas_t *c, int cx, int cy, int w, int h, int r,
                             double angle_deg, uint8_t color);

/**
 * @brief 旋转圆角矩形描边（线宽 t 向内长）
 */
void ui_draw8_round_rect_rot_ring(ui_canvas_t *c, int cx, int cy, int w, int h, int r,
                                  double angle_deg, int t, uint8_t color);

/**
 * @brief 多边形填充（奇偶规则），pts 为 x0,y0,x1,y1,... 共 n 个点
 */
void ui_draw8_polygon(ui_canvas_t *c, const int *pts, int n, uint8_t color);

#ifdef __cplusplus
}
#endif

#endif /* __UI_DRAW8_H__ */
