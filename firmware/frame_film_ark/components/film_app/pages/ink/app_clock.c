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
 * FileName : /film_app/pages/ink/app_clock.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/26
 * Description: 时钟 app（Ink 墨水屏冰箱贴皮肤）：钟面海报
 *              黄卡内整张 1bpp 海报（表盘 + 指针 + 数字时间窗 + 日期块）
 *              画成一张 I1 图（ui_draw1），每分钟整张重绘一次
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"

#include "sys_log.h"
#include "ui_display.h"
#include "ui_bg.h"
#include "ui_draw1.h"
#include "ui_fonts.h"
#include "ui_ink_text.h"
#include "ui_ops.h"
#include "app_language.h"
#include "app_clock.h"

/*********************************************************************
 * MACROS
 */
#define APP_CLOCK_TAG       "app_clock"
#define CLOCK_PI            (3.14159265358979323846)

/* 定时器周期：1s 一拍只为及时捕获分钟跳变；只有分钟/日变化才重绘整张海报 */
#define CLOCK_TICK_MS       (1000)

/* 黄卡活区（与 ui_bg_menu 的黄卡一致：x=24 y=76 w=432 h=588）
 * 所有会变化的内容都在黄卡内（mono 差分只擦黄卡活区）；
 * 卡外静态墨迹（卡套描边 / 挂扣 / FRIDGE TAG / 底部提示）由 I1 控件绘制。 */
#define CARD_X              (24)
#define CARD_Y              (76)
#define CARD_W              (432)
#define CARD_H              (588)
#define CARD_STRIDE         (CARD_W / 8)
#define CARD_BYTES          ((size_t)CARD_STRIDE * (size_t)CARD_H)
/* LVGL 索引色图源的数据区带调色板前缀（索引 0 = 黑，索引 1 = 白/无墨） */
#define CARD_PALETTE_ENTRIES (2u)
#define CARD_PALETTE_BYTES  ((size_t)CARD_PALETTE_ENTRIES * 4u)
#define CARD_ALLOC_BYTES    (CARD_PALETTE_BYTES + CARD_BYTES)

/* 海报版式（卡局部坐标，与设计稿 .output/ink-clock/render_clock_v2.py 一致） */
#define DIAL_CX             (216.0)
#define DIAL_CY             (190.0)
#define DIAL_R              (170.0)

#define WIN_CX              (216.0)
#define WIN_CY              (398.0)     /* 表盘下沿 y=360，窗上沿 y=376，留 16px 间隙 */
#define WIN_W               (140.0)
#define WIN_H               (44.0)
#define WIN_R               (14.0)

/* 日期块（卡局部） */
#define DATE_TOP_BASELINE   (452)
#define DATE_TOP_LEFT_X     (24)
#define DATE_TOP_RIGHT_X    (406)
#define BIG_CN_X            (23)
#define BIG_BASELINE        (534)
#define BIG_EN_X            (23)
#define BIG_DATE_RIGHT_X    (406)
#define BIG_DATE_BASELINE   (528)
#define RULE_X0             (236.0)
#define RULE_X1             (406.0)
#define RULE_Y              (542.0)
#define RULE_W              (2.5)
#define NOTE_STAR_X         (30.0)
#define NOTE_STAR_Y         (560.0)
#define NOTE_STAR_R         (7.5)
#define NOTE_TEXT_X         (44)
#define NOTE_BASELINE       (568)

/*********************************************************************
 * CONSTANTS
 */
static const char *const WK_CN[7] = {
    "日", "一", "二", "三", "四", "五", "六"
};
static const char *const WK_EN_SHORT[7] = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"
};
static const char *const WK_EN_FULL[7] = {
    "SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY"
};

/*********************************************************************
 * LOCAL VARIABLES
 */
