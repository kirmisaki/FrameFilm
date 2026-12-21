/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (c) 2026 kiritro
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 *
 * FileName : /film_ui/src/ui_bg.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/20
 * Description: 彩底层生成：主菜单通行证彩底 / 休眠卡彩底（纯色实色，无网点）
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <math.h>
#include <stddef.h>
#include <stdio.h>

#include "ui_draw8.h"
#include "ui_ink_text.h"
#include "ui_bg.h"
#include "ui_boot_bear.h"

/*********************************************************************
 * MACROS
 */
#define BG_PI           (3.14159265358979323846)
#define BG_SLEEP_PIVOT_X (240)
#define BG_SLEEP_PIVOT_Y (170)
#define BG_SLEEP_ANGLE   (-7.0)     /* 屏幕坐标 y 向下：负值 = 逆时针（与原型 rotate(-7) 一致） */
/* 面板物理 8bpp 帧尺寸（与 ui_conf.h 的 UI_MONO_W/H 一致；本文件不依赖 IDF） */
#define BG_NATIVE_W     (720)
#define BG_NATIVE_H     (480)

/*********************************************************************
 * TYPEDEFS
 */
/* 绕 (px,py) 的旋转上下文（局部 → 屏幕，y 向下、正值顺时针） */
typedef struct
{
    double px;
    double py;
    double cs;
    double sn;
} bg_rot_t;

/*********************************************************************
 * LOCAL FUNCTIONS
 */

static void bg_rot_init(bg_rot_t *r, double px, double py, double angle_deg)
{
    double rad = angle_deg * BG_PI / 180.0;

    r->px = px;
    r->py = py;
    r->cs = cos(rad);
    r->sn = sin(rad);
}

static void bg_rot_pt(const bg_rot_t *r, double x, double y, double *ox, double *oy)
{
    double u = x - r->px;
    double v = y - r->py;

    *ox = r->px + u * r->cs - v * r->sn;
    *oy = r->py + u * r->sn + v * r->cs;
}

/* 旋转圆角矩形（局部 x..x+w, y..y+h，圆心 r） */
static void bg_rot_rrect(ui_canvas_t *c, const bg_rot_t *r, double x, double y,
                         int w, int h, int rad, uint8_t color)
{
    double cx, cy;

    bg_rot_pt(r, x + (double)w * 0.5, y + (double)h * 0.5, &cx, &cy);
    ui_draw8_round_rect_rot(c, (int)lround(cx), (int)lround(cy), w, h, rad,
                            BG_SLEEP_ANGLE, color);
}

/* 旋转圆角矩形描边（向外扩 t，使墨线落在填充外沿） */
static void bg_rot_rrect_ring(ui_canvas_t *c, const bg_rot_t *r, double x, double y,
                              int w, int h, int rad, int t, uint8_t color)
{
    double cx, cy;

    bg_rot_pt(r, x + (double)w * 0.5, y + (double)h * 0.5, &cx, &cy);
    ui_draw8_round_rect_rot_ring(c, (int)lround(cx), (int)lround(cy), w + 2 * t, h + 2 * t,
                                 rad + t, BG_SLEEP_ANGLE, t, color);
}

static void bg_rot_circle_ring(ui_canvas_t *c, const bg_rot_t *r, double x, double y,
                               int radius, int t, uint8_t color)
{
    double cx, cy;

    bg_rot_pt(r, x, y, &cx, &cy);
    ui_draw8_circle_ring(c, (int)lround(cx), (int)lround(cy), radius, t, color);
}

static void bg_rot_line(ui_canvas_t *c, const bg_rot_t *r, double x0, double y0,
                        double x1, double y1, int width, uint8_t color)
{
    double sx0, sy0, sx1, sy1;

    bg_rot_pt(r, x0, y0, &sx0, &sy0);
    bg_rot_pt(r, x1, y1, &sx1, &sy1);
    ui_draw8_line(c, (int)lround(sx0), (int)lround(sy0), (int)lround(sx1), (int)lround(sy1),
                  width, color);
}

/* 二次贝塞尔曲线（圆头粗线折线逼近），局部坐标 */
static void bg_rot_quad(ui_canvas_t *c, const bg_rot_t *r,
                        double x0, double y0, double cx, double cy, double x1, double y1,
                        int width, uint8_t color)
{
    enum { BG_QUAD_STEPS = 14 };
    double prev_x = x0;
    double prev_y = y0;

    for (int i = 1; i <= BG_QUAD_STEPS; i++)
    {
        double t = (double)i / (double)BG_QUAD_STEPS;
        double m = 1.0 - t;
        double nx = m * m * x0 + 2.0 * m * t * cx + t * t * x1;
        double ny = m * m * y0 + 2.0 * m * t * cy + t * t * y1;

        bg_rot_line(c, r, prev_x, prev_y, nx, ny, width, color);
        prev_x = nx;
        prev_y = ny;
    }
}

