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
 * FileName : /film_app/pages/app_menu.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/20
 * Description: 主菜单（frame_film_ark 墨水屏冰箱贴 UI）：一屏一张黄卡，上下翻卡单击进入
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdio.h>
#include <string.h>

#include "sys_log.h"

#include "ui_assets.h"
#include "ui_conf.h"
#include "ui_display.h"
#include "ui_bg.h"
#include "ui_fonts.h"
#include "ui_ops.h"
#include "app_shell.h"
#include "app_language.h"
#include "hal_input.h"  /* HAL_INPUT_HAS_BACK_KEY：GB 退出键提示按变体写 */
#include "app_typography.h"
#include "app_menu.h"

/*********************************************************************
 * MACROS
 */
#define APP_MENU_TAG        "app_menu"

/* 版式（逻辑竖屏 480x720）
 *
 * 假彩色双层：彩底（ui_bg_menu）画纸板底 / 白卡套 / 挂绳 / 黄卡；
 * I1 墨迹层画所有文字、描边、图标与印章。
 * **动态内容只能落在黄卡内**（黄卡坐标 CARD_X/Y = 24,76，432x588）：
 * mono 波形擦墨会留下黄色残影，落在彩印区（纸板底 / 白卡套）就是擦不掉的脏印。
 * 卡外墨迹（卡套描边、挂扣、FRIDGE TAG、底部提示）在所有 app 间完全一致。 */
#define CARD_X              (24)
#define CARD_Y              (76)
#define CARD_W              (432)
#define CARD_H              (588)

/* 黄卡内（卡局部坐标） */
#define CHIP_X              (22)
#define CHIP_Y              (24)
#define CHIP_W              (66)
#define CHIP_H              (38)
#define CODE_X              (100)
#define CODE_Y              (33)
#define STATUS_X            (172)
#define STATUS_Y            (26)
#define STATUS_W            (238)
#define STATUS_H            (30)
#define TITLE_X             (22)
#define TITLE_Y             (64)
#define EN_TITLE_Y          (82)
#define DESC_X              (24)
#define DESC_Y              (162)
#define DESC_W              (384)
#define ICON_BOX            (160)    /* ui_assets_icon 原始尺寸（Ink 槽位 160x160） */
#define ICON_SCALE          (256)    /* 1x（与屏幕像素 1:1，不再 2x 放大） */
#define ICON_CX             (216)
#define ICON_CY             (278)    /* 缩放后约占 y 198..358 */
#define DOTS_X              (24)
#define DOTS_Y              (420)
#define DOTS_W              (384)
#define DOTS_N              (16)
#define DOTS_STEP           (24)
#define DOTS_DOT_W          (8)
#define DOTS_DOT_H          (3)
#define PILL_X              (22)
#define PILL_Y              (446)
#define PILL_W              (152)
#define PILL_H              (50)
#define SEAL_CX             (352)
#define SEAL_CY             (480)
#define SEAL_R              (46)
#define NO_X                (24)
#define NO_Y                (544)
#define NOTICE_X            (22)
#define NOTICE_Y            (506)
#define NOTICE_W            (280)
#define NOTICE_H            (24)
#define NOTICE_TAG_W        (40)
#define NOTICE_TEXT_MAX     (48)
#define BARCODE_X           (252)
#define BARCODE_Y           (540)
#define BARCODE_H           (30)
#define BARCODE_END         (404)

/*********************************************************************
 * CONSTANTS
 */