/* I1 图源调色板：索引 0 = 黑（墨），索引 1 = 白（露出黄卡） */
static const uint8_t CARD_PALETTE[CARD_PALETTE_BYTES] = {
    0x00, 0x00, 0x00, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF,
};
static uint8_t *m_card_buf = NULL;          // 黄卡 I1 图源数据（调色板 + 1bpp 位图）
static lv_obj_t *m_card_img = NULL;         // 黄卡海报图对象
static lv_obj_t *m_fallback_label = NULL;   // 缓冲申请失败时的退化读数
static lv_image_dsc_t m_card_dsc;
static lv_timer_t *m_timer = NULL;
static uint8_t m_theme_live = 0;            // 彩底是否申请成功
static int m_last_min = -1;
static int m_last_mday = -1;

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static void clock_ui_create(lv_obj_t *root);
static void clock_ui_destroy(void);
static void clock_ui_update(int force);
static void clock_timer_cb(lv_timer_t *timer);

static int clock_is_en(void)
{
    return app_language_get() == APP_LANGUAGE_EN;
}

/* 统一的小工具：1-bit 面板只有黑/白，颜色显式指定 */
static lv_obj_t *clock_label(lv_obj_t *parent, const lv_font_t *font,
                             lv_color_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
    lv_label_set_text(l, txt);
    return l;
}

/* 透明容器：去掉默认样式并定位 */
static lv_obj_t *clock_box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);

    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

/* 描边圆角框（透明底，线宽向内） */
static lv_obj_t *clock_ring_box(lv_obj_t *parent, int x, int y, int w, int h, int r,
                                int border_w)
{
    lv_obj_t *o = clock_box(parent, x, y, w, h);

    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, border_w, LV_PART_MAIN);
    lv_obj_set_style_border_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_radius(o, r, LV_PART_MAIN);
    return o;
}

/**
 * @brief 卡外静态墨迹：与主菜单/休眠页完全一致（mono 差分永不触碰）
 */
static void clock_build_static_ink(lv_obj_t *root)
{
    lv_obj_t *o;

    /* 白卡套描边（对齐 ui_bg_menu 的 rrect(13,65,454,614,r43)） */
    (void)clock_ring_box(root, 12, 64, 456, 616, 44, 3);
    /* 挂孔扣描边 + 挂孔圆圈 */
    (void)clock_ring_box(root, 193, 45, 46, 30, 11, 3);
    (void)clock_ring_box(root, 210, 56, 12, 12, 6, 2);

    /* 左上品牌字 */
    o = clock_label(root, &ui_font_14, lv_color_black(), "FRIDGE TAG");
    lv_obj_set_style_text_letter_space(o, 3, LV_PART_MAIN);
    lv_obj_set_pos(o, 22, 18);

    /* 底部操作提示（英文用 UNSCII 8，中文用 18px 子集） */
    if (clock_is_en())
    {
        o = clock_label(root, &lv_font_unscii_8, lv_color_black(),
                        "DBL ENTER BACK  HOLD SLEEP");
        lv_obj_align(o, LV_ALIGN_BOTTOM_MID, 0, -14);
    }
    else
    {
        o = clock_label(root, &ui_font_18, lv_color_black(), "双击返回 · 长按休眠");
        lv_obj_align(o, LV_ALIGN_BOTTOM_MID, 0, -4);
    }
}

/* 四角星（8 顶点：外半径 r / 内半径 r*inner，rot_deg=-90 时一个尖朝上） */
static void clock_star4(ui_canvas1_t *cv, double cx, double cy, double r,
                        double inner, double rot_deg, int black)
{
    double pts[16];

    for (int i = 0; i < 8; i++)
    {
        double a = (rot_deg + (double)i * 45.0) * CLOCK_PI / 180.0;
        double rad = ((i & 1) == 0) ? r : (r * inner);

        pts[i * 2] = cx + rad * cos(a);
        pts[i * 2 + 1] = cy + rad * sin(a);
    }
    ui_draw1_polygon(cv, pts, 8, black);
}

/* 指针方向单位向量：angle 为表盘时钟角（0=12 点，顺时针） */
static void clock_uvec(double angle_deg, double *ux, double *uy)
{
    double a = (angle_deg - 90.0) * CLOCK_PI / 180.0;

    *ux = cos(a);
    *uy = sin(a);
}

/**
 * @brief 画表盘（环 / 刻度 / 数字 / 时针 / 分针 / 轴心）
 */
