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
 * FileName : /film_app/pages/app_boot.c
 * Author: Kiritro  Version: v0.1  Date: 2026/9/17
 * Description: 开机画面（UI 页，frame_film_ark）：墨水屏冰箱贴「开张通行证」
 *              灰绿底 + 白卡套 + 黄卡活区，动态内容（标题 / 图标 / 进度 / 遥测）全在黄卡内
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdio.h>
#include <string.h>

#include "sys_log.h"
#include "sys_cfg.h"

#include "ui_bg.h"
#include "ui_conf.h"    /* UI_CALIB_FRAME：上机标定帧开关 */
#include "ui_display.h"
#include "ui_ops.h"
#include "ui_fonts.h"
#include "app_typography.h"
#include "ui_boot_typography.h"
#include "app_shell.h"
#include "app_language.h"
#include "app_manager.h"    /* app_manager_post_ui_msg：进度走完上报切页 */
#include "app_boot.h"
#include "hal_epd.h"        /* 标定帧模式的 mono 会话 */

/*********************************************************************
 * MACROS
 */
#define APP_BOOT_TAG        "app_boot"

/* 黄卡活区（与 ui_bg_boot() 一致：x=24 y=76 w=432 h=588）。
   所有控件都落在这个矩形内，卡外没有任何 I1 墨迹 → 彩底首帧后卡外像素不变。 */
#define BOOT_CARD_X         (24)
#define BOOT_CARD_Y         (76)
#define BOOT_CARD_W         (432)
#define BOOT_CARD_H         (588)

/* 控件垂直位置（逻辑 480x720 屏幕坐标） */
#define BOOT_TITLE_Y_CN     (98)     /* ui_font_84 (line_height 90) */
#define BOOT_TITLE_Y_EN     (124)    /* montserrat_36 (line_height ~40，与中文视觉居中） */
#define BOOT_SUB_Y          (204)
#define BOOT_BAR_X          (50)
#define BOOT_BAR_Y          (378)
#define BOOT_BAR_W          (380)
#define BOOT_BAR_H          (14)
#define BOOT_ROW_Y          (396)    /* 「系统自检」/ 百分比 */
#define BOOT_TELE_Y         (436)
#define BOOT_TELE_STEP      (24)
#define BOOT_DOTS_Y         (578)
#define BOOT_BRAND_Y        (594)

/*********************************************************************
 * LOCAL VARIABLES
 */
static lv_obj_t *m_title_label = NULL;
static lv_obj_t *m_sub_label = NULL;
static lv_obj_t *m_pct_label = NULL;
static lv_obj_t *m_seg[APP_BOOT_SEG_NUM];
static lv_obj_t *m_tele_ok[8] = {0};

/* 开机页不是 app（不参与切换、也没有 app 任务侧的 on_event）。
   仅 UI_CALIB_FRAME 的旧 mono 标定页会用到这个外壳。 */
#if (UI_CALIB_FRAME == 1)
static app_shell_t m_shell;
#endif

static app_boot_tele_t m_tele[8];
static uint8_t m_tele_num = 0;

/* 进度：每次回调**只点亮一格**，保证一格一格走（见 app_boot.h 的节拍说明） */
static lv_timer_t *m_prog_timer = NULL;
static uint8_t m_seg_on = 0;      // 已点亮格数
static uint8_t m_done_left = 0;   // 走满后还要停留的节拍数（建页时装载 APP_BOOT_DONE_HOLD_TICKS）
static uint8_t m_celebrated = 0;  // 完成态文案（开张啦）是否已切换

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static lv_obj_t *boot_label(lv_obj_t *parent, const lv_font_t *font,
                            lv_color_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
    lv_label_set_text(l, txt);
    return l;
}

#if (UI_CALIB_FRAME == 1)
static lv_obj_t *boot_rule(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);

    lv_obj_remove_style_all(r);
    lv_obj_set_scrollable(r, false);
    lv_obj_set_size(r, LV_PCT(100), 1);
    lv_obj_set_style_bg_color(r, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_MAIN);
    return r;
}
#endif

