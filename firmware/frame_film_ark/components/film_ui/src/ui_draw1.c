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
 * FileName : /film_ui/src/ui_draw1.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/26
 * Description: 1bpp 位图画布基础图元（I1 墨迹层）：矩形/圆/环/粗线/圆角矩形/多边形/点阵字
 *              纯 C、无抗锯齿、无 IDF/LVGL 依赖，供 Ink 时钟页黄卡海报使用
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "ui_draw1.h"

/*********************************************************************
 * MACROS
 */
#define D1_MAX(a, b)    (((a) > (b)) ? (a) : (b))
#define D1_MIN(a, b)    (((a) < (b)) ? (a) : (b))

/*********************************************************************
 * LOCAL FUNCTIONS
 */

static int d1_valid(const ui_canvas1_t *c)
{
    return (c != NULL) && (c->bits != NULL) && (c->w > 0) && (c->h > 0)
           && (c->stride >= ((c->w + 7) / 8));
}

/* 单像素写（超出画布直接忽略） */
static inline void d1_pixel(ui_canvas1_t *c, int x, int y, int black)
{
    uint8_t *p;
    uint8_t mask;

    if ((x < 0) || (x >= c->w) || (y < 0) || (y >= c->h))
    {
        return;
    }
    p = &c->bits[(size_t)y * (size_t)c->stride + (size_t)(x >> 3)];
    mask = (uint8_t)(0x80u >> (x & 7));
    if (black)
    {
        *p &= (uint8_t)~mask;
    }
    else
    {
        *p |= mask;
    }
}

/* 水平 span（含端点 x0..x1，按字节批量改位） */
static void d1_span(ui_canvas1_t *c, int y, int x0, int x1, int black)
{
    uint8_t *row;
    int b0, b1;
    uint8_t m0, m1;

    if ((y < 0) || (y >= c->h))
    {
        return;
    }
    if (x0 < 0)
    {
        x0 = 0;
    }
    if (x1 >= c->w)
    {
        x1 = c->w - 1;
    }
    if (x0 > x1)
    {
        return;
    }
    row = c->bits + (size_t)y * (size_t)c->stride;
    b0 = x0 >> 3;
    b1 = x1 >> 3;
    m0 = (uint8_t)(0xFFu >> (x0 & 7));
    m1 = (uint8_t)(0xFFu << (7 - (x1 & 7)));

    if (b0 == b1)
    {
        uint8_t m = (uint8_t)(m0 & m1);

        if (black)
        {
            row[b0] &= (uint8_t)~m;
        }
        else
        {
            row[b0] |= m;
        }
        return;
    }
    if (black)
    {
        row[b0] &= (uint8_t)~m0;
        for (int b = b0 + 1; b < b1; b++)
        {
            row[b] = 0x00u;
        }
        row[b1] &= (uint8_t)~m1;
    }
    else
    {
        row[b0] |= m0;
        for (int b = b0 + 1; b < b1; b++)
        {
            row[b] = 0xFFu;
        }
        row[b1] |= m1;
    }
}

/* UTF-8 解码并推进指针；非法字节当作 ASCII 单字节跳过（与 ui_ink_text 一致） */
static uint32_t d1_utf8_next(const char **pp)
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

static const ui_ink_glyph_t *d1_find_glyph(const ui_ink_font_t *f, uint32_t cp)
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