static void clock_draw_dial(ui_canvas1_t *cv, unsigned hour, unsigned minute)
{
    static const char *const NUM[12] = {
        "12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"
    };
    double ux, uy, px, py;
    double pts[12];

    /* 外粗环 + 内细环 */
    ui_draw1_circle_ring(cv, DIAL_CX, DIAL_CY, DIAL_R, 9.0, 1);
    ui_draw1_circle_ring(cv, DIAL_CX, DIAL_CY, DIAL_R - 15.0, 2.5, 1);

    /* 60 分刻度：12 点用四角星替代粗刻度（Ink 记号） */
    for (int i = 0; i < 60; i++)
    {
        double rad = ((double)i * 6.0 - 90.0) * CLOCK_PI / 180.0;
        double cs = cos(rad);
        double sn = sin(rad);

        if (i == 0)
        {
            clock_star4(cv, DIAL_CX + (DIAL_R - 40.0) * cs,
                        DIAL_CY + (DIAL_R - 40.0) * sn, 16.0, 0.34, -90.0, 1);
            continue;
        }
        double r0, r1, w;

        if ((i % 5) == 0)
        {
            r0 = DIAL_R - 44.0;
            r1 = DIAL_R - 26.0;
            w = 7.0;
        }
        else
        {
            r0 = DIAL_R - 34.0;
            r1 = DIAL_R - 26.0;
            w = 3.2;
        }
        ui_draw1_line(cv, DIAL_CX + r0 * cs, DIAL_CY + r0 * sn,
                      DIAL_CX + r1 * cs, DIAL_CY + r1 * sn, w, 1);
    }

    /* 12 个数字：12/3/6/9 用 30px，其余 22px */
    for (int i = 0; i < 12; i++)
    {
        double rad = ((double)i * 30.0 - 90.0) * CLOCK_PI / 180.0;
        double rr = DIAL_R - 76.0;
        double x = DIAL_CX + rr * cos(rad);
        double y = DIAL_CY + rr * sin(rad);
        const ui_ink_font_t *f = ((i % 3) == 0) ? &ui_ink_f_num30 : &ui_ink_f_num22;

        ui_draw1_text_mid(cv, f, NUM[i], x, y, 1);
    }

    /* ---- 时针：粗楔形 + 圆头 ---- */
    {
        double hour_angle = ((double)(hour % 12u) + (double)minute / 60.0) * 30.0;
        double L = DIAL_R * 0.43;

        clock_uvec(hour_angle, &ux, &uy);
        px = -uy;
        py = ux;
        pts[0] = DIAL_CX + px * 9.5;
        pts[1] = DIAL_CY + py * 9.5;
        pts[2] = DIAL_CX + ux * (L - 6.0) + px * 5.5;
        pts[3] = DIAL_CY + uy * (L - 6.0) + py * 5.5;
        pts[4] = DIAL_CX + ux * (L - 2.0) + px * 5.0;
        pts[5] = DIAL_CY + uy * (L - 2.0) + py * 5.0;
        pts[6] = DIAL_CX + ux * (L - 2.0) - px * 5.0;
        pts[7] = DIAL_CY + uy * (L - 2.0) - py * 5.0;
        pts[8] = DIAL_CX + ux * (L - 6.0) - px * 5.5;
        pts[9] = DIAL_CY + uy * (L - 6.0) - py * 5.5;
        pts[10] = DIAL_CX - px * 9.5;
        pts[11] = DIAL_CY - py * 9.5;
        ui_draw1_polygon(cv, pts, 6, 1);
        ui_draw1_circle(cv, DIAL_CX + ux * (L - 3.0), DIAL_CY + uy * (L - 3.0), 5.2, 1);
    }

    /* ---- 分针：细楔形 + 四角星针尖 + 反方向配重尾 ---- */
    {
        double minute_angle = (double)minute * 6.0;
        double M = DIAL_R * 0.745;
        double tail = 24.0;
        double L1 = M - 13.0;
        double mpts[8];

        clock_uvec(minute_angle, &ux, &uy);
        px = -uy;
        py = ux;
        ui_draw1_line(cv, DIAL_CX - ux * tail, DIAL_CY - uy * tail,
                      DIAL_CX, DIAL_CY, 8.0, 1);
        ui_draw1_circle(cv, DIAL_CX - ux * tail, DIAL_CY - uy * tail, 4.0, 1);

        mpts[0] = DIAL_CX + px * 6.5;
        mpts[1] = DIAL_CY + py * 6.5;
        mpts[2] = DIAL_CX + ux * L1 + px * 3.2;
        mpts[3] = DIAL_CY + uy * L1 + py * 3.2;
        mpts[4] = DIAL_CX + ux * L1 - px * 3.2;
        mpts[5] = DIAL_CY + uy * L1 - py * 3.2;
        mpts[6] = DIAL_CX - px * 6.5;
        mpts[7] = DIAL_CY - py * 6.5;
        ui_draw1_polygon(cv, mpts, 4, 1);

        clock_star4(cv, DIAL_CX + ux * (M - 4.0), DIAL_CY + uy * (M - 4.0),
                    14.5, 0.32, minute_angle - 90.0, 1);
    }

    /* ---- 轴心：黑盘 + 挖黄孔 + 黑点 ---- */
    ui_draw1_circle(cv, DIAL_CX, DIAL_CY, 17.0, 1);
    ui_draw1_circle(cv, DIAL_CX, DIAL_CY, 6.5, 0);
    ui_draw1_circle(cv, DIAL_CX, DIAL_CY, 2.6, 1);
}

