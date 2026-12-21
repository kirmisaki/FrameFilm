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
 * FileName : /film_ui/src/ui_draw8.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/20
 * Description: 8bpp 索引画布基础图元（纯实色、无抗锯齿、无抖动；无 IDF/LVGL 依赖）
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <math.h>
#include <stddef.h>

#include "ui_draw8.h"

/*********************************************************************
 * MACROS
 */
#define D8_MAX(a, b)    (((a) > (b)) ? (a) : (b))
#define D8_MIN(a, b)    (((a) < (b)) ? (a) : (b))

/*********************************************************************
 * LOCAL FUNCTIONS
 */

/* 画布有效性检查：空缓冲或空尺寸直接跳过 */
static int d8_valid(const ui_canvas_t *c)
{
    return (c != NULL) && (c->px != NULL) && (c->w > 0) && (c->h > 0);
}

/* 水平 span 写入（自动裁剪到画布内，含端点 x0..x1） */
static void d8_span(ui_canvas_t *c, int y, int x0, int x1, uint8_t color)
{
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

    uint8_t *row = c->px + ((size_t)y * (size_t)c->w);
    for (int x = x0; x <= x1; x++)
    {
        row[x] = color;
    }
}

/* 圆角矩形某一行（相对外接框顶部的 rel_y）的填充起止 x（含端点）；无填充返回 0 */
static int d8_rrect_span(int w, int h, int r, int rel_y, int *x0, int *x1)
{
    if ((rel_y < 0) || (rel_y >= h) || (w <= 0) || (h <= 0))
    {
        return 0;
    }
    if (r > (w / 2))
    {
        r = w / 2;
    }
    if (r > (h / 2))
    {
        r = h / 2;
    }
    if (r < 0)
    {
        r = 0;
    }

    int inset = 0;
    if (r > 0)
    {
        int dy = 0;
        if (rel_y < r)
        {
            dy = r - rel_y; /* 角心在 rel_y = r */
        }
        else if (rel_y >= (h - r))
        {
            dy = rel_y - (h - r); /* 角心在 rel_y = h - r - 1 附近 */
        }
        if (dy > 0)
        {
            double d2 = (double)r * (double)r - (double)dy * (double)dy;
            double dx = (d2 > 0.0) ? sqrt(d2) : 0.0;
            /* 角心行/列对齐像素中心：向内取整，保证边界像素落在圆内 */
            inset = r - (int)floor(dx);
        }
    }
    if (inset > (w / 2))
    {
        inset = w / 2;
    }
    *x0 = inset;
    *x1 = w - 1 - inset;
    return (*x0 <= *x1);
}

/* 旋转圆角矩形命中判定（局部坐标：中心原点，x 向右、y 向下） */
static int d8_rrect_rot_hit(double u, double v, double hw, double hh, double r)
{
    double au = fabs(u);
    double av = fabs(v);
    if ((au > hw) || (av > hh))
    {
        return 0;
    }
    double qx = au - (hw - r);
    double qy = av - (hh - r);
    if ((qx <= 0.0) || (qy <= 0.0))
    {
        return 1;
    }
    return ((qx * qx + qy * qy) <= (r * r));
}