static int d1_glyph_bit(const ui_ink_font_t *f, const ui_ink_glyph_t *g, int gx, int gy)
{
    uint32_t idx = (uint32_t)gy * (uint32_t)g->w + (uint32_t)gx;
    uint8_t b = f->pool[g->bmp_ofs + (idx >> 3)];

    return (b >> (7u - (idx & 7u))) & 1u;
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

void ui_draw1_clear(ui_canvas1_t *c, int black)
{
    if (!d1_valid(c))
    {
        return;
    }
    memset(c->bits, black ? 0x00 : 0xFF, (size_t)c->stride * (size_t)c->h);
}

void ui_draw1_rect(ui_canvas1_t *c, double x, double y, double w, double h, int black)
{
    if (!d1_valid(c) || (w <= 0.0) || (h <= 0.0))
    {
        return;
    }
    int y0 = (int)ceil(y - 0.5);
    int y1 = (int)floor(y + h - 0.5);
    int x0 = (int)ceil(x - 0.5);
    int x1 = (int)floor(x + w - 0.5);

    for (int yy = y0; yy <= y1; yy++)
    {
        d1_span(c, yy, x0, x1, black);
    }
}

void ui_draw1_circle(ui_canvas1_t *c, double cx, double cy, double r, int black)
{
    if (!d1_valid(c) || (r <= 0.0))
    {
        return;
    }
    double r2 = r * r;
    int y0 = (int)ceil(cy - r - 0.5);
    int y1 = (int)floor(cy + r - 0.5);

    for (int y = y0; y <= y1; y++)
    {
        double dy = ((double)y + 0.5) - cy;
        double rem = r2 - dy * dy;

        if (rem < 0.0)
        {
            continue;
        }
        double dx = sqrt(rem);
        int x0 = (int)ceil(cx - dx - 0.5);
        int x1 = (int)floor(cx + dx - 0.5);

        d1_span(c, y, x0, x1, black);
    }
}

void ui_draw1_circle_ring(ui_canvas1_t *c, double cx, double cy, double r, double t,
                          int black)
{
    if (!d1_valid(c) || (r <= 0.0) || (t <= 0.0))
    {
        return;
    }
    if (t >= r)
    {
        ui_draw1_circle(c, cx, cy, r, black);
        return;
    }
    double ro2 = r * r;
    double ri = r - t;
    double ri2 = ri * ri;
    int y0 = (int)ceil(cy - r - 0.5);
    int y1 = (int)floor(cy + r - 0.5);

    for (int y = y0; y <= y1; y++)
    {
        double dy = ((double)y + 0.5) - cy;
        double dy2 = dy * dy;
        double rem_o = ro2 - dy2;

        if (rem_o < 0.0)
        {
            continue;
        }
        double dxo = sqrt(rem_o);
        int xo0 = (int)ceil(cx - dxo - 0.5);
        int xo1 = (int)floor(cx + dxo - 0.5);
        double rem_i = ri2 - dy2;

        if (rem_i < 0.0)
        {
            /* 该行完全在内圆之外：整段都是环 */
            d1_span(c, y, xo0, xo1, black);
            continue;
        }
        double dxi = sqrt(rem_i);
        int xi0 = (int)ceil(cx - dxi - 0.5);
        int xi1 = (int)floor(cx + dxi - 0.5);

        /* 行 = 外段 [xo0, xi0-1] + 内圆外 [xi1+1, xo1]（内圆内不画） */
        d1_span(c, y, xo0, xi0 - 1, black);
        d1_span(c, y, xi1 + 1, xo1, black);
    }
}

void ui_draw1_line(ui_canvas1_t *c, double x0, double y0, double x1, double y1,
                   double width, int black)
{
    if (!d1_valid(c) || (width <= 0.0))
    {
        return;
    }
    double half = width * 0.5;
    double half2 = half * half;
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len2 = dx * dx + dy * dy;

    int minx = (int)ceil(D1_MIN(x0, x1) - half - 0.5);
    int maxx = (int)floor(D1_MAX(x0, x1) + half - 0.5);
    int miny = (int)ceil(D1_MIN(y0, y1) - half - 0.5);
    int maxy = (int)floor(D1_MAX(y0, y1) + half - 0.5);

    minx = D1_MAX(0, minx);
    maxx = D1_MIN(c->w - 1, maxx);
    miny = D1_MAX(0, miny);
    maxy = D1_MIN(c->h - 1, maxy);

    for (int y = miny; y <= maxy; y++)
    {
        double py = ((double)y + 0.5) - y0;
        int run = 0;
        int run_x0 = 0;

        for (int x = minx; x <= maxx + 1; x++)
        {
            int put = 0;

            if (x <= maxx)
            {
                double px = ((double)x + 0.5) - x0;
                double d2;

                if (len2 <= 0.0)
                {
                    d2 = px * px + py * py;
                }
                else
                {
                    double u = (px * dx + py * dy) / len2;

                    if (u < 0.0)
                    {
                        u = 0.0;
                    }
                    else if (u > 1.0)
                    {
                        u = 1.0;
                    }
                    double qx = px - u * dx;
                    double qy = py - u * dy;

                    d2 = qx * qx + qy * qy;
                }
                put = (d2 <= half2);
            }
            if (put)
            {
                if (!run)
                {
                    run = 1;
                    run_x0 = x;
                }
            }
            else if (run)
            {
                d1_span(c, y, run_x0, x - 1, black);
                run = 0;
            }
        }
    }
}

void ui_draw1_round_rect(ui_canvas1_t *c, double x, double y, double w, double h,
                         double r, int black)
{
    if (!d1_valid(c) || (w <= 0.0) || (h <= 0.0))
    {
        return;
    }
    double hw = w * 0.5;
    double hh = h * 0.5;
    double ccx = x + hw;
    double ccy = y + hh;

    if (r < 0.0)
    {
        r = 0.0;
    }
    if (r > hw)
    {
        r = hw;
    }
    if (r > hh)
    {
        r = hh;
    }

    int y0 = (int)ceil(y - 0.5);
    int y1 = (int)floor(y + h - 0.5);
    int x0 = (int)ceil(x - 0.5);
    int x1 = (int)floor(x + w - 0.5);

    y0 = D1_MAX(0, y0);
    y1 = D1_MIN(c->h - 1, y1);
    x0 = D1_MAX(0, x0);
    x1 = D1_MIN(c->w - 1, x1);

    for (int yy = y0; yy <= y1; yy++)
    {
        double py = ((double)yy + 0.5) - ccy;
        double qy = fabs(py) - (hh - r);
        int run = 0;
        int run_x0 = 0;

        for (int xx = x0; xx <= x1 + 1; xx++)
        {
            int inside = 0;

            if (xx <= x1)
            {
                double px = ((double)xx + 0.5) - ccx;
                double ax = fabs(px);
                double ay = fabs(py);

                if ((ax <= hw) && (ay <= hh))
                {
                    double qx = ax - (hw - r);

                    inside = (qx <= 0.0) || (qy <= 0.0)
                             || ((qx * qx + qy * qy) <= (r * r));
                }
            }
            if (inside)
            {
                if (!run)
                {
                    run = 1;
                    run_x0 = xx;
                }
            }
            else if (run)
            {
                d1_span(c, yy, run_x0, xx - 1, black);
                run = 0;
            }
        }
    }
}

void ui_draw1_polygon(ui_canvas1_t *c, const double *pts, int n, int black)
{
    double xs[32];

    if (!d1_valid(c) || (pts == NULL) || (n < 3))
    {
        return;
    }

    double miny = pts[1];
    double maxy = pts[1];

    for (int i = 1; i < n; i++)
    {
        double py = pts[i * 2 + 1];

        if (py < miny)
        {
            miny = py;
        }
        if (py > maxy)
        {
            maxy = py;
        }
    }

    int y0 = D1_MAX(0, (int)ceil(miny - 0.5));
    int y1 = D1_MIN(c->h - 1, (int)floor(maxy - 0.5));

    for (int y = y0; y <= y1; y++)
    {
        double sy = (double)y + 0.5;
        int cnt = 0;

        for (int i = 0; i < n; i++)
        {
            int j = (i + 1) % n;
            double ax = pts[i * 2];
            double ay = pts[i * 2 + 1];
            double bx = pts[j * 2];
            double by = pts[j * 2 + 1];

            /* 半开区间 [ay, by) 避免顶点重复计数 */
            if (((ay <= sy) && (by > sy)) || ((by <= sy) && (ay > sy)))
            {
                double xi = ax + (sy - ay) * (bx - ax) / (by - ay);

                if (cnt < (int)(sizeof(xs) / sizeof(xs[0])))
                {
                    xs[cnt++] = xi;
                }
            }
        }

        /* 插入排序 */
        for (int i = 1; i < cnt; i++)
        {
            double v = xs[i];
            int k = i - 1;

            while ((k >= 0) && (xs[k] > v))
            {
                xs[k + 1] = xs[k];
                k--;
            }
            xs[k + 1] = v;
        }
        for (int i = 0; i + 1 < cnt; i += 2)
        {
            int x0 = (int)ceil(xs[i] - 0.5);
            int x1 = (int)floor(xs[i + 1] - 0.5);

            d1_span(c, y, x0, x1, black);
        }
    }
}

void ui_draw1_text(ui_canvas1_t *c, const ui_ink_font_t *f, const char *utf8,
                   int x, int baseline, int align, int black)
{
    int pen;

    if (!d1_valid(c) || (f == NULL) || (utf8 == NULL))
    {
        return;
    }
    if (align == 1)
    {
        pen = x - ui_ink_text_width(f, utf8) / 2;
    }
    else if (align == 2)
    {
        pen = x - ui_ink_text_width(f, utf8);
    }
    else
    {
        pen = x;
    }

    while (*utf8 != '\0')
    {
        uint32_t cp = d1_utf8_next(&utf8);
        const ui_ink_glyph_t *g = d1_find_glyph(f, cp);

        if (g == NULL)
        {
            continue;
        }
        int ox = pen + (int)g->ofs_x;
        int oy = baseline + (int)g->ofs_y;

        for (int gy = 0; gy < (int)g->h; gy++)
        {
            for (int gx = 0; gx < (int)g->w; gx++)
            {
                if (d1_glyph_bit(f, g, gx, gy))
                {
                    d1_pixel(c, ox + gx, oy + gy, black);
                }
            }
        }
        pen += (int)g->adv;
    }
}

void ui_draw1_text_mid(ui_canvas1_t *c, const ui_ink_font_t *f, const char *utf8,
                       double cx, double cy, int black)
{
    int top = 0;
    int bottom = 0;
    int have = 0;
    const char *p;

    if (!d1_valid(c) || (f == NULL) || (utf8 == NULL))
    {
        return;
    }

    p = utf8;
    while (*p != '\0')
    {
        uint32_t cp = d1_utf8_next(&p);
        const ui_ink_glyph_t *g = d1_find_glyph(f, cp);
        int t, b;

        if (g == NULL)
        {
            continue;
        }
        t = (int)g->ofs_y;
        b = (int)g->ofs_y + (int)g->h;
        if (!have)
        {
            top = t;
            bottom = b;
            have = 1;
        }
        else
        {
            if (t < top)
            {
                top = t;
            }
            if (b > bottom)
            {
                bottom = b;
            }
        }
    }
    if (!have)
    {
        return;
    }

    int total = ui_ink_text_width(f, utf8);
    int pen = (int)lround(cx - (double)total * 0.5);
    int baseline = (int)lround(cy - (double)(top + bottom) * 0.5);

    ui_draw1_text(c, f, utf8, pen, baseline, 0, black);
}