/* 条目表。**顺序必须与 app_manager 的 m_menu_entries 一致**（选择索引即此表下标）。 */
static const menu_item_t MENU_ITEMS[APP_MENU_ENTRY_NUM] = {
    { "图片",   "IMG", "浏览存储中的照片，上下切换图片", "图片浏览", "休眠后保留当前图片", UI_ICON_IMAGE },
    { "通行证", "PAS", "查看个人档案与身份资料",         "个人档案", "确认键重新加载资料", UI_ICON_PASS },
#if (SYS_NFC_ENABLE == 1)
    { "卡包",   "WLT", "NFC 卡包：模拟 / 读卡 / 封面",   "卡包",     "双击确认键进入读卡", UI_ICON_WALLET },
    { "喔Ink",  "INK", "用 NFC 给华为无源墨水屏刷图",    "墨水屏",   "贴屏后用网页传图",   UI_ICON_WOINK },
#endif
    { "模板",   "TPL", "显示实时推送的天气与日历内容",   "实时内容", "接收手机推送",       UI_ICON_TEMPLATE },
    { "时钟",   "CLK", "查看设备时间、日期与星期",       "时间显示", "保持设备时间同步",   UI_ICON_CLOCK },
    { "动图",   "ANI", "播放多帧画面，支持调整速度",     "连续播放", "设置中调整播放参数", UI_ICON_ANIMATION },
#if (SYS_NFC_ENABLE == 1)
    { "宠物",   "PET", "养育电子宠物：喂食 / 游戏 / 管教", "电子宠物", "上下选图标 确认执行", UI_ICON_TAMAGO },
#endif
#if (SYS_GB_ENABLE == 1)
    { "游戏",   "GB",  "Game Boy 模拟器：玩 SD 卡中的 .gb", "GB 模拟器",
      HAL_INPUT_HAS_BACK_KEY ? "网页手柄操作 返回键退出" : "网页手柄操作 双击确认键退出", UI_ICON_GB },
#endif
    { "设置",   "SET", "设备信息、连接与系统参数",       "系统管理", "确认键修改当前选项", UI_ICON_SETTINGS },
};
static const menu_item_t MENU_ITEMS_EN[APP_MENU_ENTRY_NUM] = {
    {"IMAGE", "IMG", "SD PHOTO WALL / UP-DOWN PAGING", "DIRECT", "MONO SESSION REBUILD", UI_ICON_IMAGE},
    {"PASS", "PAS", "PERSONAL PROFILE / ID RECORD", "UI", "ENTER TO RELOAD PROFILE", UI_ICON_PASS},
#if (SYS_NFC_ENABLE == 1)
    {"WALLET", "WLT", "NFC CARD WALLET / EMULATE, READ, COVER", "WALLET", "DOUBLE ENTER TO READ", UI_ICON_WALLET},
    {"WOINK", "INK", "NFC PASSIVE 4-COLOR E-PAPER FLASHER", "UI", "SEND FROM FORFILM WEB", UI_ICON_WOINK},
#endif
    {"TEMPLATE", "TPL", "LIVE PUSH CONTENT / WEATHER, CALENDAR", "DIRECT", "MONO SESSION REBUILD", UI_ICON_TEMPLATE},
    {"CLOCK", "CLK", "DEVICE TIME / DATE AND WEEKDAY", "UI", "UI PAGE (LOW COST)", UI_ICON_CLOCK},
    {"ANIMATION", "ANI", "FRAME ANIMATION / ADJUSTABLE RATE", "DIRECT", "MONO SESSION REBUILD", UI_ICON_ANIMATION},
#if (SYS_NFC_ENABLE == 1)
    {"TAMAGO", "PET", "RAISE A PET / FEED, PLAY, DISCIPLINE", "UI", "UP/DOWN PICK, ENTER RUN", UI_ICON_TAMAGO},
#endif
#if (SYS_GB_ENABLE == 1)
    {"GAMEBOY", "GB", "GAME BOY EMULATOR / PLAY .GB FROM SD", "GB EMULATOR",
     HAL_INPUT_HAS_BACK_KEY ? "WEB GAMEPAD / BACK EXIT" : "WEB GAMEPAD / DOUBLE ENTER EXIT", UI_ICON_GB},
#endif
    {"SETTINGS", "SET", "DEVICE INFO AND SYSTEM PARAMETERS", "UI", "UI PAGE (LOW COST)", UI_ICON_SETTINGS},
};

static const menu_item_t *menu_item(uint8_t idx)
{
    return app_language_get() == APP_LANGUAGE_EN ? &MENU_ITEMS_EN[idx] : &MENU_ITEMS[idx];
}

static int menu_is_en(void)
{
    return app_language_get() == APP_LANGUAGE_EN;
}

/*********************************************************************
 * LOCAL VARIABLES
 */