/* 不旋转版本（主菜单 / 月亮） */
static void bg_quad(ui_canvas_t *c, double x0, double y0, double cx, double cy,
                    double x1, double y1, int width, uint8_t color)
{
    enum { BG_QUAD_STEPS = 14 };
    double prev_x = x0;
    double prev_y = y0;

    for (int i = 1; i <= BG_QUAD_STEPS; i++)
    {
        double t = (double)i / (double)BG_QUAD_STEPS;
        double m = 1.0 - t;
        double nx = m * m * x0 + 2.0 * m * t * cx + t * t * x1;
        double ny = m * m * y0 + 2.0 * m * t * cy + t * t * y1;

        ui_draw8_line(c, (int)lround(prev_x), (int)lround(prev_y),
                      (int)lround(nx), (int)lround(ny), width, color);
        prev_x = nx;
        prev_y = ny;
    }
}

/* 主菜单四角装饰 */
static void bg_menu_decor(ui_canvas_t *c)
{
    /* 原型星形（10 点），画在右下角 */
    static const int star[] = {
        444, 688, 449, 699, 461, 700, 452, 708, 455, 720,
        444, 714, 433, 720, 436, 708, 427, 700, 439, 699,
    };

    /* 左上藕粉圆、右上灰绿圆 */
    ui_draw8_circle(c, 28, 30, 13, UI_COL_ROSE);
    ui_draw8_circle(c, 456, 34, 9, UI_COL_SAGE);
    /* 右中芥末黄星、左下藕粉圆 */
    ui_draw8_polygon(c, star, 10, UI_COL_GOLD);
    ui_draw8_circle(c, 22, 700, 10, UI_COL_ROSE);
    /* 左中 / 右中藕粉十字 */
    ui_draw8_line(c, 24, 250, 24, 272, 5, UI_COL_ROSE);
    ui_draw8_line(c, 13, 261, 35, 261, 5, UI_COL_ROSE);
    ui_draw8_line(c, 462, 300, 462, 318, 5, UI_COL_ROSE);
    ui_draw8_line(c, 453, 309, 471, 309, 5, UI_COL_ROSE);
}