/* 旋转圆角矩形逐像素填充/描边公共实现 */
static void d8_rrect_rot_draw(ui_canvas_t *c, int cx, int cy, int w, int h, int r,
                              double angle_deg, int t, uint8_t color, int ring)
{
    if (!d8_valid(c) || (w <= 0) || (h <= 0))
    {
        return;
    }
    double hw = (double)w * 0.5;
    double hh = (double)h * 0.5;
    double rr = (double)r;
    if (rr > hw)
    {
        rr = hw;
    }
    if (rr > hh)
    {
        rr = hh;
    }
    if (rr < 0.0)
    {
        rr = 0.0;
    }
    if (ring && (t <= 0))
    {
        return;
    }
    int ti = ring ? t : 0;
    double ihw = hw - (double)ti;
    double ihh = hh - (double)ti;
    double irr = rr - (double)ti;
    if (irr < 0.0)
    {
        irr = 0.0;
    }
    int has_inner = ring && (ihw > 0.0) && (ihh > 0.0);

    double rad = angle_deg * 3.14159265358979323846 / 180.0;
    double cs = cos(rad);
    double sn = sin(rad);

    /* 外接框（旋转后包围盒，多留 2px 边距） */
    double ex = fabs(cs) * hw + fabs(sn) * hh + 2.0;
    double ey = fabs(sn) * hw + fabs(cs) * hh + 2.0;
    int bx0 = D8_MAX(0, (int)floor((double)cx - ex));
    int bx1 = D8_MIN(c->w - 1, (int)ceil((double)cx + ex));
    int by0 = D8_MAX(0, (int)floor((double)cy - ey));
    int by1 = D8_MIN(c->h - 1, (int)ceil((double)cy + ey));

    for (int y = by0; y <= by1; y++)
    {
        double py = ((double)y + 0.5) - (double)cy;
        int run = 0;
        int run_x0 = 0;
        for (int x = bx0; x <= bx1 + 1; x++)
        {
            int put = 0;
            if (x <= bx1)
            {
                double px = ((double)x + 0.5) - (double)cx;
                /* 屏幕坐标顺时针旋转 angle → 局部坐标逆变换 */
                double u = px * cs + py * sn;
                double v = -px * sn + py * cs;
                if (d8_rrect_rot_hit(u, v, hw, hh, rr))
                {
                    put = 1;
                    if (has_inner && d8_rrect_rot_hit(u, v, ihw, ihh, irr))
                    {
                        put = 0;
                    }
                }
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
                d8_span(c, y, run_x0, x - 1, color);
                run = 0;
            }
        }
    }
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

void ui_draw8_clear(ui_canvas_t *c, uint8_t color)
{
    if (!d8_valid(c))
    {
        return;
    }
    for (size_t i = 0; i < (size_t)c->w * (size_t)c->h; i++)
    {
        c->px[i] = color;
    }
}

void ui_draw8_rect(ui_canvas_t *c, int x, int y, int w, int h, uint8_t color)
{
    if (!d8_valid(c) || (w <= 0) || (h <= 0))
    {
        return;
    }
    int y0 = D8_MAX(0, y);
    int y1 = D8_MIN(c->h - 1, y + h - 1);
    for (int yy = y0; yy <= y1; yy++)
    {
        d8_span(c, yy, x, x + w - 1, color);
    }
}

void ui_draw8_circle(ui_canvas_t *c, int cx, int cy, int r, uint8_t color)
{
    if (!d8_valid(c) || (r < 0))
    {
        return;
    }
    int r2 = r * r;
    int y0 = D8_MAX(0, cy - r);
    int y1 = D8_MIN(c->h - 1, cy + r);
    for (int y = y0; y <= y1; y++)
    {
        int dy = y - cy;
        int d2 = r2 - dy * dy;
        if (d2 < 0)
        {
            continue;
        }
        int dx = (int)sqrt((double)d2);
        d8_span(c, y, cx - dx, cx + dx, color);
    }
}

void ui_draw8_circle_ring(ui_canvas_t *c, int cx, int cy, int r, int t, uint8_t color)
{
    if (!d8_valid(c) || (r < 0) || (t <= 0))
    {
        return;
    }
    int ir = r - t;
    int ro2 = r * r;
    int ri2 = (ir > 0) ? (ir * ir) : -1;
    int y0 = D8_MAX(0, cy - r);
    int y1 = D8_MIN(c->h - 1, cy + r);
    for (int y = y0; y <= y1; y++)
    {
        int dy = y - cy;
        int dy2 = dy * dy;
        if (dy2 > ro2)
        {
            continue;
        }
        int dxo = (int)sqrt((double)(ro2 - dy2));
        if (dy2 <= ri2)
        {
            int dxi = (int)sqrt((double)(ri2 - dy2));
            /* 外圈 [cx-dxo, cx-dxi-1] 与 [cx+dxi+1, cx+dxo]；内圈 dx 边界处可能多盖 1px，无伤大雅 */
            if ((cx - dxo) <= (cx - dxi - 1))
            {
                d8_span(c, y, cx - dxo, cx - dxi - 1, color);
            }
            if ((cx + dxi + 1) <= (cx + dxo))
            {
                d8_span(c, y, cx + dxi + 1, cx + dxo, color);
            }
        }
        else
        {
            d8_span(c, y, cx - dxo, cx + dxo, color);
        }
    }
}

void ui_draw8_line(ui_canvas_t *c, int x0, int y0, int x1, int y1, int width, uint8_t color)
{
    if (!d8_valid(c) || (width <= 0))
    {
        return;
    }
    double half = (double)width * 0.5;
    double half2 = half * half;
    double dx = (double)(x1 - x0);
    double dy = (double)(y1 - y0);
    double len2 = dx * dx + dy * dy;

    int minx = (int)floor((double)D8_MIN(x0, x1) - half) - 1;
    int maxx = (int)ceil((double)D8_MAX(x0, x1) + half) + 1;
    int miny = (int)floor((double)D8_MIN(y0, y1) - half) - 1;
    int maxy = (int)ceil((double)D8_MAX(y0, y1) + half) + 1;
    minx = D8_MAX(0, minx);
    maxx = D8_MIN(c->w - 1, maxx);
    miny = D8_MAX(0, miny);
    maxy = D8_MIN(c->h - 1, maxy);

    for (int y = miny; y <= maxy; y++)
    {
        int run = 0;
        int run_x0 = 0;
        for (int x = minx; x <= maxx + 1; x++)
        {
            int put = 0;
            if (x <= maxx)
            {
                double px = (double)x - (double)x0;
                double py = (double)y - (double)y0;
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
                d8_span(c, y, run_x0, x - 1, color);
                run = 0;
            }
        }
    }
}

void ui_draw8_round_rect(ui_canvas_t *c, int x, int y, int w, int h, int r, uint8_t color)
{
    if (!d8_valid(c) || (w <= 0) || (h <= 0))
    {
        return;
    }
    int y0 = D8_MAX(0, y);
    int y1 = D8_MIN(c->h - 1, y + h - 1);
    for (int yy = y0; yy <= y1; yy++)
    {
        int sx0 = 0, sx1 = 0;
        if (d8_rrect_span(w, h, r, yy - y, &sx0, &sx1))
        {
            d8_span(c, yy, x + sx0, x + sx1, color);
        }
    }
}

void ui_draw8_round_rect_ring(ui_canvas_t *c, int x, int y, int w, int h, int r, int t,
                              uint8_t color)
{
    if (!d8_valid(c) || (w <= 0) || (h <= 0) || (t <= 0))
    {
        return;
    }
    int y0 = D8_MAX(0, y);
    int y1 = D8_MIN(c->h - 1, y + h - 1);
    for (int yy = y0; yy <= y1; yy++)
    {
        int rel = yy - y;
        int ox0 = 0, ox1 = 0;
        if (!d8_rrect_span(w, h, r, rel, &ox0, &ox1))
        {
            continue;
        }
        int ix0 = 0, ix1 = 0;
        int has_in = (w > 2 * t) && (h > 2 * t)
                     && d8_rrect_span(w - 2 * t, h - 2 * t, r - t, rel - t, &ix0, &ix1);
        if (has_in)
        {
            ix0 += t;
            ix1 += t;
            if (ox0 <= (ix0 - 1))
            {
                d8_span(c, yy, x + ox0, x + ix0 - 1, color);
            }
            if ((ix1 + 1) <= ox1)
            {
                d8_span(c, yy, x + ix1 + 1, x + ox1, color);
            }
        }
        else
        {
            d8_span(c, yy, x + ox0, x + ox1, color);
        }
    }
}

void ui_draw8_round_rect_rot(ui_canvas_t *c, int cx, int cy, int w, int h, int r,
                             double angle_deg, uint8_t color)
{
    d8_rrect_rot_draw(c, cx, cy, w, h, r, angle_deg, 0, color, 0);
}

void ui_draw8_round_rect_rot_ring(ui_canvas_t *c, int cx, int cy, int w, int h, int r,
                                  double angle_deg, int t, uint8_t color)
{
    d8_rrect_rot_draw(c, cx, cy, w, h, r, angle_deg, t, color, 1);
}

void ui_draw8_polygon(ui_canvas_t *c, const int *pts, int n, uint8_t color)
{
    if (!d8_valid(c) || (pts == NULL) || (n < 3))
    {
        return;
    }

    int miny = 1000000;
    int maxy = -1000000;
    for (int i = 0; i < n; i++)
    {
        int py = pts[i * 2 + 1];
        if (py < miny)
        {
            miny = py;
        }
        if (py > maxy)
        {
            maxy = py;
        }
    }
    int y0 = D8_MAX(0, miny);
    int y1 = D8_MIN(c->h - 1, maxy);

    for (int y = y0; y <= y1; y++)
    {
        double sy = (double)y + 0.5;
        int xs[32];
        int cnt = 0;
        for (int i = 0; i < n; i++)
        {
            int j = (i + 1) % n;
            double ax = (double)pts[i * 2];
            double ay = (double)pts[i * 2 + 1];
            double bx = (double)pts[j * 2];
            double by = (double)pts[j * 2 + 1];
            /* 半开区间 [ay, by) 避免顶点重复计数 */
            if ((ay <= sy && by > sy) || (by <= sy && ay > sy))
            {
                double xi = ax + (sy - ay) * (bx - ax) / (by - ay);
                if (cnt < (int)(sizeof(xs) / sizeof(xs[0])))
                {
                    xs[cnt++] = (int)floor(xi + 0.5);
                }
            }
        }
        /* 插入排序 */
        for (int i = 1; i < cnt; i++)
        {
            int v = xs[i];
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
            d8_span(c, y, xs[i], xs[i + 1] - 1, color);
        }
    }
}
