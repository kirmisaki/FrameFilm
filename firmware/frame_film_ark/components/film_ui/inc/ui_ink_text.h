#ifndef __UI_INK_TEXT_H__
#define __UI_INK_TEXT_H__

/*********************************************************************
 * 1bpp 点阵文字（休眠卡烘焙文字 + 时钟页黄卡海报）
 *
 * 由 tools/ark-font/gen_ink_text.py 生成；纯 C、不依赖 LVGL / IDF，
 * 供 ui_bg.c（8bpp 彩底）与 ui_draw1.c（1bpp 画布）把文字直接画进位图。
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>

#include "ui_draw8.h"

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * TYPEDEFS
 */
typedef struct
{
    uint32_t cp;        /* Unicode 码点 */
    uint8_t w;          /* 位图宽（px） */
    uint8_t h;          /* 位图高（px） */
    int8_t ofs_x;       /* 位图左边相对笔位置（px） */
    int8_t ofs_y;       /* 位图顶边相对基线（px，负值在上） */
    uint8_t adv;        /* 步进宽（px） */
    uint16_t bmp_ofs;   /* 在位图池内的字节偏移 */
} ui_ink_glyph_t;

typedef struct
{
    const ui_ink_glyph_t *glyphs;
    uint16_t num;
    const uint8_t *pool;
} ui_ink_font_t;

extern const ui_ink_font_t ui_ink_f_wanan;   /* 65px 晚安（白字） */
extern const ui_ink_font_t ui_ink_f_dazuo;   /* 28px 打烊（黑墨） */
extern const ui_ink_font_t ui_ink_f_date;    /* 22px 日期 / 星期 */
extern const ui_ink_font_t ui_ink_f_z30;     /* 30px z */
extern const ui_ink_font_t ui_ink_f_z40;     /* 40px z */
extern const ui_ink_font_t ui_ink_f_z50;     /* 50px z */
/* 时钟页黄卡海报（ui_draw1 点位图画布） */
extern const ui_ink_font_t ui_ink_f_num30;   /* 30px 表盘数字 12/3/6/9 */
extern const ui_ink_font_t ui_ink_f_num22;   /* 22px 表盘数字 / 年份 */
extern const ui_ink_font_t ui_ink_f_time34;  /* 34px 数字时间 */
extern const ui_ink_font_t ui_ink_f_date66;  /* 66px 大日期 MM.DD */
extern const ui_ink_font_t ui_ink_f_wk80;    /* 80px 大星期（中文） / 短星期（英文） */
extern const ui_ink_font_t ui_ink_f_wk12;    /* 12px 星期全名（英文） */
extern const ui_ink_font_t ui_ink_f_note16;  /* 16px 底部脚注（中英） */

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/* 文本总宽（px，UTF-8） */
int ui_ink_text_width(const ui_ink_font_t *f, const char *utf8);

/**
 * @brief 在画布上画一行文字（不旋转）
 *
 * @param x        对齐锚点：align 0 左对齐 / 1 居中 / 2 右对齐
 * @param baseline 基线 y（同 PIL 的 anchor="ls"）
 */
void ui_ink_text_draw(ui_canvas_t *c, const ui_ink_font_t *f, const char *utf8,
                      int x, int baseline, int align, uint8_t color);

/**
 * @brief 绕 (pivot_x, pivot_y) 旋转 angle_deg 度画一行文字（屏幕坐标 y 向下，正值顺时针）
 */
void ui_ink_text_draw_rot(ui_canvas_t *c, const ui_ink_font_t *f, const char *utf8,
                          int x, int baseline, int align,
                          int pivot_x, int pivot_y, double angle_deg, uint8_t color);

#ifdef __cplusplus
}
#endif

#endif /* __UI_INK_TEXT_H__ */