/**
 * @brief 数字时间窗（黑底挖黄字，位于表盘正下方，与表盘留足间隙）
 */
static void clock_draw_time(ui_canvas1_t *cv, unsigned hour, unsigned minute)
{
    char hm[8];

    snprintf(hm, sizeof(hm), "%02u:%02u", hour, minute);
    ui_draw1_round_rect(cv, WIN_CX - WIN_W * 0.5, WIN_CY - WIN_H * 0.5,
                        WIN_W, WIN_H, WIN_R, 1);
    /* 两端小铆点 */
    ui_draw1_circle(cv, WIN_CX - WIN_W * 0.5 + 13.0, WIN_CY, 3.0, 0);
    ui_draw1_circle(cv, WIN_CX + WIN_W * 0.5 - 13.0, WIN_CY, 3.0, 0);
    ui_draw1_text_mid(cv, &ui_ink_f_time34, hm, WIN_CX, WIN_CY, 0);
}

/**
 * @brief 底部日期块（星期全名 / 年份 / 大星期 / 大日期 / 横线 / 脚注）
 */
static void clock_draw_date(ui_canvas1_t *cv, const struct tm *tmv, int english)
{
    char buf[64];
    unsigned year, month, mday, wday, yday, wk;
    int wd = ((tmv->tm_wday >= 0) && (tmv->tm_wday < 7)) ? tmv->tm_wday : 0;

    year = (unsigned)(tmv->tm_year + 1900) & 0xFFFFu;
    month = (unsigned)(tmv->tm_mon + 1) & 0xFFu;
    mday = (unsigned)tmv->tm_mday & 0xFFu;
    wday = (unsigned)wd & 0xFFu;
    yday = (unsigned)tmv->tm_yday & 0x1FFu;

    /* 顶行：星期全名（12px，英文）+ 年份（22px，右对齐） */
    ui_draw1_text(cv, &ui_ink_f_wk12, WK_EN_FULL[wday], DATE_TOP_LEFT_X,
                  DATE_TOP_BASELINE, 0, 1);
    snprintf(buf, sizeof(buf), "%04u", year);
    ui_draw1_text(cv, &ui_ink_f_num22, buf, DATE_TOP_RIGHT_X, DATE_TOP_BASELINE, 2, 1);

    /* 大字行：大星期（80px）+ 大日期（66px，右对齐） */
    if (english)
    {
        ui_draw1_text(cv, &ui_ink_f_wk80, WK_EN_SHORT[wday], BIG_EN_X,
                      BIG_BASELINE, 0, 1);
    }
    else
    {
        snprintf(buf, sizeof(buf), "周%s", WK_CN[wday]);
        ui_draw1_text(cv, &ui_ink_f_wk80, buf, BIG_CN_X, BIG_BASELINE, 0, 1);
    }
    snprintf(buf, sizeof(buf), "%02u.%02u", month, mday);
    ui_draw1_text(cv, &ui_ink_f_date66, buf, BIG_DATE_RIGHT_X, BIG_DATE_BASELINE, 2, 1);

    /* 日期下划线 */
    ui_draw1_line(cv, RULE_X0, RULE_Y, RULE_X1, RULE_Y, RULE_W, 1);

    /* 底部脚注：星 + 年内第几天 / 第几周 / 刷新节奏 */
    clock_star4(cv, NOTE_STAR_X, NOTE_STAR_Y, NOTE_STAR_R, 0.30, -90.0, 1);
    wk = yday / 7u + 1u;
    if (wk > 52u)
    {
        wk = 52u;
    }
    if (english)
    {
        snprintf(buf, sizeof(buf), "DAY %u · WEEK %u · EVERY MINUTE", yday + 1u, wk);
    }
    else
    {
        snprintf(buf, sizeof(buf), "第 %u 天 · 第 %u 周 · 每分钟刷新", yday + 1u, wk);
    }
    ui_draw1_text(cv, &ui_ink_f_note16, buf, NOTE_TEXT_X, NOTE_BASELINE, 0, 1);
}