static const char *boot_tele_name(const char *name)
{
    if(strcmp(name, "PANEL") == 0) return app_text("面板", "PANEL");
    if(strcmp(name, "PSRAM") == 0 || strcmp(name, "MEMORY") == 0) return app_text("内存", "MEMORY");
    if(strcmp(name, "STORAGE") == 0) return app_text("存储", "STORAGE");
    if(strcmp(name, "FIRMWARE") == 0) return app_text("固件", "FIRMWARE");
    if(strcmp(name, "RADIO") == 0) return app_text("无线", "RADIO");
    if(strcmp(name, "WIFI") == 0) return app_text("网络", "WIFI");
    if(strcmp(name, "BLE") == 0) return app_text("蓝牙", "BLE");
    return name;
}

static const char *boot_tele_value(const char *value, char *buf, size_t len)
{
    unsigned kb;
    int end = 0;

    if(strcmp(value, "SD MOUNTED") == 0) return app_text("已挂载", "MOUNTED");
    if(strcmp(value, "NO SD") == 0) return app_text("未插卡", "NO SD");
    if(sscanf(value, "%u KB FREE%n", &kb, &end) == 1 && end > 0 && value[end] == '\0')
    {
        snprintf(buf, len, app_text("%u KB 可用", "%u KB FREE"), kb);
        return buf;
    }
    return value;
}

#if (UI_CALIB_FRAME == 1)
static void boot_ui_create_classic(lv_obj_t *root);
#endif

static uint8_t boot_is_en(void)
{
    return app_language_get() == APP_LANGUAGE_EN ? 1u : 0u;
}

static const lv_font_t *boot_title_font(void)
{
    /* 英文标题用已有的 Montserrat 36（不引入 48px 字库，n4r2 分区余量很小） */
    return boot_is_en() ? &lv_font_montserrat_36 : &ui_font_84;
}

static int32_t boot_title_y(void)
{
    return boot_is_en() ? BOOT_TITLE_Y_EN : BOOT_TITLE_Y_CN;
}

/**
 * @brief 按"已点亮格数"刷新进度条、百分比标签与遥测行的 OK/--
 *
 * 入参是**格数**而不是百分比：两者若来回换算（格数→pct→格数）会因为整除
 * 丢精度，第 1 格要点亮时算出来的 on 仍是 0，看起来像"卡了一格才动"。
 *
 * 走满（seg_on == APP_BOOT_SEG_NUM）时把标题/副标题切到完成态：
 * 「开张啦」/ "OPEN!" + 「欢迎光临」/ "Welcome in"。
 *
 * @param seg_on 已点亮格数 0~APP_BOOT_SEG_NUM
 */