/* 休眠卡底部日期文案 */
static void bg_sleep_format_date(char *buf, size_t len, uint8_t month, uint8_t day,
                                 uint8_t weekday, uint8_t english)
{
    static const char *const wd_cn[7] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };
    static const char *const wd_en[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
    static const char *const mon_en[12] = {
        "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
        "JUL", "AUG", "SEP", "OCT", "NOV", "DEC",
    };

    if (month < 1u || month > 12u)
    {
        month = 1u;
    }
    if (day < 1u || day > 31u)
    {
        day = 1u;
    }
    if (weekday > 6u)
    {
        weekday = 0u;
    }
    if (english)
    {
        snprintf(buf, len, "%s %02u %s", mon_en[month - 1u], (unsigned)day, wd_en[weekday]);
    }
    else
    {
        snprintf(buf, len, "%02u.%02u %s", (unsigned)month, (unsigned)day, wd_cn[weekday]);
    }
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

void ui_bg_menu(uint8_t *frame)
{
    ui_canvas_t c = { frame, UI_THEME_W, UI_THEME_H };

    if (frame == NULL)
    {
        return;
    }

    /* 纸板底 */
    ui_draw8_clear(&c, UI_COL_BOARD);
    bg_menu_decor(&c);

    /* 藕粉挂绳两段（圆头，斜拉到顶部挂孔） */
    ui_draw8_line(&c, 186, 0, 214, 52, 16, UI_COL_ROSE);
    ui_draw8_line(&c, 294, 0, 266, 52, 16, UI_COL_ROSE);

    /* 白卡套 + 顶部挂孔扣（暖灰扣 + 白孔） */
    ui_draw8_round_rect(&c, 13, 65, 454, 614, 43, UI_COL_PAPER);
    ui_draw8_round_rect(&c, 193, 45, 46, 30, 11, UI_COL_BOARD);
    ui_draw8_circle(&c, 216, 62, 7, UI_COL_PAPER);

    /* 黄卡：mono 活区（所有动态内容只能落在这里面） */
    ui_draw8_round_rect(&c, 24, 76, 432, 588, 30, UI_COL_CARD);
}

void ui_bg_sleep(uint8_t *frame, uint8_t month, uint8_t day, uint8_t weekday, uint8_t english)
{
    ui_canvas_t c = { frame, UI_THEME_W, UI_THEME_H };
    bg_rot_t rot;
    char date[24];

    if (frame == NULL)
    {
        return;
    }

    ui_draw8_clear(&c, UI_COL_NIGHT);

    /* 星星 */
    ui_draw8_circle(&c, 58, 70, 4, UI_COL_PAPER);
    ui_draw8_circle(&c, 120, 40, 3, UI_COL_PAPER);
    ui_draw8_circle(&c, 186, 96, 4, UI_COL_PAPER);
    ui_draw8_circle(&c, 268, 54, 3, UI_COL_PAPER);
    ui_draw8_circle(&c, 330, 150, 4, UI_COL_PAPER);
    ui_draw8_circle(&c, 52, 212, 3, UI_COL_PAPER);
    ui_draw8_circle(&c, 440, 210, 4, UI_COL_PAPER);
    ui_draw8_circle(&c, 418, 268, 3, UI_COL_PAPER);
    ui_draw8_circle(&c, 96, 150, 3, UI_COL_PAPER);

    /* 月亮：白圆 + 夜紫圆抠出月牙 */
    ui_draw8_circle(&c, 368, 110, 58, UI_COL_PAPER);
    ui_draw8_circle(&c, 396, 92, 52, UI_COL_NIGHT);

    /* 藕粉挂绳 */
    ui_draw8_line(&c, 196, 0, 232, 146, 14, UI_COL_ROSE);
    ui_draw8_line(&c, 284, 0, 248, 146, 14, UI_COL_ROSE);

    /* ---- 逆时针 7° 的卡片组（扣 + 黄卡 + 红章圈 + 静态墨迹） ---- */
    bg_rot_init(&rot, BG_SLEEP_PIVOT_X, BG_SLEEP_PIVOT_Y, BG_SLEEP_ANGLE);

    /* 挂孔扣（暖灰） */
    bg_rot_rrect(&c, &rot, 216, 140, 48, 28, 10, UI_COL_BOARD);
    /* 黄卡 */
    bg_rot_rrect(&c, &rot, 78, 162, 324, 400, 34, UI_COL_CARD);
    /* 印章红双圈 */
    bg_rot_circle_ring(&c, &rot, 330, 474, 46, 4, UI_COL_RED);
    bg_rot_circle_ring(&c, &rot, 330, 474, 37, 2, UI_COL_RED);

    /* 墨迹：扣描边、卡描边 */
    bg_rot_rrect_ring(&c, &rot, 216, 140, 48, 28, 10, 3, UI_COL_INK);
    bg_rot_rrect_ring(&c, &rot, 78, 162, 324, 400, 34, 4, UI_COL_INK);

    /* 闭眼（两道向下弯的弧） */
    bg_rot_quad(&c, &rot, 150, 300, 168, 316, 186, 300, 7, UI_COL_INK);
    bg_rot_quad(&c, &rot, 254, 300, 272, 316, 290, 300, 7, UI_COL_INK);
    /* 嘴 */
    bg_rot_quad(&c, &rot, 196, 330, 220, 350, 244, 330, 7, UI_COL_INK);
    /* 腮红斜线 */
    bg_rot_line(&c, &rot, 136, 330, 150, 321, 4, UI_COL_INK);
    bg_rot_line(&c, &rot, 136, 344, 150, 335, 4, UI_COL_INK);
    bg_rot_line(&c, &rot, 330, 330, 344, 321, 4, UI_COL_INK);
    bg_rot_line(&c, &rot, 330, 344, 344, 335, 4, UI_COL_INK);

    /* zzz 三连 */
    ui_ink_text_draw_rot(&c, &ui_ink_f_z30, "z", 286, 238, 0,
                         BG_SLEEP_PIVOT_X, BG_SLEEP_PIVOT_Y, BG_SLEEP_ANGLE, UI_COL_INK);
    ui_ink_text_draw_rot(&c, &ui_ink_f_z40, "z", 316, 212, 0,
                         BG_SLEEP_PIVOT_X, BG_SLEEP_PIVOT_Y, BG_SLEEP_ANGLE, UI_COL_INK);
    ui_ink_text_draw_rot(&c, &ui_ink_f_z50, "z", 352, 182, 0,
                         BG_SLEEP_PIVOT_X, BG_SLEEP_PIVOT_Y, BG_SLEEP_ANGLE, UI_COL_INK);

    /* "打烊"（墨字压在黄卡内） */
    ui_ink_text_draw_rot(&c, &ui_ink_f_dazuo, "打烊", 330, 485, 1,
                         BG_SLEEP_PIVOT_X, BG_SLEEP_PIVOT_Y, BG_SLEEP_ANGLE, UI_COL_INK);

    /* 月亮下的小弯（不旋转的墨迹） */
    bg_quad(&c, 318, 118, 327, 127, 336, 118, 4, UI_COL_INK);

    /* ---- 底部静态白字：晚安 + 日期（直接烘进彩底） ---- */
    ui_ink_text_draw(&c, &ui_ink_f_wanan, "晚安", 44, 668, 0, UI_COL_PAPER);

    bg_sleep_format_date(date, sizeof(date), month, day, weekday, english);
    ui_ink_text_draw(&c, &ui_ink_f_date, date, 436, 660, 2, UI_COL_PAPER);
}

void ui_bg_boot(uint8_t *frame)
{
    ui_canvas_t c = { frame, UI_THEME_W, UI_THEME_H };
    /* 与主菜单同款的四角装饰星（10 点，右下） */
    static const int star[] = {
        444, 688, 449, 699, 461, 700, 452, 708, 455, 720,
        444, 714, 433, 720, 436, 708, 427, 700, 439, 699,
    };

    if (frame == NULL)
    {
        return;
    }

    /* 灰绿底：与主菜单纸板灰(19)、休眠夜紫(29) 区分开 */
    ui_draw8_clear(&c, UI_COL_SAGE);
    /* 四角装饰 */
    ui_draw8_circle(&c, 28, 30, 13, UI_COL_ROSE);
    ui_draw8_circle(&c, 456, 34, 9, UI_COL_PAPER);
    ui_draw8_polygon(&c, star, 10, UI_COL_GOLD);
    ui_draw8_circle(&c, 22, 700, 10, UI_COL_PAPER);
    ui_draw8_line(&c, 24, 250, 24, 272, 5, UI_COL_ROSE);
    ui_draw8_line(&c, 13, 261, 35, 261, 5, UI_COL_ROSE);
    ui_draw8_line(&c, 462, 300, 462, 318, 5, UI_COL_ROSE);
    ui_draw8_line(&c, 453, 309, 471, 309, 5, UI_COL_ROSE);

    /* 藕粉挂绳两段（圆头，斜拉到顶部挂孔） */
    ui_draw8_line(&c, 186, 0, 214, 52, 16, UI_COL_ROSE);
    ui_draw8_line(&c, 294, 0, 266, 52, 16, UI_COL_ROSE);

    /* 白卡套 + 黑描边（烘进彩底，卡外不放 I1 墨迹） */
    ui_draw8_round_rect(&c, 13, 65, 454, 614, 43, UI_COL_PAPER);
    ui_draw8_round_rect_ring(&c, 13, 65, 454, 614, 43, 3, UI_COL_INK);
    /* 挂孔扣 + 白孔 */
    ui_draw8_round_rect(&c, 193, 45, 46, 30, 11, UI_COL_BOARD);
    ui_draw8_round_rect_ring(&c, 193, 45, 46, 30, 11, 3, UI_COL_INK);
    ui_draw8_circle(&c, 216, 62, 7, UI_COL_PAPER);
    ui_draw8_circle_ring(&c, 216, 62, 7, 2, UI_COL_INK);

    /* 黄卡（mono 活区）：开机页全部动态内容都在卡内 */
    ui_draw8_round_rect(&c, 24, 76, 432, 588, 30, UI_COL_CARD);
    ui_draw8_round_rect_ring(&c, 24, 76, 432, 588, 30, 3, UI_COL_INK);

    /* 吉祥物头像（120x120）直接烘进彩底：与黄卡同帧 ColorFast 刷出，不占 I1/mono 层 */
    ui_boot_bear_paint(&c, UI_BOOT_BEAR_INSET_X, UI_BOOT_BEAR_INSET_Y);
}

void ui_bg_compose_native(const uint8_t *i1, const uint8_t *bg_src, uint8_t *out)
{
    if (i1 == NULL || bg_src == NULL || out == NULL)
    {
        return;
    }

    for (int dy = 0; dy < BG_NATIVE_H; dy++)
    {
        uint8_t *row = out + (size_t)dy * (size_t)BG_NATIVE_W;
        const int sx = dy;                              /* 逻辑 x = 物理行 dy */
        for (int dx = 0; dx < BG_NATIVE_W; dx++)
        {
            const int sy = UI_THEME_H - 1 - dx;          /* 逻辑 y = 719 - 物理列 dx */
            const uint32_t idx = (uint32_t)sy * (uint32_t)UI_THEME_W + (uint32_t)sx;
            const int black = ((i1[idx >> 3] >> (7u - (idx & 7u))) & 1u) == 0u;

            row[dx] = black ? UI_COL_INK : bg_src[idx];
        }
    }
}