static lv_obj_t *m_chip_label = NULL;    // 左上编号药丸「01」
static lv_obj_t *m_code_label = NULL;    // 短码「IMG」
static lv_obj_t *m_title_label = NULL;   // 84px 大字 app 名
static lv_obj_t *m_desc_label = NULL;    // 一句话说明
static lv_obj_t *m_icon_img = NULL;      // 2x 图标
static lv_obj_t *m_no_label = NULL;      // 「No.1001」
static lv_obj_t *m_notice_row = NULL;    // 进入失败提示（黄卡内，默认隐藏）
static lv_obj_t *m_notice_label = NULL;
static app_shell_t m_shell;              // 仅复用状态栏数据/时钟（控件自建在卡内）
static uint8_t m_sel = 0;
static uint8_t m_theme_live = 0;         // create 时彩底是否申请成功

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static void menu_ui_create(lv_obj_t *root);
static void menu_ui_destroy(void);
static void menu_ui_on_msg(uint32_t cmd, const void *data, uint8_t len);
static void menu_apply_sel(void);
static void menu_notice_clear(void);
static void menu_notice_set(const void *data, uint8_t len);

/* 统一的小工具：本工程是 1-bit 面板，颜色只有黑/白，故一切颜色显式指定。 */
static lv_obj_t *menu_label(lv_obj_t *parent, const lv_font_t *font,
                            lv_color_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
    lv_label_set_text(l, txt);
    return l;
}

/* 透明容器：去掉默认样式并定位（黄卡局部坐标） */
static lv_obj_t *menu_box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);

    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

/* 实心黑块（圆角） */
static lv_obj_t *menu_fill_box(lv_obj_t *parent, int x, int y, int w, int h, int r)
{
    lv_obj_t *o = menu_box(parent, x, y, w, h);

    lv_obj_set_style_bg_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(o, r, LV_PART_MAIN);
    return o;
}

/* 描边圆角框（透明底，线宽向内） */
static lv_obj_t *menu_ring_box(lv_obj_t *parent, int x, int y, int w, int h, int r,
                               int border_w)
{
    lv_obj_t *o = menu_box(parent, x, y, w, h);

    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, border_w, LV_PART_MAIN);
    lv_obj_set_style_border_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_radius(o, r, LV_PART_MAIN);
    return o;
}