/**
 * @brief 把整张黄卡海报画进 1bpp 位图（432x588，位 1 = 露出黄卡，位 0 = 黑墨）
 *        调色板占数据区开头 8 字节，位图从 +CARD_PALETTE_BYTES 开始
 */
static void clock_render_card(const struct tm *tmv, int english)
{
    ui_canvas1_t cv;
    unsigned hour = (unsigned)tmv->tm_hour & 0xFFu;
    unsigned minute = (unsigned)tmv->tm_min & 0xFFu;

    if (m_card_buf == NULL)
    {
        return;
    }
    cv.bits = m_card_buf + CARD_PALETTE_BYTES;
    cv.w = CARD_W;
    cv.h = CARD_H;
    cv.stride = CARD_STRIDE;

    ui_draw1_clear(&cv, 0);
    clock_draw_dial(&cv, hour, minute);
    clock_draw_time(&cv, hour, minute);
    clock_draw_date(&cv, tmv, english);
}

/**
 * @brief 按当前时间重绘海报；仅"分钟/日"变化才重绘（否则每秒触发一次全屏刷新）
 */
static void clock_ui_update(int force)
{
    time_t now = time(NULL);
    struct tm tmv;
    unsigned hour, minute, mday;

    if (m_card_buf == NULL && m_fallback_label == NULL)
    {
        return;
    }
    if (localtime_r(&now, &tmv) == NULL)
    {
        return;
    }
    hour = (unsigned)tmv.tm_hour & 0xFFu;
    minute = (unsigned)tmv.tm_min & 0xFFu;
    mday = (unsigned)tmv.tm_mday & 0xFFu;

    if (!force && ((int)minute == m_last_min) && ((int)mday == m_last_mday))
    {
        return;
    }
    m_last_min = (int)minute;
    m_last_mday = (int)mday;

    if ((m_card_buf != NULL) && (m_card_img != NULL))
    {
        clock_render_card(&tmv, clock_is_en());
        lv_obj_invalidate(m_card_img);
    }
    else if (m_fallback_label != NULL)
    {
        lv_label_set_text_fmt(m_fallback_label, "%02u:%02u", hour, minute);
    }
    sys_logi(APP_CLOCK_TAG, "clock update: %02u:%02u (mday %02u)", hour, minute, mday);
}

static void clock_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    clock_ui_update(0);
}

/**
 * @brief 建黄卡容器与海报图（I1 图源直接指向 m_card_buf）
 */
static void clock_build_card(lv_obj_t *root, const struct tm *tmv)
{
    lv_obj_t *card = clock_box(root, CARD_X, CARD_Y, CARD_W, CARD_H);

    if (m_card_buf == NULL)
    {
        /* 缓冲申请失败：退化为卡内纯时间读数（功能不受影响） */
        unsigned hour = (unsigned)tmv->tm_hour & 0xFFu;
        unsigned minute = (unsigned)tmv->tm_min & 0xFFu;

        m_fallback_label = clock_label(card, &lv_font_unscii_16, lv_color_black(), "");
        lv_label_set_text_fmt(m_fallback_label, "%02u:%02u", hour, minute);
        lv_obj_center(m_fallback_label);
        return;
    }

    memset(&m_card_dsc, 0, sizeof(m_card_dsc));
    m_card_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    m_card_dsc.header.cf = LV_COLOR_FORMAT_I1;
    m_card_dsc.header.w = CARD_W;
    m_card_dsc.header.h = CARD_H;
    m_card_dsc.header.stride = CARD_STRIDE;
    m_card_dsc.data_size = (uint32_t)CARD_ALLOC_BYTES;
    m_card_dsc.data = m_card_buf;

    m_card_img = lv_image_create(card);
    lv_obj_set_pos(m_card_img, 0, 0);
    lv_image_set_src(m_card_img, &m_card_dsc);
    lv_image_set_antialias(m_card_img, false);
}