static void boot_apply_progress(uint8_t seg_on)
{
    uint32_t pct;
    uint8_t i;

    if(seg_on > APP_BOOT_SEG_NUM)
    {
        seg_on = APP_BOOT_SEG_NUM;
    }
    pct = (uint32_t)seg_on * 100u / APP_BOOT_SEG_NUM;

    for(i = 0; i < APP_BOOT_SEG_NUM; i++)
    {
        if(m_seg[i] == NULL)
        {
            continue;
        }
        lv_obj_set_style_bg_color(m_seg[i], lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(m_seg[i], (i < seg_on) ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }

    if(m_pct_label != NULL)
    {
        lv_label_set_text_fmt(m_pct_label, "%u%%", (unsigned)pct);
    }

    for(i = 0; i < m_tele_num && i < 8; i++)
    {
        if(m_tele_ok[i] != NULL)
        {
            /* 各项依次点亮：单调推进，不回退 */
            uint32_t due = (uint32_t)(i + 1) * 100u / (uint32_t)m_tele_num;

            lv_label_set_text(m_tele_ok[i], (pct >= due) ? app_text("完成", "OK") : app_text("等待", "--"));
        }
    }

    if(seg_on >= APP_BOOT_SEG_NUM && !m_celebrated)
    {
        m_celebrated = 1;
        if(m_title_label != NULL)
        {
            lv_obj_set_style_text_font(m_title_label, boot_title_font(), LV_PART_MAIN);
            lv_obj_set_pos(m_title_label, BOOT_CARD_X, boot_title_y());
            lv_label_set_text(m_title_label, app_text("开张啦", "OPEN!"));
        }
        if(m_sub_label != NULL)
        {
            lv_label_set_text(m_sub_label, app_text("欢迎光临", "Welcome in"));
        }
    }
}

/**
 * @brief 进度推进回调（ui_task 上下文）
 *
 * 每次回调**只点亮一格**。走满后停留 APP_BOOT_DONE_HOLD_TICKS 个节拍让
 * "开张啦" 完成态被看清，再上报"可以进主菜单"——由**页面**决定切页时机，
 * 而不是在 app_init 里用一个固定延时去猜首帧 ColorFast 那 ~4s。
 */
static void boot_prog_cb(lv_timer_t *timer)
{
    (void)timer;

    if(m_seg_on < APP_BOOT_SEG_NUM)
    {
        m_seg_on++;
        boot_apply_progress(m_seg_on);
        return;
    }

    /* 走满后按配置停留几个节拍再上报（配 0 = 立刻上报）。
       用"剩余节拍"倒数而不是"已停留 >= N"：后者在 N 为 0 时对 uint8_t 恒真，
       会被 -Wtype-limits 判成无意义比较。 */
    if(m_done_left > 0)
    {
        m_done_left--;
        return;
    }

    /* 先删定时器再上报：避免上报后到切页之间又触发一轮 */
    lv_timer_delete(m_prog_timer);
    m_prog_timer = NULL;
    (void)app_manager_post_ui_msg(APP_UI_REQ_BOOT_DONE, NULL, 0);
}

/*********************************************************************
 * 假彩色开机页（frame_film_ark）
 *********************************************************************/

static void boot_ui_create(lv_obj_t *root)
{
    uint8_t *frame;
    lv_obj_t *o;
    lv_obj_t *segs;
    uint8_t i;

    sys_logi(APP_BOOT_TAG, "create boot page, %u telemetry lines", (unsigned)m_tele_num);

#if (UI_CALIB_FRAME == 1)
    /* 临时标定帧（诊断用）：保留旧 mono 版式，不走彩底 */
    boot_ui_create_classic(root);
    return;
#endif

    /* ---- 假彩底：首帧走 ColorFast（含清场约 3~4.6s）；之后进度/遥测只在黄卡内走 mono 差分 ---- */
    frame = ui_display_bg_begin();
    if(frame != NULL)
    {
        ui_bg_boot(frame);
        ui_display_bg_commit();
    }
    /* frame == NULL（内存不足）时不提交彩底：页面自动退化为普通 mono 白底黑字，仍可用 */

    /* ---- 左上角 chip「BOOT」 ---- */
    o = lv_obj_create(root);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_pos(o, 46, 96);
    lv_obj_set_size(o, 64, 32);
    lv_obj_set_style_radius(o, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    {
        lv_obj_t *lbl = boot_label(o, &lv_font_unscii_16, lv_color_white(), "BOOT");

        lv_obj_center(lbl);
    }

    /* ---- 右上角固件版本 ---- */
    o = boot_label(root, &ui_font_18, lv_color_black(), "v" SYS_FIRMWARE_VERSION);
    lv_obj_set_pos(o, 320, 101);
    lv_obj_set_width(o, 112);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    /* ---- 大标题：「开张中」/ "OPENING"（走满后切「开张啦」/ "OPEN!"） ---- */
    m_title_label = boot_label(root, boot_title_font(), lv_color_black(),
                               app_text("开张中", "OPENING"));
    lv_obj_set_pos(m_title_label, BOOT_CARD_X, boot_title_y());
    lv_obj_set_width(m_title_label, BOOT_CARD_W);
    lv_obj_set_style_text_align(m_title_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    /* ---- 副标题 ---- */
    m_sub_label = boot_label(root, &ui_font_18, lv_color_black(),
                             app_text("正在布置小店…", "Setting up the shop..."));
    lv_obj_set_pos(m_sub_label, BOOT_CARD_X, BOOT_SUB_Y);
    lv_obj_set_width(m_sub_label, BOOT_CARD_W);
    lv_obj_set_style_text_align(m_sub_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    /* 吉祥物头像（120x120）已烘焙在 ui_bg_boot() 彩底中（黄卡 x=180..299 y=238..357） */

    /* ---- 分段进度条（10 格，空心格 + 点亮实心格） ---- */
    segs = lv_obj_create(root);
    lv_obj_remove_style_all(segs);
    lv_obj_set_scrollable(segs, false);
    lv_obj_set_pos(segs, BOOT_BAR_X, BOOT_BAR_Y);
    lv_obj_set_size(segs, BOOT_BAR_W, BOOT_BAR_H);
    lv_obj_set_flex_flow(segs, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(segs, 3, LV_PART_MAIN);
    for(i = 0; i < APP_BOOT_SEG_NUM; i++)
    {
        lv_obj_t *s = lv_obj_create(segs);

        lv_obj_remove_style_all(s);
        lv_obj_set_scrollable(s, false);
        lv_obj_set_height(s, BOOT_BAR_H);
        lv_obj_set_flex_grow(s, 1);
        lv_obj_set_style_radius(s, 3, LV_PART_MAIN);
        lv_obj_set_style_border_width(s, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(s, lv_color_black(), LV_PART_MAIN);
        m_seg[i] = s;
    }

    /* ---- 进度行：左「系统自检」/ 右百分比 ---- */
    o = boot_label(root, &ui_font_18, lv_color_black(), app_text("系统自检", "SYSTEM CHECK"));
    lv_obj_set_pos(o, BOOT_BAR_X, BOOT_ROW_Y);
    m_pct_label = boot_label(root, &ui_font_18, lv_color_black(), "0%");
    lv_obj_set_pos(m_pct_label, 360, BOOT_ROW_Y);
    lv_obj_set_width(m_pct_label, 70);
    lv_obj_set_style_text_align(m_pct_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    /* ---- 自检遥测（左名 / 右值 / 尾 OK 或 --） ---- */
    for(i = 0; i < m_tele_num && i < 8; i++)
    {
        char localized[40];
        const char *value = boot_tele_value(m_tele[i].value, localized, sizeof(localized));
        int32_t y = BOOT_TELE_Y + (int32_t)i * BOOT_TELE_STEP;
        lv_obj_t *n = boot_label(root, &ui_font_18, lv_color_black(), boot_tele_name(m_tele[i].name));
        lv_obj_t *v = boot_label(root, &ui_font_18, lv_color_black(), value);

        lv_obj_set_pos(n, BOOT_BAR_X, y);
        lv_obj_set_pos(v, 140, y);
        lv_obj_set_width(v, 242);
        lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
        m_tele_ok[i] = boot_label(root, &ui_font_18, lv_color_black(), app_text("等待", "--"));
        lv_obj_set_pos(m_tele_ok[i], 392, y);
        lv_obj_set_width(m_tele_ok[i], 38);
        lv_obj_set_style_text_align(m_tele_ok[i], LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    }

    /* ---- 虚线分隔（小圆点排） ---- */
    {
        lv_obj_t *dots = lv_obj_create(root);

        lv_obj_remove_style_all(dots);
        lv_obj_set_scrollable(dots, false);
        lv_obj_set_pos(dots, BOOT_BAR_X, BOOT_DOTS_Y);
        lv_obj_set_size(dots, BOOT_BAR_W, 4);
        for(i = 0; i < 38; i++)
        {
            lv_obj_t *d = lv_obj_create(dots);

            lv_obj_remove_style_all(d);
            lv_obj_set_scrollable(d, false);
            lv_obj_set_pos(d, (int32_t)i * 10, 0);
            lv_obj_set_size(d, 3, 3);
            lv_obj_set_style_radius(d, 1, LV_PART_MAIN);
            lv_obj_set_style_bg_color(d, lv_color_black(), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(d, LV_OPA_COVER, LV_PART_MAIN);
        }
    }

    /* ---- 底部品牌行 ---- */
    o = boot_label(root, &ui_font_18, lv_color_black(), "FRAMEFILM · INK");
    lv_obj_set_pos(o, BOOT_CARD_X, BOOT_BRAND_Y);
    lv_obj_set_width(o, BOOT_CARD_W);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    /* 进度：从 0 起，之后每 APP_BOOT_STEP_MS 点亮一格（见 boot_prog_cb） */
    m_seg_on = 0;
    m_done_left = APP_BOOT_DONE_HOLD_TICKS;
    m_celebrated = 0;
    boot_apply_progress(0);
    m_prog_timer = lv_timer_create(boot_prog_cb, APP_BOOT_STEP_MS, NULL);
}

static void boot_ui_destroy(void)
{
    /* 页面内定时器必须在这里删掉：它挂在已销毁的控件上，不删会野指针 */
    if(m_prog_timer != NULL)
    {
        lv_timer_delete(m_prog_timer);
        m_prog_timer = NULL;
    }

    /* 释放彩底逻辑帧与 ColorFast 输出缓冲（页面退出，后续 app 可能要用大块 PSRAM） */
    ui_display_bg_clear();

    memset(m_seg, 0, sizeof(m_seg));
    memset(m_tele_ok, 0, sizeof(m_tele_ok));
    m_title_label = NULL;
    m_sub_label = NULL;
    m_pct_label = NULL;
#if (UI_CALIB_FRAME == 1)
    app_shell_release(&m_shell);
#endif
    sys_logi(APP_BOOT_TAG, "destroy boot page");
}

#if (UI_CALIB_FRAME == 1)
/*********************************************************************
 * 旧 mono 开机页（仅 UI_CALIB_FRAME 诊断用）：外壳 + 标定图 + 遥测 + 分段进度
 *********************************************************************/

static void boot_ui_create_calib(lv_obj_t *body)
{
    /* 正文内容区：宽 = 480 - 2*20，高 = 720 - 状态栏30 - 提示行28 - 上下留白36 */
    const int32_t W = 440;
    const int32_t H = 626;
    const int32_t MARK_INSET = 14;
    static const char *const MARK[4] = { "TL", "TR", "BL", "BR" };
    const int32_t mx[4] = { MARK_INSET, W - MARK_INSET, MARK_INSET, W - MARK_INSET };
    const int32_t my[4] = { MARK_INSET, MARK_INSET, H - MARK_INSET - 34, H - MARK_INSET - 34 };
    int32_t b;
    int32_t i;

    /* ---- 边框（2px，贴正文四边） ---- */
    {
        lv_obj_t *box = lv_obj_create(body);

        lv_obj_remove_style_all(box);
        lv_obj_set_scrollable(box, false);
        lv_obj_set_size(box, W, H);
        lv_obj_set_pos(box, 0, 0);
        lv_obj_set_style_border_width(box, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(box, lv_color_black(), LV_PART_MAIN);
    }

    /* ---- 横向标尺：每 40 一格；每 80 加高并标"逻辑 x" ---- */
    for(b = 0; b <= W; b += 40)
    {
        int big = ((b % 80) == 0);
        lv_obj_t *t = lv_obj_create(body);

        lv_obj_remove_style_all(t);
        lv_obj_set_scrollable(t, false);
        lv_obj_set_size(t, 2, big ? 16 : 8);
        lv_obj_set_pos(t, b, 4);
        lv_obj_set_style_bg_color(t, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_PART_MAIN);

        if(big)
        {
            char num[8];

            snprintf(num, sizeof(num), "%d", (int)(b + 20));
            {
                lv_obj_t *lbl = boot_label(body, &lv_font_unscii_8, lv_color_black(), num);

                lv_obj_set_pos(lbl, b + 4, 24);
            }
        }
    }

    /* ---- 纵向标尺 ---- */
    for(b = 80; b <= H - 26; b += 40)
    {
        int big = ((b % 80) == 0);
        lv_obj_t *t = lv_obj_create(body);

        lv_obj_remove_style_all(t);
        lv_obj_set_scrollable(t, false);
        lv_obj_set_size(t, big ? 16 : 8, 2);
        lv_obj_set_pos(t, 6, b);
        lv_obj_set_style_bg_color(t, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_PART_MAIN);

        if(big)
        {
            char num[8];

            snprintf(num, sizeof(num), "%d", (int)(b + SHELL_BODY_TOP));
            {
                lv_obj_t *lbl = boot_label(body, &lv_font_unscii_8, lv_color_black(), num);

                lv_obj_set_pos(lbl, 26, b - 6);
            }
        }
    }

    /* ---- 四角标记：标签 + 1/2/3/4 条横杠 ---- */
    for(i = 0; i < 4; i++)
    {
        lv_obj_t *lbl = boot_label(body, &lv_font_unscii_8, lv_color_black(), MARK[i]);
        int32_t k;

        lv_obj_set_pos(lbl, mx[i], my[i]);
        for(k = 0; k <= i; k++)
        {
            lv_obj_t *bar = lv_obj_create(body);

            lv_obj_remove_style_all(bar);
            lv_obj_set_scrollable(bar, false);
            lv_obj_set_size(bar, 34, 5);
            lv_obj_set_pos(bar, mx[i], my[i] + 16 + k * 8);
            lv_obj_set_style_bg_color(bar, lv_color_black(), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
        }
    }

    /* ---- 中线 ---- */
    {
        lv_obj_t *h = lv_obj_create(body);
        lv_obj_t *v = lv_obj_create(body);

        lv_obj_remove_style_all(h);
        lv_obj_set_scrollable(h, false);
        lv_obj_set_size(h, W, 1);
        lv_obj_set_pos(h, 0, H / 2);
        lv_obj_set_style_bg_color(h, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(h, LV_OPA_COVER, LV_PART_MAIN);

        lv_obj_remove_style_all(v);
        lv_obj_set_scrollable(v, false);
        lv_obj_set_size(v, 1, H);
        lv_obj_set_pos(v, W / 2, 0);
        lv_obj_set_style_bg_color(v, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(v, LV_OPA_COVER, LV_PART_MAIN);
    }
}

static void boot_ui_create_classic(lv_obj_t *root)
{
    lv_obj_t *body;

    hal_epd_mono_session_begin();
    app_shell_build(root, app_text("机型 " SYS_HAREWARE_VERSION " / 固件 " SYS_FIRMWARE_VERSION,
                                   "MODEL " SYS_HAREWARE_VERSION " / FW " SYS_FIRMWARE_VERSION),
                    app_text("启动", "BOOT"), &m_shell);

    body = lv_obj_create(root);
    lv_obj_remove_style_all(body);
    lv_obj_set_scrollable(body, false);
    lv_obj_set_size(body, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_top(body, SHELL_BODY_TOP, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, SHELL_BODY_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(body, SHELL_BODY_PAD_X, LV_PART_MAIN);

    boot_ui_create_calib(body);
}
#endif /* UI_CALIB_FRAME */

/*********************************************************************
 * GLOBAL FUNCTIONS
 */
static const app_ui_ops_t g_boot_ui_ops = {
    .create  = boot_ui_create,
    .destroy = boot_ui_destroy,
    .on_msg  = NULL,     // 进度由页面内定时器自走，不需要外部投消息
    .on_key  = NULL,
};

const app_ui_ops_t *app_boot_ops(void)
{
    return &g_boot_ui_ops;
}

void app_boot_set_telemetry(const app_boot_tele_t *items, uint8_t count)
{
    if(items == NULL || count > 8)
    {
        return;
    }
    memcpy(m_tele, items, sizeof(app_boot_tele_t) * count);
    m_tele_num = count;
}