/* 状态栏用的小方块（与 app_shell 的三档语汇一致：实心=已连接，空框=已开启） */
static lv_obj_t *menu_pip(lv_obj_t *parent)
{
    lv_obj_t *p = menu_box(parent, 0, 0, 9, 9);

    lv_obj_set_style_border_width(p, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(p, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_color(p, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, LV_PART_MAIN);
    return p;
}

/* 状态栏小字（8px UNSCII，永远在黄卡活区内） */
static lv_obj_t *menu_stat_label(lv_obj_t *parent, const char *txt)
{
    return menu_label(parent, &lv_font_unscii_8, lv_color_black(), txt);
}

/**
 * @brief 在黄卡内建紧凑状态行：WIFI / BT / NFC 指示 + 时间 + 电量
 *
 * 直接复用 app_shell 的数据链路（app_shell_apply / 周期 tick / 时钟更新），
 * 只把控件摆进黄卡右上角，避免状态栏落在彩印区（纸板底）上被 mono 擦花。
 */
static void menu_build_status(lv_obj_t *card)
{
    lv_obj_t *row = menu_box(card, STATUS_X, STATUS_Y, STATUS_W, STATUS_H);

    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 4, LV_PART_MAIN);

    memset(&m_shell, 0, sizeof(m_shell));
    m_shell.wifi_label = menu_stat_label(row, "WIFI");
    m_shell.wifi_pip = menu_pip(row);
    m_shell.bt_label = menu_stat_label(row, "BT");
    m_shell.bt_pip = menu_pip(row);
    m_shell.nfc_label = menu_stat_label(row, "NFC");
    m_shell.nfc_pip = menu_pip(row);
    m_shell.time_label = menu_label(row, &lv_font_unscii_8, lv_color_black(), "");
    m_shell.bat_label = menu_stat_label(row, "--%");
    app_shell_refresh_time(&m_shell);
}

/**
 * @brief 底部条码（静态装饰，按固定模式生成黑条）
 */
static void menu_build_barcode(lv_obj_t *card)
{
    static const uint8_t pat[22] = {
        3, 6, 3, 3, 9, 3, 6, 3, 3, 9, 6, 3, 3, 6, 3, 9, 3, 3, 6, 3, 3, 9,
    };
    int x = BARCODE_X;

    for (unsigned k = 0; k < (sizeof(pat) / sizeof(pat[0])) && x <= BARCODE_END; k++)
    {
        int w = pat[(k * 3u + 0u) % (sizeof(pat) / sizeof(pat[0]))];

        if (x + w > BARCODE_END)
        {
            break;
        }
        if ((k % 2u) == 0u)
        {
            (void)menu_fill_box(card, x, BARCODE_Y, w, BARCODE_H, 0);
        }
        x += w + 2;
    }
}

/**
 * @brief 卡外静态墨迹：卡套/挂扣描边、FRIDGE TAG、底部操作提示
 *
 * 这些内容在所有 app 间完全一致，mono 差分永不触碰 → 不会在彩印区留黄残影。
 */
static void menu_build_static_ink(lv_obj_t *root)
{
    lv_obj_t *o;

    /* 白卡套描边（与彩底 rrect(13,65,454,614,r43) 对齐，线宽向内） */
    (void)menu_ring_box(root, 12, 64, 456, 616, 44, 3);
    /* 挂孔扣描边 + 挂孔圆圈 */
    (void)menu_ring_box(root, 193, 45, 46, 30, 11, 3);
    (void)menu_ring_box(root, 210, 56, 12, 12, 6, 2);

    /* 左上品牌字 */
    o = menu_label(root, &ui_font_14, lv_color_black(), "FRIDGE TAG");
    lv_obj_set_style_text_letter_space(o, 3, LV_PART_MAIN);
    lv_obj_set_pos(o, 22, 18);

    /* 底部操作提示（英文用 UNSCII 8，中文用 18px 子集） */
    if (menu_is_en())
    {
        o = menu_label(root, &lv_font_unscii_8, lv_color_black(),
                       "UP/DOWN CARD  ENTER OPEN  HOLD SLEEP");
        lv_obj_align(o, LV_ALIGN_BOTTOM_MID, 0, -14);
    }
    else
    {
        o = menu_label(root, &ui_font_18, lv_color_black(),
                       "上下翻卡 · 确认进入 · 长按休眠");
        lv_obj_align(o, LV_ALIGN_BOTTOM_MID, 0, -8);
    }
}

/* 进入失败提示：卡内小标签 + 文本 */
static void menu_build_notice(lv_obj_t *card)
{
    lv_obj_t *tag;

    m_notice_row = menu_box(card, NOTICE_X, NOTICE_Y, NOTICE_W, NOTICE_H);

    tag = menu_fill_box(m_notice_row, 0, 1, NOTICE_TAG_W, 20, 5);
    {
        lv_obj_t *t = menu_label(tag, menu_is_en() ? &lv_font_unscii_8 : &ui_font_14,
                                 lv_color_white(), menu_is_en() ? "ERR" : "提示");

        lv_obj_center(t);
    }
    m_notice_label = menu_label(m_notice_row,
                                menu_is_en() ? &lv_font_unscii_8 : &ui_font_14,
                                lv_color_black(), "");
    lv_obj_set_pos(m_notice_label, NOTICE_TAG_W + 6, 2);
    lv_obj_set_width(m_notice_label, NOTICE_W - NOTICE_TAG_W - 6);
    lv_label_set_long_mode(m_notice_label, LV_LABEL_LONG_CLIP);
    lv_obj_set_hidden(m_notice_row, true);
}

/**
 * @brief 建整张黄卡的内容（全部落在黄卡内，卡外不碰）
 */
static void menu_build_card(lv_obj_t *root)
{
    lv_obj_t *card = menu_box(root, CARD_X, CARD_Y, CARD_W, CARD_H);
    lv_obj_t *chip;
    lv_obj_t *pill;
    lv_obj_t *o;

    chip = menu_fill_box(card, CHIP_X, CHIP_Y, CHIP_W, CHIP_H, 13);
    m_chip_label = menu_label(chip, &ui_font_24, lv_color_white(), "01");
    lv_obj_center(m_chip_label);

    m_code_label = menu_label(card, &lv_font_unscii_16, lv_color_black(), "IMG");
    lv_obj_set_style_text_letter_space(m_code_label, 2, LV_PART_MAIN);
    lv_obj_set_pos(m_code_label, CODE_X, CODE_Y);

    menu_build_status(card);

    m_title_label = menu_label(card, menu_is_en() ? &lv_font_montserrat_36 : &ui_font_84,
                               lv_color_black(), "");
    lv_obj_set_pos(m_title_label, TITLE_X, menu_is_en() ? EN_TITLE_Y : TITLE_Y);

    m_desc_label = menu_label(card, menu_is_en() ? &lv_font_unscii_8 : &ui_font_18,
                              lv_color_black(), "");
    lv_obj_set_pos(m_desc_label, DESC_X, DESC_Y);
    lv_obj_set_width(m_desc_label, DESC_W);
    lv_label_set_long_mode(m_desc_label, LV_LABEL_LONG_CLIP);

    /* 图标：Ink 专属 160x160 L8 图标，1:1 居中（屏幕像素，不放大） */
    m_icon_img = lv_image_create(card);
    lv_obj_set_pos(m_icon_img, ICON_CX - ICON_BOX / 2, ICON_CY - ICON_BOX / 2);
    lv_image_set_scale(m_icon_img, ICON_SCALE);
    lv_image_set_antialias(m_icon_img, false);

    /* 虚线分隔（一排小圆点） */
    {
        lv_obj_t *dots = menu_box(card, DOTS_X, DOTS_Y, DOTS_W, DOTS_DOT_H);

        for (int i = 0; i < DOTS_N; i++)
        {
            (void)menu_fill_box(dots, i * DOTS_STEP, 0, DOTS_DOT_W, DOTS_DOT_H, 1);
        }
    }

    /* 黑药丸「确认进入」（反白字：I1 白像素露出黄卡底） */
    pill = menu_fill_box(card, PILL_X, PILL_Y, PILL_W, PILL_H, PILL_H / 2);
    o = menu_label(pill, menu_is_en() ? &lv_font_montserrat_24 : &ui_font_24,
                   lv_color_white(), menu_is_en() ? "ENTER" : "确认进入");
    lv_obj_center(o);

    /* 圆章：双圈 + 可进入 */
    (void)menu_ring_box(card, SEAL_CX - SEAL_R, SEAL_CY - SEAL_R,
                        SEAL_R * 2, SEAL_R * 2, SEAL_R, 3);
    (void)menu_ring_box(card, SEAL_CX - 37, SEAL_CY - 37, 74, 74, 37, 1);
    o = menu_label(card, menu_is_en() ? &lv_font_unscii_8 : &ui_font_18,
                   lv_color_black(), menu_is_en() ? "OPEN" : "可进入");
    /* 文字精确居中到章心 */
    lv_obj_set_pos(o, SEAL_CX - 30, SEAL_CY - 9);
    lv_obj_set_width(o, 60);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    /* 编号 */
    m_no_label = menu_label(card, &lv_font_unscii_16, lv_color_black(), "No.1001");
    lv_obj_set_pos(m_no_label, NO_X, NO_Y);

    menu_build_barcode(card);
    menu_build_notice(card);
}

/**
 * @brief 清除"进入失败"提示
 */
static void menu_notice_clear(void)
{
    if (m_notice_row != NULL)
    {
        lv_obj_set_hidden(m_notice_row, true);
    }
}

/**
 * @brief 显示"进入失败"提示（切页/换选中项即作废，见 menu_apply_sel）
 */
static void menu_notice_set(const void *data, uint8_t len)
{
    char buf[NOTICE_TEXT_MAX];
    uint32_t n;

    if (m_notice_row == NULL || m_notice_label == NULL)
    {
        return;
    }
    if (data == NULL || len == 0)
    {
        menu_notice_clear();
        return;
    }

    if (menu_is_en())
        n = snprintf(buf, sizeof(buf), "%.*s", (int)len, (const char *)data);
    else if (len >= 7 && memcmp(data, "NO FILM", 7) == 0)
        n = snprintf(buf, sizeof(buf), "%s", app_text("暂无内容 / 无法进入", "No content"));
    else if (len == 20 && memcmp(data, "ANIM FILE UNREADABLE", 20) == 0)
        n = snprintf(buf, sizeof(buf), "%s", app_text("动图文件无法读取", "Cannot read animation"));
    else
        n = snprintf(buf, sizeof(buf), "%.*s", (int)len, (const char *)data);
    if (n >= sizeof(buf))
    {
        sys_logw(APP_MENU_TAG, "notice truncated (%u chars)", (unsigned)n);
    }
    lv_label_set_text(m_notice_label, buf);
    lv_obj_set_hidden(m_notice_row, false);
}

/**
 * @brief 把当前选中项同步到黄卡里的控件（只改黄卡活区 → mono 差分）
 */
static void menu_apply_sel(void)
{
    const menu_item_t *it = menu_item(m_sel);
    const void *src;

    menu_notice_clear();

    if (m_chip_label != NULL)
    {
        lv_label_set_text_fmt(m_chip_label, "%02u", (unsigned)(m_sel + 1u));
    }
    if (m_code_label != NULL)
    {
        lv_label_set_text(m_code_label, it->code);
    }
    if (m_title_label != NULL)
    {
        /* 英文名较长：用已有的 Montserrat 36（不引入 92KB 的 48px 字体） */
        lv_obj_set_style_text_font(m_title_label,
                                   menu_is_en() ? &lv_font_montserrat_36 : &ui_font_84,
                                   LV_PART_MAIN);
        lv_obj_set_pos(m_title_label, TITLE_X, menu_is_en() ? EN_TITLE_Y : TITLE_Y);
        lv_label_set_text(m_title_label, it->name);
    }
    if (m_desc_label != NULL)
    {
        lv_label_set_text(m_desc_label, it->desc);
    }
    if (m_icon_img != NULL)
    {
        src = ui_assets_icon(it->icon);
        if (src != NULL)
        {
            lv_image_set_src(m_icon_img, src);
        }
        lv_image_set_scale(m_icon_img, ICON_SCALE);
    }
    if (m_no_label != NULL)
    {
        lv_label_set_text_fmt(m_no_label, "No.%04u", (unsigned)(1001u + m_sel));
    }

    app_shell_request_status();
}

/*********************************************************************
 * 页面契约
 */

static void menu_ui_create(lv_obj_t *root)
{
    uint8_t *frame;

    sys_logi(APP_MENU_TAG, "create pass menu page (%u entries)", (unsigned)APP_MENU_ENTRY_NUM);

    /* 彩底层：纸板底 + 白卡套 + 黄卡 + 挂绳（纯色，无抖动） */
    frame = ui_display_bg_begin();
    if (frame != NULL)
    {
        ui_bg_menu(frame);
        ui_display_bg_commit();
        m_theme_live = 1;
    }
    else
    {
        /* 彩底画布申请失败：退化为纯 mono 页（黄/白底 + 黑墨），功能不受影响 */
        sys_loge(APP_MENU_TAG, "background canvas unavailable, fallback to mono page");
        m_theme_live = 0;
    }

    menu_build_static_ink(root);
    menu_build_card(root);

    m_sel = 0;
    menu_apply_sel();

    /* 空闲时刷新状态栏（电量 / 时间）；内容没变不碰控件，不会白闪 */
    app_shell_start_tick(&m_shell, NULL);
}

static void menu_ui_destroy(void)
{
    sys_logi(APP_MENU_TAG, "destroy pass menu page");

    m_chip_label = NULL;
    m_code_label = NULL;
    m_title_label = NULL;
    m_desc_label = NULL;
    m_icon_img = NULL;
    m_no_label = NULL;
    m_notice_row = NULL;
    m_notice_label = NULL;
    app_shell_release(&m_shell);

    if (m_theme_live)
    {
        ui_display_bg_clear();
        m_theme_live = 0;
    }
}

static void menu_ui_on_msg(uint32_t cmd, const void *data, uint8_t len)
{
    if (cmd == APP_UI_MSG_MENU_NOTICE)
    {
        /* 进入失败的原因（app 给文案，页面补 app 名）。空负载 = 清除 */
        menu_notice_set(data, len);
        return;
    }

    if (cmd == APP_UI_MSG_MENU_SEL && data != NULL && len >= 1)
    {
        uint8_t sel = ((const uint8_t *)data)[0];

        if (sel < APP_MENU_ENTRY_NUM)
        {
            m_sel = sel;
            menu_apply_sel();
        }
        return;
    }

    (void)app_shell_handle_msg(&m_shell, cmd, data, len);
}

/*********************************************************************
 * GLOBAL VARIABLES
 */
static const app_ui_ops_t g_menu_ui_ops = {
    .create  = menu_ui_create,
    .destroy = menu_ui_destroy,
    .on_msg  = menu_ui_on_msg,
    .on_key  = NULL,     // 按键由 app_manager（app 任务）统一裁决，页面只负责显示
};

const app_entry_t g_app_menu_entry = {
    .id = APP_ID_MENU,
    .name = "menu",
    .data_dir = NULL,
    .keys = APP_KEY_NONE,
    .tick_ms = 0,
    .events = NULL,
    .on_event = app_shell_on_event,   // 只服务状态栏（上行采集 → 回投）
    .layer = APP_LAYER_UI,
    .ui_ops = &g_menu_ui_ops,
};
