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
 * FileName : /film_ui/src/ui_ink_text.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/20
 * Description: 1bpp 点阵文字绘制（直绘 / 绕点旋转），供彩底层烘焙静态文案
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <math.h>
#include <stddef.h>

#include "ui_ink_text.h"

/*********************************************************************
 * MACROS
 */
#define INK_PI      (3.14159265358979323846)

/*********************************************************************
 * TYPEDEFS
 */
typedef struct
{
    uint32_t cp;
    int pen_x;
} ink_pen_t;

/*********************************************************************
 * LOCAL FUNCTIONS
 */

/* UTF-8 解码并推进指针；非法字节当作 ASCII 单字节跳过 */
static uint32_t ink_utf8_next(const char **pp)
{
    const uint8_t *p = (const uint8_t *)(*pp);
    uint32_t cp;
    int extra;

    if (p[0] < 0x80u)
    {
        *pp += 1;
        return p[0];
    }
    if ((p[0] & 0xE0u) == 0xC0u)
    {
        cp = (uint32_t)(p[0] & 0x1Fu);
        extra = 1;
    }
    else if ((p[0] & 0xF0u) == 0xE0u)
    {
        cp = (uint32_t)(p[0] & 0x0Fu);
        extra = 2;
    }
    else if ((p[0] & 0xF8u) == 0xF0u)
    {
        cp = (uint32_t)(p[0] & 0x07u);
        extra = 3;
    }
    else
    {
        *pp += 1;
        return 0xFFFDu;
    }
    for (int i = 1; i <= extra; i++)
    {
        if ((p[i] & 0xC0u) != 0x80u)
        {
            *pp += 1;
            return 0xFFFDu;
        }
        cp = (cp << 6) | (uint32_t)(p[i] & 0x3Fu);
    }
    *pp += 1 + extra;
    return cp;
}

static const ui_ink_glyph_t *ink_find_glyph(const ui_ink_font_t *f, uint32_t cp)
{
    if (f == NULL)
    {
        return NULL;
    }
    for (uint16_t i = 0; i < f->num; i++)
    {
        if (f->glyphs[i].cp == cp)
        {
            return &f->glyphs[i];
        }
    }
    return NULL;
}

