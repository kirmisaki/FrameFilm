#ifndef __UI_DRAW1_H__
#define __UI_DRAW1_H__

/*********************************************************************
 * 1bpp 位图画布（I1 墨迹层，逻辑 480x720 的子画布）基础图元
 *
 * 与 ui_draw8（8bpp 彩底）配对：本模块直接画在 LVGL I1 层使用的 1bpp 位图上，
 * 供 Ink 时钟页把整张黄卡海报（表盘 / 指针 / 数字窗 / 日期块）画成一张 I1 图。
 *
 * 位序约定（与 LVGL I1 及 ui_display 一致）：
 *   · 每行 stride = (w+7)/8 字节，MSB 是行首像素；
 *   · 位 1 = 白（无墨，露出黄卡），位 0 = 黑墨；
 *   · 函数参数 black：1 = 画墨（清位），0 = 擦白（置位，用于反白字/轴心）。
 * 坐标约定：连续逻辑坐标，像素 (x,y) 的中心在 (x+0.5, y+0.5)；
 * 无抗锯齿（1bpp 阈值），与设计稿在 1x 下的观感一致。
 *
 * 纯 C、不依赖 IDF / LVGL（只依赖 ui_ink_text 的字表结构）。
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>

#include "ui_ink_text.h"

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * TYPEDEFS
 */
typedef struct
{
    uint8_t *bits;  /* 行优先 1bpp 位图（位 1 = 白，位 0 = 黑墨） */
    int w;
    int h;
    int stride;     /* 行字节数 = (w + 7) / 8 */
} ui_canvas1_t;

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 整块填黑（black=1）或擦白（black=0）
 */
void ui_draw1_clear(ui_canvas1_t *c, int black);

/**
 * @brief 轴对齐实心矩形（连续坐标 x..x+w, y..y+h）
 */
void ui_draw1_rect(ui_canvas1_t *c, double x, double y, double w, double h, int black);

/**
 * @brief 实心圆（圆心 cx,cy，半径 r）
 */
void ui_draw1_circle(ui_canvas1_t *c, double cx, double cy, double r, int black);

/**
 * @brief 圆环（外半径 r，线宽 t 向内长）
 */
void ui_draw1_circle_ring(ui_canvas1_t *c, double cx, double cy, double r, double t,
                          int black);

/**
 * @brief 粗线段（线宽 width，两端半圆帽）
 */
void ui_draw1_line(ui_canvas1_t *c, double x0, double y0, double x1, double y1,
                   double width, int black);

/**
 * @brief 轴对齐圆角矩形填充（外接框 x..x+w, y..y+h，圆角半径 r）
 */
void ui_draw1_round_rect(ui_canvas1_t *c, double x, double y, double w, double h,
                         double r, int black);

/**
 * @brief 多边形填充（奇偶规则），pts 为 x0,y0,x1,y1,... 共 n 个顶点（连续坐标）
 */
void ui_draw1_polygon(ui_canvas1_t *c, const double *pts, int n, int black);

/**
 * @brief 在画布上画一行 1bpp 点阵文字
 *
 * @param x        对齐锚点：align 0 左对齐 / 1 居中 / 2 右对齐（按笔进宽度）
 * @param baseline 基线 y（像素行坐标，同 PIL anchor="ls"）
 */
void ui_draw1_text(ui_canvas1_t *c, const ui_ink_font_t *f, const char *utf8,
                   int x, int baseline, int align, int black);

/**
 * @brief 以 (cx, cy) 为视觉中心画一行文字（水平按步进中心，垂直按字形墨迹中心）
 */
void ui_draw1_text_mid(ui_canvas1_t *c, const ui_ink_font_t *f, const char *utf8,
                       double cx, double cy, int black);

#ifdef __cplusplus
}
#endif

#endif /* __UI_DRAW1_H__ */