/**
 * @brief 页面契约：创建（彩底 + 静态墨迹 + 黄卡海报）
 */
static void clock_ui_create(lv_obj_t *root)
{
    uint8_t *frame;
    time_t now = time(NULL);
    struct tm tmv;
    int have_tm;

    sys_logi(APP_CLOCK_TAG, "create clock page (ink)");

    /* 彩底：与主菜单同款纸板底 / 白卡套 / 黄卡 / 藕粉挂绳 */
    frame = ui_display_bg_begin();
    if (frame != NULL)
    {
        ui_bg_menu(frame);
        ui_display_bg_commit();
        m_theme_live = 1;
    }
    else
    {
        sys_loge(APP_CLOCK_TAG, "background canvas unavailable, mono fallback");
        m_theme_live = 0;
    }

    m_card_buf = (uint8_t *)heap_caps_malloc(CARD_ALLOC_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (m_card_buf == NULL)
    {
        m_card_buf = (uint8_t *)heap_caps_malloc(CARD_ALLOC_BYTES,
                                                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (m_card_buf == NULL)
    {
        sys_loge(APP_CLOCK_TAG, "alloc card canvas failed (%u bytes)", (unsigned)CARD_ALLOC_BYTES);
    }
    else
    {
        memcpy(m_card_buf, CARD_PALETTE, CARD_PALETTE_BYTES);
    }

    have_tm = (localtime_r(&now, &tmv) != NULL);
    if (!have_tm)
    {
        memset(&tmv, 0, sizeof(tmv));
    }

    clock_build_static_ink(root);
    clock_build_card(root, &tmv);

    m_last_min = -1;
    m_last_mday = -1;
    clock_ui_update(1);

    m_timer = lv_timer_create(clock_timer_cb, CLOCK_TICK_MS, NULL);
    if (m_timer == NULL)
    {
        sys_loge(APP_CLOCK_TAG, "create timer failed, clock will not tick");
    }
}

/**
 * @brief 页面契约：销毁（定时器 / 海报缓冲 / 彩底）
 */
static void clock_ui_destroy(void)
{
    sys_logi(APP_CLOCK_TAG, "destroy clock page (ink)");

    if (m_timer != NULL)
    {
        lv_timer_delete(m_timer);
        m_timer = NULL;
    }
    m_card_img = NULL;
    m_fallback_label = NULL;
    if (m_card_buf != NULL)
    {
        heap_caps_free(m_card_buf);
        m_card_buf = NULL;
    }
    if (m_theme_live)
    {
        ui_display_bg_clear();
        m_theme_live = 0;
    }
    m_last_min = -1;
    m_last_mday = -1;
}

/*********************************************************************
 * GLOBAL VARIABLES
 */
static const app_ui_ops_t g_clock_ui_ops = {
    .create  = clock_ui_create,
    .destroy = clock_ui_destroy,
    .on_msg  = NULL,
    .on_key  = NULL,     // 按键由 app_manager 统一裁决（双击/BACK 返回、长按休眠）
};

const app_entry_t g_app_clock_entry = {
    .id = APP_ID_CLOCK,
    .name = "clock",
    .data_dir = NULL,
    .keys = APP_KEY_NONE,
    .tick_ms = 0,            // 周期行为由页面内 lv_timer 承担，不走 app_task tick
    .events = NULL,
    .on_event = NULL,        // Ink 海报页无状态栏/外部消息
    .layer = APP_LAYER_UI,
    .ui_ops = &g_clock_ui_ops,
};