static int ink_glyph_bit(const ui_ink_font_t *f, const ui_ink_glyph_t *g, int gx, int gy)
{
    uint32_t idx = (uint32_t)gy * (uint32_t)g->w + (uint32_t)gx;
    uint8_t b = f->pool[g->bmp_ofs + (idx >> 3)];

    return (b >> (7u - (idx & 7u))) & 1u;
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

int ui_ink_text_width(const ui_ink_font_t *f, const char *utf8)
{
    int w = 0;

    if (f == NULL || utf8 == NULL)
    {
        return 0;
    }
    while (*utf8 != '\0')
    {
        uint32_t cp = ink_utf8_next(&utf8);
        const ui_ink_glyph_t *g = ink_find_glyph(f, cp);

        if (g != NULL)
        {
            w += (int)g->adv;
        }
    }
    return w;
}

void ui_ink_text_draw(ui_canvas_t *c, const ui_ink_font_t *f, const char *utf8,
                      int x, int baseline, int align, uint8_t color)
{
    int pen;

    if (c == NULL || c->px == NULL || f == NULL || utf8 == NULL)
    {
        return;
    }
    int total = ui_ink_text_width(f, utf8);
    if (align == 1)
    {
        pen = x - total / 2;
    }
    else if (align == 2)
    {
        pen = x - total;
    }
    else
    {
        pen = x;
    }

    while (*utf8 != '\0')
    {
        uint32_t cp = ink_utf8_next(&utf8);
        const ui_ink_glyph_t *g = ink_find_glyph(f, cp);

        if (g == NULL)
        {
            continue;
        }
        int ox = pen + (int)g->ofs_x;
        int oy = baseline + (int)g->ofs_y;
        for (int gy = 0; gy < (int)g->h; gy++)
        {
            int py = oy + gy;
            if ((py < 0) || (py >= c->h))
            {
                continue;
            }
            for (int gx = 0; gx < (int)g->w; gx++)
            {
                int px = ox + gx;
                if ((px < 0) || (px >= c->w))
                {
                    continue;
                }
                if (ink_glyph_bit(f, g, gx, gy))
                {
                    c->px[(size_t)py * (size_t)c->w + (size_t)px] = color;
                }
            }
        }
        pen += (int)g->adv;
    }
}

void ui_ink_text_draw_rot(ui_canvas_t *c, const ui_ink_font_t *f, const char *utf8,
                          int x, int baseline, int align,
                          int pivot_x, int pivot_y, double angle_deg, uint8_t color)
{
    int pen;
    double rad = angle_deg * INK_PI / 180.0;
    double cs = cos(rad);
    double sn = sin(rad);

    if (c == NULL || c->px == NULL || f == NULL || utf8 == NULL)
    {
        return;
    }
    int total = ui_ink_text_width(f, utf8);
    if (align == 1)
    {
        pen = x - total / 2;
    }
    else if (align == 2)
    {
        pen = x - total;
    }
    else
    {
        pen = x;
    }

    if (fabs(angle_deg) < 0.01)
    {
        ui_ink_text_draw(c, f, utf8, x, baseline, align, color);
        return;
    }

    while (*utf8 != '\0')
    {
        uint32_t cp = ink_utf8_next(&utf8);
        const ui_ink_glyph_t *g = ink_find_glyph(f, cp);

        if (g == NULL)
        {
            continue;
        }
        /* 字形左上角在局部（未旋转）坐标中的位置 */
        int ox = pen + (int)g->ofs_x;
        int oy = baseline + (int)g->ofs_y;
        double gw = (double)g->w;
        double gh = (double)g->h;
        double lx0 = (double)ox - (double)pivot_x;
        double ly0 = (double)oy - (double)pivot_y;
        double lx1 = lx0 + gw;
        double ly1 = ly0 + gh;

        /* 正向：局部 → 屏幕（y 向下，正值顺时针） */
        double corners_x[4], corners_y[4];
        const double ux[4] = { lx0, lx1, lx1, lx0 };
        const double uy[4] = { ly0, ly0, ly1, ly1 };
        double minx = 1e9, maxx = -1e9, miny = 1e9, maxy = -1e9;
        for (int i = 0; i < 4; i++)
        {
            corners_x[i] = (double)pivot_x + ux[i] * cs - uy[i] * sn;
            corners_y[i] = (double)pivot_y + ux[i] * sn + uy[i] * cs;
            if (corners_x[i] < minx) minx = corners_x[i];
            if (corners_x[i] > maxx) maxx = corners_x[i];
            if (corners_y[i] < miny) miny = corners_y[i];
            if (corners_y[i] > maxy) maxy = corners_y[i];
        }
        int bx0 = (int)floor(minx) - 1;
        int bx1 = (int)ceil(maxx) + 1;
        int by0 = (int)floor(miny) - 1;
        int by1 = (int)ceil(maxy) + 1;
        if (bx0 < 0) bx0 = 0;
        if (by0 < 0) by0 = 0;
        if (bx1 >= c->w) bx1 = c->w - 1;
        if (by1 >= c->h) by1 = c->h - 1;

        for (int py = by0; py <= by1; py++)
        {
            /* 目的像素中心 (px+0.5, py+0.5) 逆变换回局部坐标 */
            double dy = ((double)py + 0.5) - (double)pivot_y;
            for (int px = bx0; px <= bx1; px++)
            {
                double dx = ((double)px + 0.5) - (double)pivot_x;
                double u = dx * cs + dy * sn;
                double v = -dx * sn + dy * cs;
                /* 局部坐标 → 字形像素 */
                int ix = (int)floor((double)pivot_x + u - (double)ox);
                int iy = (int)floor((double)pivot_y + v - (double)oy);
                if ((ix >= 0) && (iy >= 0) && (ix < (int)g->w) && (iy < (int)g->h))
                {
                    if (ink_glyph_bit(f, g, ix, iy))
                    {
                        c->px[(size_t)py * (size_t)c->w + (size_t)px] = color;
                    }
                }
            }
        }
        pen += (int)g->adv;
    }
}
