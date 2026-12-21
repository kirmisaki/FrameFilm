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
 * FileName : /film_app/pages/app_settings.c
 * Author: Kiritro  Version: v0.1  Date: 2026/9/17
 * Description: 系统设置（UI 层）：设备信息 + 系统参数，UP/DOWN 选择、ENTER 切换、双击退出
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>

#include "sys_log.h"
#include "sys_cfg.h"
#include "sys_hw.h"
#include "hal_bat.h"
#include "hal_epd.h"
#include "hal_sd.h"
#include "hal_wifi.h"
#include "service_file.h"
#include "service_param.h"
#include "service_monitor.h"    /* 自动休眠超时下发 */
#include "service_wifi.h"
#include "service_update.h"     /* 设备侧 CI 固件检查/升级 */
#include "service_ble.h"        /* service_ble_apply_enable：蓝牙开关运行期起停 */
#include "service_ble_gatts.h"  /* 蓝牙连接状态（状态栏第二档） */

#include "ui_conf.h"    /* UI_CMD_DATA_MAX（快照尺寸断言） */
#include "ui_ops.h"
#include "ui_fonts.h"
#if CONFIG_FILM_UI_INK
#include "ui_display.h"     /* 彩底页：进入时刷一次 ColorFast 外框，卡内走 mono 差分 */
#include "ui_bg.h"          /* ui_bg_menu：复用主菜单的纸板 / 白卡套 / 黄卡活区 */
#endif
#include "app_typography.h"
#include "app_shell.h"
#include "app_image.h"      /* 图片 app 参数 TAG / 取值范围（app 参数行用） */
#include "app_animation.h"  /* 动图 app 参数 TAG / 取值范围 */
#if SYS_GB_ENABLE
#include "app_gb.h"         /* GB 渲染模式 TAG / 候选下标 */
#endif
#include "app_boot_cfg.h"   /* 开机行为参数（BOOT PAGE / START APP 两行） */
#include "app_language.h"
#if (SYS_NFC_ENABLE == 1)
#include "app_wallet.h"     /* NFC 总开关（NFC 行） */
#endif
#include "app_settings.h"
#include "app_manager.h"

/*********************************************************************
 * MACROS
 */
#define APP_SET_TAG         "app_set"

#if SETTINGS_ROW_NUM > 19
#define ROW_H               (27)     /* 20 行时压 1px，仍不顶到提示行 */
#else
#define ROW_H               (28)     // 行高（19 行及以下，分节标题缩为 17px）
#endif
#define Y_LIST              (66)     // 列表起点（表头 + 分节标题之下）

#if CONFIG_FILM_UI_INK
/* ---- Ink 墨水屏冰箱贴：设置页复用主菜单的外框（ui_bg_menu）与黄卡活区 ----
 * 黄卡局部坐标 CARD_X/Y = 24,76，432x588。所有动态控件都必须落在黄卡内：
 * mono 差分擦墨会留下黄底残影，落在卡外（纸板底/白卡套）就是擦不掉的脏印。 */
#define INK_CARD_X          (24)
#define INK_CARD_Y          (76)
#define INK_CARD_W          (432)
#define INK_CARD_H          (588)
#define INK_HEAD_Y          (10)     // 卡头
#define INK_HEAD_H          (46)
#define INK_PERF_Y          (58)     // 卡头下的齿孔点线
#define INK_LIST_Y          (66)     // 列表起点（点线之下）
#define INK_LIST_BOTTOM     (INK_CARD_H - 10)
#define INK_LIST_H          (INK_LIST_BOTTOM - INK_LIST_Y)   // 512
#define INK_ROW_H           (28)     // 行高：一页放不下的分节直接翻页
#define INK_SEC_H           (20)
#define INK_SEC_GAP         (4)
#define INK_BAT_TRACK_W     (62)
#define INK_BAT_TRACK_H     (12)
#define INK_BAT_FILL_W      (INK_BAT_TRACK_W - 4)
#endif

/* BATTERY 行的电量条几何：外框 62 宽（含 1px 描边），填充按内宽 60 按比例给 */
#define SET_BAR_TRACK_W     (62)
#define SET_BAR_TRACK_H     (9)
#define SET_BAR_FILL_W      (SET_BAR_TRACK_W - 2)

/* 未选中：进页面时不预选任何行，第一次 UP/DOWN 才落条（也用于 ENTER 的越界判断） */
#define SET_SEL_NONE        (0xFF)

/* 循环取值的候选项（也是校验表，上报值必须落在其中） */
#define WAKE_OPT_NUM        (8)
static const char *const WAKE_OPTS[WAKE_OPT_NUM] = {
    "10分钟", "30分钟", "60分钟", "2小时", "6小时", "12小时", "24小时", "48小时"
};
static const uint16_t WAKE_OPTS_MIN[WAKE_OPT_NUM] = {
    10, 30, 60, 120, 360, 720, 1440, 2880       // 与 WAKE_OPTS 一一对应的分钟值
};

/* ---- 自动休眠超时：无操作多久后进入休眠（默认 5 分钟）---- */
#define SLEEP_TO_OPT_NUM    (6)
#define SLEEP_TO_DEFAULT    (3)                     // 下标 3 == 5 分钟
static const char *const SLEEP_TO_OPTS[SLEEP_TO_OPT_NUM] = {
    "30秒", "1分钟", "2分钟", "5分钟", "10分钟", "30分钟"
};
static const uint16_t SLEEP_TO_OPTS_SEC[SLEEP_TO_OPT_NUM] = {
    30, 60, 120, 300, 600, 1800                  // 秒
};
static const char *const SLEEP_TO_EN[SLEEP_TO_OPT_NUM] = {
    "30 S", "1 MIN", "2 MIN", "5 MIN", "10 MIN", "30 MIN"
};

/* ---- LED 模式（下标 == 落盘值，与 service_param.h 的 SERVICE_LED_MODE_* 同序）---- */
#define LED_OPT_NUM         (SERVICE_LED_MODE_NUM)
static const char *const LED_OPTS[LED_OPT_NUM] = {
    "常亮", "常灭", "自动"                   // 下标 == SERVICE_LED_MODE_ALWAYS/OFF/AUTO
};
static const char *const LED_EN[LED_OPT_NUM] = {
    "ALWAYS", "OFF", "AUTO"
};

/* ---- LED 灯效（下标 == SERVICE_LED_EFFECT_*）---- */
#define LED_EFFECT_OPT_NUM  (SERVICE_LED_EFFECT_NUM)
static const char *const LED_EFFECT_OPTS[LED_EFFECT_OPT_NUM] = {
    "呼吸", "渐变"
};
static const char *const LED_EFFECT_EN[LED_EFFECT_OPT_NUM] = {
    "BREATH", "GRADIENT"
};

/* ---- 开机行为（BOOT PAGE / START APP）----
 * 候选下标与 app_boot_cfg.h 的 APP_BOOT_PAGE_* / app_start_t **必须同序**，
 * 存的就是下标本身（协议/落盘值即候选下标）。 */
#define BOOTPAGE_OPT_NUM    (2)
static const char *const BOOTPAGE_OPTS[BOOTPAGE_OPT_NUM] = {
    "显示", "跳过"                              // 下标 0/1 == APP_BOOT_PAGE_SHOW/SKIP
};
#define STARTAPP_OPT_NUM    (APP_START_NUM)
static const char *const STARTAPP_OPTS[STARTAPP_OPT_NUM] = {
    "菜单", "上次", "图片", "模板", "时钟", "动图", "设置", "通行证", "卡包", "宠物"
};                                              // 顺序 == app_start_t

/* ---- app 参数行的候选值 ----
 * 值本身由归属 app 的 TLV 通道定义（TAG / 范围见 app_image.h、app_animation.h），
 * 这里只规定"界面上给几个档位"以及下标 ↔ 物理值的对照。 */
#define IMG_PLAY_OPT_NUM    (2)
static const char *const IMG_PLAY_OPTS[IMG_PLAY_OPT_NUM] = {
    "手动", "自动"                            // 下标 0/1 == APP_IMAGE_PLAY_MANUAL/AUTO
};
#define IMG_INT_OPT_NUM     (5)
static const char *const IMG_INT_OPTS[IMG_INT_OPT_NUM] = {
    "1分钟", "5分钟", "10分钟", "30分钟", "60分钟"
};
static const uint16_t IMG_INT_OPTS_MIN[IMG_INT_OPT_NUM] = {
    1, 5, 10, 30, 60                            // 分钟（参数范围 1~120）
};
#define ANIM_LOOP_OPT_NUM   (2)
static const char *const ANIM_LOOP_OPTS[ANIM_LOOP_OPT_NUM] = {
    "单个", "列表"                            // 下标 0/1 == APP_ANIM_PLAY_SINGLE/SEQ
};
#define ANIM_SPEED_OPT_NUM  (5)
static const char *const ANIM_SPEED_OPTS[ANIM_SPEED_OPT_NUM] = {
    "100毫秒", "200毫秒", "500毫秒", "1秒", "2秒"
};
static const uint16_t ANIM_SPEED_OPTS_MS[ANIM_SPEED_OPT_NUM] = {
    100, 200, 500, 1000, 2000                   // 每帧毫秒（参数范围 100~2000）
};
#if SYS_GB_ENABLE
/* ---- GB 渲染模式 ---- 下标 == APP_GB_RENDER_BINARY/COARSE/FINE
 * 依次是：原生二值化放大 / 先抖动后放大（粗网点）/ 先放大后抖动（细网点） */
#define GB_RENDER_OPT_NUM   (APP_GB_RENDER_NUM)
static const char *const GB_RENDER_OPTS[GB_RENDER_OPT_NUM] = {
    "二值化", "粗网点", "细网点"
};
static const char *const GB_RENDER_EN[GB_RENDER_OPT_NUM] = {
    "BINARY", "COARSE", "FINE"
};
#endif

/* 分节标题（行表里的 sec 即下标） */
static const char *const SEC_TITLES[] = {
    "设备", "系统参数", "应用参数"
};

/* 快照要经 ui_core_post 一次性下发，长度受命令负载上限约束 */
_Static_assert(sizeof(settings_snapshot_t) <= UI_CMD_DATA_MAX,
               "settings_snapshot_t exceeds ui cmd payload");

/* 列表总高：3 个分节标题（3 行标题 + 3 处 2px 间距） + 最多 20 行
   （NFC + 截图 + GB 渲染全在的 n16r8）。
   正文可用高度 = 720 - 状态栏 30 - 提示行 28 - 上下留白 36 = 626；
   列表从表头下方的 y=24 起，可用 602 —— 20 行共 597，余 5px 不会顶到提示行。
   行高由 29 收到 27；非满配机型行数更少（18/19 行），用 28 的行高仍有富余。 */
#define SET_LIST_H          (3 * (17 + 2) + SETTINGS_ROW_NUM * ROW_H)

/*********************************************************************
* TYPEDEFS
*/
typedef struct {
    uint8_t sec;        // 0=DEVICE 1=PARAMETERS（分节首行）
    const char *key;
    uint8_t kind;
    uint8_t field;      // 在 settings_snapshot_t 中的取值字段编号
} settings_row_t;

/* 字段编号（避免依赖结构体偏移，页面对快照只读） */
enum {
    F_BAT = 0, F_WIFI, F_BT, F_LED, F_LED_EFFECT, F_PANEL, F_STORAGE, F_FW, F_ABOUT,
    F_SLEEP, F_AUTOWAKE, F_WIFI_ON, F_BT_ON, F_NFC, F_WAKE_SEL, F_SLEEP_TIMEOUT,
    F_BOOT_PAGE, F_START_APP, F_LANGUAGE, F_SCREENSHOT,
    F_IMG_PLAY, F_IMG_INT, F_ANIM_LOOP, F_ANIM_SPEED,
#if SYS_GB_ENABLE
    F_GB_RENDER,
#endif
};

/* 行表。**顺序即显示顺序，下标即上报的行号。** */
static const settings_row_t ROWS[SETTINGS_ROW_NUM] = {
    { 0, "电量",         SET_KIND_BAR,    F_BAT        },
    { 0, "WiFi",         SET_KIND_TOGGLE, F_WIFI_ON    },
    { 0, "蓝牙",         SET_KIND_TOGGLE, F_BT_ON      },
#if (SYS_NFC_ENABLE == 1)
    { 0, "NFC",          SET_KIND_TOGGLE, F_NFC        },
#endif
    { 0, "指示灯",       SET_KIND_CYCLE,  F_LED        },
    { 0, "灯效",         SET_KIND_CYCLE,  F_LED_EFFECT },
    { 0, "关于",         SET_KIND_LINK,   F_ABOUT      },
    { 1, "开机画面",     SET_KIND_CYCLE,  F_BOOT_PAGE  },
    { 1, "启动应用",     SET_KIND_CYCLE,  F_START_APP  },
    { 1, "语言 / Language", SET_KIND_CYCLE, F_LANGUAGE },
#if CONFIG_ARK_SCREENSHOT
    { 1, "截图",         SET_KIND_TOGGLE, F_SCREENSHOT },
#endif
    { 1, "自动休眠",     SET_KIND_TOGGLE, F_SLEEP      },
    { 1, "定时唤醒",     SET_KIND_TOGGLE, F_AUTOWAKE   },
    { 1, "唤醒间隔",     SET_KIND_CYCLE,  F_WAKE_SEL   },
    { 1, "休眠时间",     SET_KIND_CYCLE,  F_SLEEP_TIMEOUT },
    { 2, "图片播放",     SET_KIND_CYCLE,  F_IMG_PLAY   },
    { 2, "图片间隔",     SET_KIND_CYCLE,  F_IMG_INT    },
    { 2, "动图播放",     SET_KIND_CYCLE,  F_ANIM_LOOP  },
    { 2, "动图速度",     SET_KIND_CYCLE,  F_ANIM_SPEED },
#if SYS_GB_ENABLE
    { 2, "GB 渲染",      SET_KIND_CYCLE,  F_GB_RENDER  },
#endif
};
static const char *const ROW_KEYS_EN[SETTINGS_ROW_NUM] = {
    "BATTERY", "WIFI", "BLUETOOTH",
#if (SYS_NFC_ENABLE == 1)
    "NFC",
#endif
    "LED", "LED EFFECT", "ABOUT",
    "BOOT PAGE", "START APP", "LANGUAGE",
#if CONFIG_ARK_SCREENSHOT
    "SCREENSHOT",
#endif
    "SLEEP MODE", "AUTO WAKE",
    "WAKE INTERVAL", "SLEEP TIMEOUT", "IMG PLAY", "IMG INTERVAL", "ANIM LOOP", "ANIM SPEED"
#if SYS_GB_ENABLE
    , "GB RENDER"
#endif
};
static const char *const WAKE_EN[] = {"10 MIN", "30 MIN", "60 MIN", "2 H", "6 H", "12 H", "24 H", "48 H"};
static const char *const START_EN[] = {"MENU", "LAST", "IMAGE", "TEMPLATE", "CLOCK", "ANIMATION", "SETTINGS", "PASS", "WALLET", "TAMAGO"};
static const char *const IMG_INT_EN[] = {"1 MIN", "5 MIN", "10 MIN", "30 MIN", "60 MIN"};
static const char *const SPEED_EN[] = {"100 MS", "200 MS", "500 MS", "1 S", "2 S"};
static const char *const SEC_EN[] = {"DEVICE", "PARAMETERS", "APP PARAMS"};

/*********************************************************************
 * LOCAL VARIABLES
 */
static lv_obj_t *m_rows[SETTINGS_ROW_NUM];
static lv_obj_t *m_row_key[SETTINGS_ROW_NUM];    // 键名标签（选中行要反白，否则黑底黑字看不见）
static lv_obj_t *m_row_fill[SETTINGS_ROW_NUM];   // 电量条填充块（仅 BATTERY 行非空）
static lv_obj_t *m_row_val[SETTINGS_ROW_NUM];    // 右侧取值标签
static lv_obj_t *m_row_tog[SETTINGS_ROW_NUM];    // 开关块
static lv_obj_t *m_row_ptr[SETTINGS_ROW_NUM];    // 选择指针（只读行恒隐藏）
static lv_obj_t *m_row_st[SETTINGS_ROW_NUM];     // 开关行左侧的状态文案（仅 WiFi/蓝牙行非空）
static lv_obj_t *m_row_idx_label = NULL;
static lv_obj_t *m_head_label = NULL;
static lv_obj_t *m_sec_label[3];

#if CONFIG_FILM_UI_INK
/** 分页结果：每页从第 first 行起连续显示 count 行（页首总带该节分节头） */
typedef struct {
    uint8_t first;
    uint8_t count;
} ink_page_t;

static lv_obj_t *m_row_pill[SETTINGS_ROW_NUM];   // 入口行描边药丸（仅「关于」）
static lv_obj_t *m_row_chev[SETTINGS_ROW_NUM];   // 循环取值行右箭头
static lv_obj_t *m_ink_card = NULL;              // 黄卡容器（卡局部坐标）
static lv_obj_t *m_ink_list = NULL;              // 当前页列表容器
static lv_obj_t *m_ink_title = NULL;             // 卡头大标题
static lv_obj_t *m_ink_idx = NULL;               // 行号 + 页码
static lv_obj_t *m_ink_hint = NULL;              // 卡外底部提示（随语言重建彩底）
static uint8_t m_ink_theme_live = 0;             // 彩底是否申请成功
static uint8_t m_ink_lang = 0xFF;                // 上次上屏的语言（切语言要重刷彩底）
static ink_page_t m_ink_pages[SETTINGS_ROW_NUM];
static uint8_t m_ink_page_num = 1;
static uint8_t m_ink_page = 0;
#endif

static app_shell_t m_shell;      // 顶部状态栏（数据复用设置快照，不额外往返）
static settings_snapshot_t m_snap;
/* 进页面时**不预选**：没有高亮条，第一次 UP/DOWN 才落到第一条可操作行 */
static uint8_t m_sel = SET_SEL_NONE;

/* ---- 「关于」弹窗（ui_task 创建/销毁；m_modal_active 供 app_task 的双击钩子判断） ---- */
#define ABOUT_ROW_NUM       (6)
static lv_obj_t *m_page_root;                 // 页面根容器，弹窗挂在这里
static lv_obj_t *m_modal;
static lv_obj_t *m_about_val[ABOUT_ROW_NUM];
static lv_obj_t *m_upd_btn;                   // 「检查更新」按钮
static lv_obj_t *m_upd_btn_label;
static lv_obj_t *m_upd_status;
static lv_obj_t *m_upd_track;
static lv_obj_t *m_upd_fill;
static lv_obj_t *m_modal_hint;
#if CONFIG_FILM_UI_INK
static lv_obj_t *m_upd_tag;                   // 「CI / OK / ERR」小标（仅 Ink）
static lv_obj_t *m_upd_tag_label;
#endif
static app_about_info_t m_about;
static app_update_status_t m_upd;
static atomic_uchar m_modal_active;

static const char *const ABOUT_KEYS_ZH[ABOUT_ROW_NUM] = {
    "屏幕", "存储", "固件", "硬件", "设备名称", "网络"
};
static const char *const ABOUT_KEYS_EN[ABOUT_ROW_NUM] = {
    "PANEL", "STORAGE", "FIRMWARE", "HARDWARE", "DEVICE", "NETWORK"
};

/*********************************************************************
 * LOCAL FUNCTIONS
 */
/**
 * @brief 周期 tick 钩子（ui_task 上下文）
 *
 * 本页的"状态栏数据"也来自设置快照，所以不能走 app_shell 的默认钩子
 * （那只会刷电量/WiFi/蓝牙三项，列表里的 BATTERY 行会不跟着变）。
 */
static void settings_tick_request(void)
{
    (void)app_manager_post_ui_msg(APP_UI_REQ_SETTINGS_SYNC, NULL, 0);
}

static void set_ui_create(lv_obj_t *root);
static void set_ui_destroy(void);
static void set_ui_on_key(input_press_type_t key);
static void set_ui_on_msg(uint32_t cmd, const void *data, uint8_t len);
static void settings_tick_request(void);
static void settings_on_event(const app_event_t *e);
static void set_modal_open(void);
static void set_modal_close(void);
static void settings_about_push(void);
static void settings_update_begin(void);
#if CONFIG_FILM_UI_INK
static void set_apply(void);
static void set_ink_apply(void);
static void set_ink_pages_build(void);
static uint8_t set_ink_page_of(uint8_t row);
static void set_ink_build_row(lv_obj_t *list, uint8_t idx, int32_t y);
static void set_ink_build_list(void);
static void set_ink_rebg(void);
static void set_ink_ui_create(lv_obj_t *root);
static void set_ink_modal_open(void);
#endif

static lv_obj_t *set_label(lv_obj_t *parent, const lv_font_t *font,
                           lv_color_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
    lv_label_set_text(l, txt);
    return l;
}

static int row_is_ro(uint8_t idx)
{
    return (ROWS[idx].kind == SET_KIND_BAR || ROWS[idx].kind == SET_KIND_TEXT);
}

/**
 * @brief 取某行当前显示文本（只读行给设备信息，可操作行给候选值）
 */
static const char *row_text(uint8_t idx)
{
    static char storage_text[24];

    switch(ROWS[idx].field)
    {
    case F_BAT:        return m_snap.bat;
    case F_WIFI_ON:    return !m_snap.wifi_on ? app_text("已关闭", "Off") :
                              (m_snap.wifi_conn ? app_text("已连接", "Connected") : app_text("未连接", "Idle"));
    case F_BT_ON:      return !m_snap.bt_on ? app_text("已关闭", "Off") :
                              (m_snap.bt_conn ? app_text("已连接", "Connected") : app_text("等待连接", "Waiting"));
#if (SYS_NFC_ENABLE == 1)
    case F_NFC:        return !m_snap.nfc_on ? app_text("已关闭", "Off") :
                              (m_snap.nfc_emu ? app_text("模拟中", "Emulating") : app_text("无卡", "No card"));
#endif
    case F_ABOUT:      return ">";
    case F_PANEL:      return m_snap.panel;
    case F_STORAGE:
    {
        unsigned count;
        if(sscanf(m_snap.storage, "%u FILM", &count) == 1)
        {
            (void)snprintf(storage_text, sizeof(storage_text), app_text("%u 张", "%u films"), count);
            return storage_text;
        }
        return app_text("未插卡", "No SD");
    }
    case F_FW:         return m_snap.fw;
    case F_WAKE_SEL:   return app_text(WAKE_OPTS[m_snap.wake_sel % WAKE_OPT_NUM], WAKE_EN[m_snap.wake_sel % WAKE_OPT_NUM]);
    case F_SLEEP_TIMEOUT: return app_text(SLEEP_TO_OPTS[m_snap.sleep_timeout_sel % SLEEP_TO_OPT_NUM],
                                          SLEEP_TO_EN[m_snap.sleep_timeout_sel % SLEEP_TO_OPT_NUM]);
    case F_BOOT_PAGE:  return app_text(BOOTPAGE_OPTS[m_snap.boot_page_sel % BOOTPAGE_OPT_NUM],
                                  m_snap.boot_page_sel ? "SKIP" : "SHOW");
    case F_START_APP:  return app_text(STARTAPP_OPTS[m_snap.start_app_sel % STARTAPP_OPT_NUM], START_EN[m_snap.start_app_sel % STARTAPP_OPT_NUM]);
    case F_LANGUAGE:   return m_snap.language_sel ? "English" : "简体中文";
    case F_SCREENSHOT: return m_snap.screenshot_on ? app_text("开", "ON") : app_text("关", "OFF");
    case F_LED:        return app_text(LED_OPTS[m_snap.led_mode_sel % LED_OPT_NUM], LED_EN[m_snap.led_mode_sel % LED_OPT_NUM]);
    case F_LED_EFFECT: return app_text(LED_EFFECT_OPTS[m_snap.led_effect_sel % LED_EFFECT_OPT_NUM],
                                       LED_EFFECT_EN[m_snap.led_effect_sel % LED_EFFECT_OPT_NUM]);
    case F_IMG_PLAY:   return app_text(IMG_PLAY_OPTS[m_snap.img_play_sel % IMG_PLAY_OPT_NUM], m_snap.img_play_sel ? "AUTO" : "MANUAL");
    case F_IMG_INT:    return app_text(IMG_INT_OPTS[m_snap.img_interval_sel % IMG_INT_OPT_NUM], IMG_INT_EN[m_snap.img_interval_sel % IMG_INT_OPT_NUM]);
    case F_ANIM_LOOP:  return app_text(ANIM_LOOP_OPTS[m_snap.anim_loop_sel % ANIM_LOOP_OPT_NUM], m_snap.anim_loop_sel ? "LIST" : "SINGLE");
    case F_ANIM_SPEED: return app_text(ANIM_SPEED_OPTS[m_snap.anim_speed_sel % ANIM_SPEED_OPT_NUM], SPEED_EN[m_snap.anim_speed_sel % ANIM_SPEED_OPT_NUM]);
#if SYS_GB_ENABLE
    case F_GB_RENDER:  return app_text(GB_RENDER_OPTS[m_snap.gb_render_sel % GB_RENDER_OPT_NUM],
                                       GB_RENDER_EN[m_snap.gb_render_sel % GB_RENDER_OPT_NUM]);
#endif
    default:           return "";
    }
}

static uint8_t row_on(uint8_t idx)
{
    switch(ROWS[idx].field)
    {
    case F_WIFI_ON:  return m_snap.wifi_on;
    case F_BT_ON:    return m_snap.bt_on;
#if (SYS_NFC_ENABLE == 1)
    case F_NFC:      return m_snap.nfc_on;
#endif
    case F_SLEEP:    return m_snap.sleep_mode;
    case F_AUTOWAKE: return m_snap.sleep_auto;
    case F_SCREENSHOT: return m_snap.screenshot_on;
    default:         return 0;
    }
}

/**
 * @brief 在候选值表里反查下标（设备侧存的是物理量，页面用的是候选下标）
 */
static uint8_t idx_of_u16(const uint16_t *tab, uint8_t num, uint16_t v)
{
    uint8_t i;

    for(i = 0; i < num; i++)
    {
        if(tab[i] == v)
        {
            return i;
        }
    }
    return 0;   // 不在候选表内（如手机侧下发过任意值）：显示为第一项
}

/* ---- 设置页持久化参数（app4 槽位）----
   自动休眠超时只存一份"候选下标"。不放进 ServiceParam_Def_t —— 改它的布局会
   触发整体参数重置，连带清掉 WiFi 配网与时区。 */
#define SET_CFG_VER         (2)     // v2 增加 LED 亮度；v1 只有休眠超时下标
#define SET_CFG_VER_V1      (1)
typedef struct {
    uint8_t sleep_timeout_sel;
    uint8_t led_brightness;     // 1~100（%）
} settings_cfg_t;
static settings_cfg_t m_cfg;
static uint8_t m_cfg_loaded = 0;

static settings_cfg_t *settings_cfg_get(void)
{
    if(!m_cfg_loaded)
    {
        uint8_t v1_sel = SLEEP_TO_DEFAULT;

        m_cfg_loaded = 1;
        m_cfg.sleep_timeout_sel = SLEEP_TO_DEFAULT;
        m_cfg.led_brightness = 10;      // 实际 WS2812 亮度上限（%），10 保持原观感
        if(service_param_app_load(SERVICE_PARAM_APP_ID_SETTINGS, &m_cfg,
                                  (uint16_t)sizeof(m_cfg), SET_CFG_VER) != 0)
        {
            /* 旧版（只有休眠超时 1 字节）迁移 */
            if(service_param_app_load(SERVICE_PARAM_APP_ID_SETTINGS, &v1_sel,
                                      (uint16_t)sizeof(v1_sel), SET_CFG_VER_V1) == 0)
            {
                m_cfg.sleep_timeout_sel = v1_sel;
            }
        }
        if(m_cfg.sleep_timeout_sel >= SLEEP_TO_OPT_NUM)
        {
            m_cfg.sleep_timeout_sel = SLEEP_TO_DEFAULT;
        }
        if(m_cfg.led_brightness < 1 || m_cfg.led_brightness > 100)
        {
            m_cfg.led_brightness = 10;
        }
    }
    return &m_cfg;
}

static void settings_cfg_save(void)
{
    (void)service_param_app_save(SERVICE_PARAM_APP_ID_SETTINGS, &m_cfg,
                                 (uint16_t)sizeof(m_cfg), SET_CFG_VER);
}

/**
 * @brief 载入持久化参数并应用到 monitor（app 层初始化时调用）
 *
 * 必须在首次自动休眠判断之前生效；放在 film_app_init 里（见 app_init.c）。
 */
void app_settings_init(void)
{
    settings_cfg_t *cfg = settings_cfg_get();

    service_monitor_set_auto_sleep_timeout(SLEEP_TO_OPTS_SEC[cfg->sleep_timeout_sel % SLEEP_TO_OPT_NUM]);
    service_monitor_set_led_brightness(cfg->led_brightness);
}

/**
 * @brief 从 TLV 列表里取一个 1B / 2B 字段（没有或长度不符时给回落值）
 */
static uint8_t tlv_get_u8(const uint8_t *tlv, uint8_t len, uint8_t tag, uint8_t fallback)
{
    uint8_t off = 0;
    app_tlv_t item;

    while(app_tlv_next(tlv, len, &off, &item))
    {
        if((item.tag == tag) && (item.len == 1))
        {
            return item.val[0];
        }
    }
    return fallback;
}

static uint16_t tlv_get_u16(const uint8_t *tlv, uint8_t len, uint8_t tag, uint16_t fallback)
{
    uint8_t off = 0;
    app_tlv_t item;

    while(app_tlv_next(tlv, len, &off, &item))
    {
        if((item.tag == tag) && (item.len == 2))
        {
            return app_tlv_be16(item.val);
        }
    }
    return fallback;
}

/* TLV 组包：3 字节 RGB（R,G,B） */
static uint8_t settings_tlv_put_rgb(uint8_t *out, uint8_t tag, uint32_t rgb)
{
    out[0] = tag;
    out[1] = 3;
    out[2] = (uint8_t)(rgb >> 16);
    out[3] = (uint8_t)(rgb >> 8);
    out[4] = (uint8_t)rgb;
    return 5;
}

/**
 * @brief BLE 系统设置通道写入（app_task 上下文）
 *
 * 只处理本固件拥有的项；未知 TAG 跳过。值域非法时忽略该项，不影响同一包里其它项。
 */
void app_settings_ble_set(const uint8_t *tlv, uint8_t len)
{
    uint8_t off = 0;
    uint8_t led_changed = 0;
    uint8_t led_preview = 0;
    app_tlv_t item;
    settings_cfg_t *cfg = settings_cfg_get();

    while(app_tlv_next(tlv, len, &off, &item))
    {
        switch(item.tag)
        {
        case BLE_SETTINGS_TAG_SLEEP_TIMEOUT:
            if(item.len == 2)
            {
                uint16_t sec = app_tlv_be16(item.val);
                uint8_t i;

                for(i = 0; i < SLEEP_TO_OPT_NUM; i++)
                {
                    if(SLEEP_TO_OPTS_SEC[i] == sec)
                    {
                        cfg->sleep_timeout_sel = i;
                        settings_cfg_save();
                        service_monitor_set_auto_sleep_timeout(sec);
                        break;
                    }
                }
            }
            break;

        case BLE_SETTINGS_TAG_LED_BRIGHTNESS:
            if(item.len == 1 && item.val[0] >= 1 && item.val[0] <= 100)
            {
                cfg->led_brightness = item.val[0];
                settings_cfg_save();
                service_monitor_set_led_brightness(item.val[0]);
            }
            break;

        case BLE_SETTINGS_TAG_LED_MODE:
            if(item.len == 1 && item.val[0] < SERVICE_LED_MODE_NUM)
            {
                g_service_param.sys.led_mode = item.val[0];
                service_param_save();
                led_changed = 1;
            }
            break;

        case BLE_SETTINGS_TAG_LED_EFFECT:
            if(item.len == 1 && item.val[0] < SERVICE_LED_EFFECT_NUM)
            {
                service_led_cfg_set_effect(item.val[0]);
                led_changed = 1;
                led_preview = 1;
            }
            break;

        case BLE_SETTINGS_TAG_LED_BREATH_COLOR:
            if(item.len == 3)
            {
                service_led_cfg_set_breath_color(((uint32_t)item.val[0] << 16) |
                                                 ((uint32_t)item.val[1] << 8) | item.val[2]);
                led_changed = 1;
                led_preview = 1;
            }
            break;

        case BLE_SETTINGS_TAG_LED_RAINBOW_COLOR:
            if(item.len == 3)
            {
                service_led_cfg_set_rainbow_color(((uint32_t)item.val[0] << 16) |
                                                  ((uint32_t)item.val[1] << 8) | item.val[2]);
                led_changed = 1;
                led_preview = 1;
            }
            break;

        case BLE_SETTINGS_TAG_LANGUAGE:
            if(item.len == 1 && item.val[0] <= APP_LANGUAGE_EN)
            {
                app_language_set(item.val[0]);
            }
            break;

        case BLE_SETTINGS_TAG_BOOT_PAGE:
            if(item.len == 1 && item.val[0] <= APP_BOOT_PAGE_SKIP)
            {
                app_boot_cfg_set(item.val[0], app_boot_cfg_get()->start_app);
            }
            break;

        case BLE_SETTINGS_TAG_START_APP:
            if(item.len == 1 && item.val[0] < APP_START_NUM)
            {
                app_boot_cfg_set(app_boot_cfg_get()->boot_page, item.val[0]);
            }
            break;

#if CONFIG_ARK_SCREENSHOT
        case BLE_SETTINGS_TAG_SCREENSHOT:
            if(item.len == 1 && item.val[0] <= 1)
            {
                app_screenshot_set(item.val[0]);
            }
            break;
#endif

#if (SYS_NFC_ENABLE == 1)
        case BLE_SETTINGS_TAG_NFC:
            if(item.len == 1 && item.val[0] <= 1)
            {
                app_wallet_set_nfc_enabled(item.val[0]);
            }
            break;
#endif

        case BLE_SETTINGS_TAG_BT:
            if(item.len == 1 && item.val[0] <= 1)
            {
                service_ble_apply_enable(item.val[0]);
                service_param_save();
            }
            break;

        case BLE_SETTINGS_TAG_WIFI:
            if(item.len == 1 && item.val[0] <= 1)
            {
                g_service_param.network.wifi_enable = item.val[0];
                service_param_save();
                if(item.val[0])
                {
                    service_wifi_init();
                }
                else
                {
                    service_wifi_disconnect();
                    service_wifi_deinit();
                }
            }
            break;

        case BLE_SETTINGS_TAG_SLEEP_MODE:
            if(item.len == 1 && item.val[0] <= 1)
            {
                g_service_param.sleep.sleep_mode = item.val[0];
                service_param_save();
            }
            break;

        case BLE_SETTINGS_TAG_AUTO_WAKE:
            if(item.len == 1 && item.val[0] <= 1)
            {
                g_service_param.sleep.sleep_auto = item.val[0];
                service_param_save();
            }
            break;

        case BLE_SETTINGS_TAG_WAKE_INTERVAL:
            if(item.len == 2)
            {
                uint16_t min = app_tlv_be16(item.val);

                if(min >= 10 && min <= 2880)
                {
                    g_service_param.sleep.sleep_time = min;
                    service_param_save();
                }
            }
            break;

        default:
            break;
        }
    }

    if(led_changed)
    {
        service_led_cfg_save();
    }
    if(led_preview)
    {
        service_monitor_led_preview();
    }
    else if(led_changed)
    {
        service_monitor_led_notify();
    }
}

/**
 * @brief 组当前设置快照 TLV（app_task 上下文）
 */
uint8_t app_settings_ble_get(uint8_t *out, uint8_t max)
{
    uint8_t n = 0;
    settings_cfg_t *cfg = settings_cfg_get();

#define SETTINGS_PUT_U8(tag, value)                                            \
    do {                                                                       \
        if((uint16_t)n + 3u > max) { return n; }                               \
        n = (uint8_t)(n + app_tlv_put_u8(&out[n], (tag), (uint8_t)(value)));   \
    } while(0)
#define SETTINGS_PUT_U16(tag, value)                                           \
    do {                                                                       \
        if((uint16_t)n + 4u > max) { return n; }                               \
        n = (uint8_t)(n + app_tlv_put_u16(&out[n], (tag), (uint16_t)(value))); \
    } while(0)
#define SETTINGS_PUT_RGB(tag, value)                                           \
    do {                                                                       \
        if((uint16_t)n + 5u > max) { return n; }                               \
        n = (uint8_t)(n + settings_tlv_put_rgb(&out[n], (tag), (uint32_t)(value))); \
    } while(0)

    SETTINGS_PUT_U16(BLE_SETTINGS_TAG_SLEEP_TIMEOUT,
                     SLEEP_TO_OPTS_SEC[cfg->sleep_timeout_sel % SLEEP_TO_OPT_NUM]);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_LED_BRIGHTNESS, cfg->led_brightness);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_LED_MODE, g_service_param.sys.led_mode);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_LED_EFFECT, g_service_param_led_cfg.effect);
    SETTINGS_PUT_RGB(BLE_SETTINGS_TAG_LED_BREATH_COLOR, g_service_param_led_cfg.breath_color);
    SETTINGS_PUT_RGB(BLE_SETTINGS_TAG_LED_RAINBOW_COLOR, g_service_param_led_cfg.rainbow_color);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_LANGUAGE, app_language_get());
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_BOOT_PAGE, app_boot_cfg_get()->boot_page);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_START_APP, app_boot_cfg_get()->start_app);
#if CONFIG_ARK_SCREENSHOT
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_SCREENSHOT, app_screenshot_enabled());
#endif
#if (SYS_NFC_ENABLE == 1)
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_NFC, app_wallet_nfc_enabled());
#endif
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_BT, g_service_param.ble.ble_enable ? 1 : 0);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_WIFI, g_service_param.network.wifi_enable ? 1 : 0);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_SLEEP_MODE, g_service_param.sleep.sleep_mode ? 1 : 0);
    SETTINGS_PUT_U8(BLE_SETTINGS_TAG_AUTO_WAKE, g_service_param.sleep.sleep_auto ? 1 : 0);
    SETTINGS_PUT_U16(BLE_SETTINGS_TAG_WAKE_INTERVAL, g_service_param.sleep.sleep_time);

#undef SETTINGS_PUT_U8
#undef SETTINGS_PUT_U16
#undef SETTINGS_PUT_RGB
    return n;
}

/**
 * @brief 读回归属 app 的参数，换算成候选下标（app_task 上下文）
 *
 * 走 app_manager_param_get —— 与 BLE 参数查询（0x46 / 0x4A）同一套 TLV，
 * 不直接碰 app 内部状态；目标 app 从未进入过时，该接口内部会先载入/套默认值。
 */
static void settings_app_params_pull(void)
{
    uint8_t tlv[32];
    uint8_t n;

    n = app_manager_param_get((uint8_t)APP_ID_IMAGE, tlv, (uint8_t)sizeof(tlv));
    m_snap.img_play_sel = (tlv_get_u8(tlv, n, APP_IMAGE_TAG_PLAY_MODE, APP_IMAGE_PLAY_MANUAL) != 0) ? 1 : 0;
    m_snap.img_interval_sel = idx_of_u16(IMG_INT_OPTS_MIN, IMG_INT_OPT_NUM,
                                         tlv_get_u16(tlv, n, APP_IMAGE_TAG_INTERVAL, IMG_INT_OPTS_MIN[0]));

    n = app_manager_param_get((uint8_t)APP_ID_ANIMATION, tlv, (uint8_t)sizeof(tlv));
    m_snap.anim_loop_sel = (tlv_get_u8(tlv, n, APP_ANIM_TAG_PLAY_MODE, APP_ANIM_PLAY_SINGLE) != 0) ? 1 : 0;
    m_snap.anim_speed_sel = idx_of_u16(ANIM_SPEED_OPTS_MS, ANIM_SPEED_OPT_NUM,
                                       tlv_get_u16(tlv, n, APP_ANIM_TAG_FRAME_MS, ANIM_SPEED_OPTS_MS[1]));
#if SYS_GB_ENABLE
    n = app_manager_param_get((uint8_t)APP_ID_GB, tlv, (uint8_t)sizeof(tlv));
    m_snap.gb_render_sel = (uint8_t)(tlv_get_u8(tlv, n, APP_GB_TAG_RENDER_MODE,
                                                APP_GB_RENDER_BINARY) % GB_RENDER_OPT_NUM);
#endif
}

/**
 * @brief 采集一次设备状态快照（app_task 上下文）
 *
 * 只读各服务/驱动，无副作用。**页面侧不得直接读这些接口**：它们没有跨任务
 * 保证，ui_task 与各服务任务并发访问会取到撕裂值。
 */
static void settings_snapshot_pull(void)
{
    int level = hal_bat_get_percent();
    uint16_t panel_w = (uint16_t)EPD_WIDTH;
    uint16_t panel_h = (uint16_t)EPD_HEIGHT;
    uint8_t  panel_id = (uint8_t)EPD_PANEL_ID;
    uint8_t  pct;

    if(level < 0)
    {
        level = 0;
    }
    if(level > 100)
    {
        level = 100;
    }
    pct = (uint8_t)level;

    /* 格式化前先把取值收敛到窄类型：GCC 按 int 全域推演 %d 时会判为可能截断
       （-Wformat-truncation 在本工程是错误级），窄类型的值域编译器是确定的 */
    m_snap.bat_pct = pct;
    snprintf(m_snap.bat, sizeof(m_snap.bat), "%u%%", (unsigned)pct);

    m_snap.wifi_on = g_service_param.network.wifi_enable ? 1 : 0;
    m_snap.bt_on   = g_service_param.ble.ble_enable ? 1 : 0;
#if (SYS_NFC_ENABLE == 1)
    m_snap.nfc_on  = app_wallet_nfc_enabled();
    m_snap.nfc_emu = app_wallet_emu_active();
#else
    m_snap.nfc_on  = 0;
    m_snap.nfc_emu = 0;
#endif
    m_snap.wifi_conn = (m_snap.wifi_on && service_wifi_get_connect_status()) ? 1 : 0;
    m_snap.bt_conn   = (m_snap.bt_on && service_ble_gatts_get_connect()) ? 1 : 0;
    snprintf(m_snap.wifi, sizeof(m_snap.wifi), "%s",
             m_snap.wifi_on ? (m_snap.wifi_conn ? "CONNECTED" : "IDLE") : "OFF");
    snprintf(m_snap.bt, sizeof(m_snap.bt), "%s",
             m_snap.bt_on ? (m_snap.bt_conn ? "CONNECTED" : "ADVERTISING") : "OFF");

    snprintf(m_snap.panel, sizeof(m_snap.panel), "E6 %ux%u ID%02X",
             (unsigned)panel_w, (unsigned)panel_h, (unsigned)panel_id);
    if(hal_sd_get_status() == SD_MOUNT)
    {
        snprintf(m_snap.storage, sizeof(m_snap.storage), "%u FILM", (unsigned)service_file_get_count());
    }
    else
    {
        snprintf(m_snap.storage, sizeof(m_snap.storage), "NO SD");
    }
    snprintf(m_snap.fw, sizeof(m_snap.fw), "%s", SYS_FIRMWARE_VERSION);

    m_snap.sleep_mode = g_service_param.sleep.sleep_mode ? 1 : 0;
    m_snap.sleep_auto = g_service_param.sleep.sleep_auto ? 1 : 0;
    m_snap.led_mode_sel = g_service_param.sys.led_mode % LED_OPT_NUM;
    m_snap.led_effect_sel = g_service_param_led_cfg.effect % LED_EFFECT_OPT_NUM;
    m_snap.wake_sel   = idx_of_u16(WAKE_OPTS_MIN, WAKE_OPT_NUM, g_service_param.sleep.sleep_time);
    m_snap.sleep_timeout_sel = settings_cfg_get()->sleep_timeout_sel % SLEEP_TO_OPT_NUM;

    /* 开机行为（app 层参数，存在 app7 槽位）：下标即存盘值，直接取 */
    m_snap.boot_page_sel = app_boot_cfg_get()->boot_page % BOOTPAGE_OPT_NUM;
    m_snap.start_app_sel = app_boot_cfg_get()->start_app % STARTAPP_OPT_NUM;
    m_snap.language_sel = app_language_get();
    m_snap.screenshot_on = app_screenshot_enabled();

    /* app 参数不在 service_param 里，走归属 app 的参数通道读回 */
    settings_app_params_pull();
}

/**
 * @brief 写一条 app 参数（TLV）到归属 app
 *
 * 只负责组帧 + 转交；落盘与"是否立刻刷屏"都由 app_manager / 归属 app 决定
 * （见 app_manager_param_set）。
 */
static void app_param_put_u8(uint8_t app_id, uint8_t tag, uint8_t v)
{
    uint8_t tlv[4];
    uint8_t n = app_tlv_put_u8(tlv, tag, v);

    app_manager_param_set(app_id, tlv, n);
}

static void app_param_put_u16(uint8_t app_id, uint8_t tag, uint16_t v)
{
    uint8_t tlv[4];
    uint8_t n = app_tlv_put_u16(tlv, tag, v);

    app_manager_param_set(app_id, tlv, n);
}

/**
 * @brief 落地一条页面改动（app_task 上下文）
 *
 * 值先校验再写：页面只上报"行号 + 候选下标"，行号/值都可能因版本不匹配而越界。
 * WiFi 开关与 BLE 通道设置走同一条路径（置参数 + 落盘 + 起停协议栈）；
 * app 参数则转交给归属 app 自己的参数通道。
 */
static void settings_apply(uint8_t row, uint8_t value)
{
    if(row >= SETTINGS_ROW_NUM)
    {
        return;
    }

    switch(ROWS[row].field)
    {
    case F_WIFI_ON:
        if(value > 1) { return; }
        g_service_param.network.wifi_enable = value;
        service_param_save();
        if(value)
        {
            service_wifi_init();
        }
        else
        {
            service_wifi_disconnect();
            service_wifi_deinit();
        }
        break;

    case F_BT_ON:
        if(value > 1) { return; }
        /* 与 WiFi 同一套语义：置参数 + 立刻起停协议栈（不再等重启） */
        service_ble_apply_enable(value);
        service_param_save();
        break;

#if (SYS_NFC_ENABLE == 1)
    /* NFC 总开关：落盘 + 立即起停模拟（开关/卡库状态由卡包模块内部校验） */
    case F_NFC:
        if(value > 1) { return; }
        app_wallet_set_nfc_enabled(value);
        break;
#endif

    /* LED 模式：落参数后立即让 monitor 重新评估（最迟 500ms，主动通知可即时生效） */
    case F_LED:
        if(value >= LED_OPT_NUM) { return; }
        g_service_param.sys.led_mode = value;
        service_param_save();
        service_monitor_led_notify();
        break;

    case F_LED_EFFECT:
        if(value >= LED_EFFECT_OPT_NUM) { return; }
        service_led_cfg_set_effect(value);
        service_led_cfg_save();
        service_monitor_led_preview();
        break;

    case F_SLEEP:
        if(value > 1) { return; }
        g_service_param.sleep.sleep_mode = value;
        service_param_save();
        break;

    case F_AUTOWAKE:
        if(value > 1) { return; }
        g_service_param.sleep.sleep_auto = value;
        service_param_save();
        break;

    case F_WAKE_SEL:
        if(value >= WAKE_OPT_NUM) { return; }
        g_service_param.sleep.sleep_time = WAKE_OPTS_MIN[value];
        service_param_save();
        break;

    case F_SLEEP_TIMEOUT:
        if(value >= SLEEP_TO_OPT_NUM) { return; }
        settings_cfg_get()->sleep_timeout_sel = value;
        settings_cfg_save();
        service_monitor_set_auto_sleep_timeout(SLEEP_TO_OPTS_SEC[value]);
        break;

    /* ---- 开机行为：两个字段一起写（本行只带一个值，另一个保持当前） ---- */
    case F_BOOT_PAGE:
        if(value >= BOOTPAGE_OPT_NUM) { return; }
        app_boot_cfg_set(value, app_boot_cfg_get()->start_app);
        break;

    case F_START_APP:
        if(value >= STARTAPP_OPT_NUM) { return; }
        app_boot_cfg_set(app_boot_cfg_get()->boot_page, value);
        break;
    case F_LANGUAGE:
        if(value > APP_LANGUAGE_EN) { return; }
        app_language_set(value);
        break;
#if CONFIG_ARK_SCREENSHOT
    case F_SCREENSHOT:
        if(value > 1) { return; }
        app_screenshot_set(value);
        break;
#endif

    /* ---- app 参数：转交归属 app 的参数通道（TAG/范围由 app 自己的头文件定） ---- */
    case F_IMG_PLAY:
        if(value >= IMG_PLAY_OPT_NUM) { return; }
        app_param_put_u8((uint8_t)APP_ID_IMAGE, APP_IMAGE_TAG_PLAY_MODE, value);
        break;

    case F_IMG_INT:
        if(value >= IMG_INT_OPT_NUM) { return; }
        app_param_put_u16((uint8_t)APP_ID_IMAGE, APP_IMAGE_TAG_INTERVAL, IMG_INT_OPTS_MIN[value]);
        break;

    case F_ANIM_LOOP:
        if(value >= ANIM_LOOP_OPT_NUM) { return; }
        app_param_put_u8((uint8_t)APP_ID_ANIMATION, APP_ANIM_TAG_PLAY_MODE, value);
        break;

    case F_ANIM_SPEED:
        if(value >= ANIM_SPEED_OPT_NUM) { return; }
        app_param_put_u16((uint8_t)APP_ID_ANIMATION, APP_ANIM_TAG_FRAME_MS, ANIM_SPEED_OPTS_MS[value]);
        break;

#if SYS_GB_ENABLE
    case F_GB_RENDER:
        if(value >= GB_RENDER_OPT_NUM) { return; }
        app_param_put_u8((uint8_t)APP_ID_GB, APP_GB_TAG_RENDER_MODE, value);
        break;
#endif

    default:
        return;   // 只读行不接受写入
    }

    sys_logi(APP_SET_TAG, "apply row=%u(%s) value=%u",
             (unsigned)row, ROWS[row].key, (unsigned)value);
}

/**
 * @brief 把当前快照下发给页面（下行动作，只投递不渲染）
 *
 * 带去重：页面侧每 10s 会要一次（见 app_shell_start_tick），但设置页的快照里
 * 真正会变的只有电量/连接状态这几个字节 —— 值没变就不下发，否则 set_apply()
 * 会无条件重写一堆控件，每 10s 白刷一整帧电子纸。
 *
 * @param force 1 = 忽略去重（页面刚建好、或刚 APPLY 完，必须给一帧真实值）
 */
static void settings_snapshot_push(uint8_t force)
{
    static settings_snapshot_t s_last;
    static uint8_t s_last_valid = 0;

    settings_snapshot_pull();

    if(!force && s_last_valid && (memcmp(&s_last, &m_snap, sizeof(m_snap)) == 0))
    {
        return;
    }
    memcpy(&s_last, &m_snap, sizeof(s_last));
    s_last_valid = 1;

    (void)ui_core_post(APP_UI_MSG_SETTINGS_SNAPSHOT, &m_snap, (uint8_t)sizeof(m_snap));
}

static const char *hw_short_name(const char *target_id)
{
    if(target_id != NULL && strstr(target_id, "n16r8") != NULL)
    {
        return "N16R8";
    }
    return "N4R2";
}

/**
 * @brief 采集「关于」弹窗信息并回投页面（app_task 上下文）
 */
static void settings_about_push(void)
{
    app_about_info_t info;
    SysHwInfo_t hw;
    const char *name;

    memset(&info, 0, sizeof(info));

    settings_snapshot_pull();
    strlcpy(info.panel, m_snap.panel, sizeof(info.panel));
    strlcpy(info.fw, SYS_FIRMWARE_VERSION, sizeof(info.fw));

    if(hal_sd_get_status() == SD_MOUNT)
    {
        uint64_t total = 0;
        uint64_t free_bytes = 0;
        unsigned count = (unsigned)service_file_get_count();

        if(hal_sd_get_space(&total, &free_bytes) == 0)
        {
            (void)snprintf(info.storage, sizeof(info.storage), "%u FILM / %uM FREE",
                           count, (unsigned)(free_bytes >> 20));
        }
        else
        {
            (void)snprintf(info.storage, sizeof(info.storage), "%u FILM", count);
        }
    }
    else
    {
        (void)snprintf(info.storage, sizeof(info.storage), "NO SD");
    }

    sys_hw_get_info(&hw);
    (void)snprintf(info.hw, sizeof(info.hw), "%s %s", SYS_HAREWARE_VERSION, hw_short_name(hw.target_id));

    name = service_ble_device_name_get();
    if(name != NULL)
    {
        strlcpy(info.dev, name, sizeof(info.dev));
    }

    if(!g_service_param.network.wifi_enable)
    {
        strlcpy(info.net, app_text("WiFi 已关闭", "WiFi OFF"), sizeof(info.net));
    }
    else if(!service_wifi_get_connect_status())
    {
        strlcpy(info.net, app_text("WiFi 未连接", "WiFi IDLE"), sizeof(info.net));
    }
    else if(hal_wifi_get_ip(info.net, sizeof(info.net)) != ESP_OK)
    {
        strlcpy(info.net, "NO IP", sizeof(info.net));
    }

    (void)ui_core_post(APP_UI_MSG_ABOUT_INFO, &info, (uint8_t)sizeof(info));
}

static void settings_update_post(const app_update_status_t *st)
{
    (void)ui_core_post(APP_UI_MSG_UPDATE_STATUS, st, (uint8_t)sizeof(*st));
}

/* service_update 的回调运行在升级任务里，只做一次非阻塞投递 */
static void settings_update_notify(const service_update_status_t *s)
{
    app_update_status_t st;

    memset(&st, 0, sizeof(st));
    st.state = s->state;
    st.progress = s->progress;
    st.error = s->error;
    strlcpy(st.version, s->version, sizeof(st.version));
    settings_update_post(&st);
}

/**
 * @brief 检查更新：先判 WiFi，再交给 service_update（app_task 上下文）
 */
static void settings_update_begin(void)
{
    app_update_status_t st;

    memset(&st, 0, sizeof(st));
    st.state = SERVICE_UPDATE_ERROR;

    if(service_update_busy())
    {
        st.error = SERVICE_UPDATE_ERR_BUSY;
        settings_update_post(&st);
        return;
    }

    if(!g_service_param.network.wifi_enable)
    {
        st.error = SERVICE_UPDATE_ERR_WIFI_OFF;
        settings_update_post(&st);
        return;
    }
    if(!service_wifi_get_connect_status())
    {
        st.error = SERVICE_UPDATE_ERR_WIFI_CONN;
        settings_update_post(&st);
        return;
    }
    if(g_service_param.network.wifi_ssid[0] == '\0')
    {
        st.error = SERVICE_UPDATE_ERR_NO_CRED;
        settings_update_post(&st);
        return;
    }

    st.state = SERVICE_UPDATE_CHECKING;
    settings_update_post(&st);

    {
        int r = service_update_check_start(g_service_param.network.wifi_ssid,
                                           g_service_param.network.wifi_password,
                                           settings_update_notify);

        if(r != 0)
        {
            st.state = SERVICE_UPDATE_ERROR;
            st.error = (r == 1) ? SERVICE_UPDATE_ERR_BUSY : SERVICE_UPDATE_ERR_OTA;
            settings_update_post(&st);
        }
    }
}

/* 双击 / BACK 先问弹窗：打开时只关弹窗，不退回主菜单（app_task 上下文） */
static bool settings_modal_on_double(void)
{
    if(!atomic_load(&m_modal_active))
    {
        return false;
    }
    (void)ui_core_post(APP_UI_MSG_MODAL_CLOSE, NULL, 0);
    return true;
}

static bool settings_modal_on_back(void)
{
    return settings_modal_on_double();
}

/**
 * @brief 设置 app 的事件处理（app_task 上下文）
 *
 * 只处理页面发来的上行请求；其余事件（BLE/网络）本 app 不关心。
 */
static void settings_on_event(const app_event_t *e)
{
    if(e->type != APP_EVT_UI_MSG)
    {
        return;
    }

    if(e->cmd == APP_UI_REQ_SETTINGS_SYNC)
    {
        /* 页面刚建好 / 周期 tick：给首帧真实值。去重由 settings_snapshot_push 负责，
           所以周期请求不会造成无谓刷屏。 */
        settings_snapshot_push(0);
        return;
    }

    if(e->cmd == APP_UI_REQ_SETTINGS_APPLY && e->len >= 2)
    {
        settings_apply(e->payload[0], e->payload[1]);
        /* 回刷以设备侧真实值为准：如 WiFi 打开后状态文案由 OFF 变 IDLE。
           这里 force=1：刚改完必须回投一帧，否则"改回原值"这类操作会因为
           去重被吞掉，页面停在乐观更新的结果上。 */
        settings_snapshot_push(1);
        return;
    }

    if(e->cmd == APP_UI_REQ_ABOUT_SYNC)
    {
        settings_about_push();
        return;
    }

    if(e->cmd == APP_UI_REQ_UPDATE_CHECK)
    {
        settings_update_begin();
    }
}

#if CONFIG_FILM_UI_INK
/*********************************************************************
 * Ink 墨水屏冰箱贴：设置页（票根清单）
 *
 * 外框与主菜单共用 ui_bg_menu（纸板底 / 白卡套 / 黄卡活区），卡外只放
 * 静态墨迹；黄卡内是可变的 mono 层。列表一页放不下时按分节边界翻页，
 * 选中行跨页时自动翻到对应页。
 *********************************************************************/

static lv_obj_t *ink_box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);

    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

static lv_obj_t *ink_fill_box(lv_obj_t *parent, int x, int y, int w, int h, int r)
{
    lv_obj_t *o = ink_box(parent, x, y, w, h);

    lv_obj_set_style_bg_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(o, r, LV_PART_MAIN);
    return o;
}

static lv_obj_t *ink_ring_box(lv_obj_t *parent, int x, int y, int w, int h, int r,
                              int border_w)
{
    lv_obj_t *o = ink_box(parent, x, y, w, h);

    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, border_w, LV_PART_MAIN);
    lv_obj_set_style_border_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_radius(o, r, LV_PART_MAIN);
    return o;
}

static lv_obj_t *ink_pip(lv_obj_t *parent)
{
    lv_obj_t *p = ink_box(parent, 0, 0, 8, 8);

    lv_obj_set_style_border_width(p, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(p, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_color(p, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, LV_PART_MAIN);
    return p;
}

/* 点线 / 齿孔线：`dash` 宽的点按 `gap` 间隔排开 */
static void ink_dash_line(lv_obj_t *parent, int x, int y, int w, int h, int dash, int gap)
{
    int dx;

    for(dx = 0; dx < w; dx += dash + gap)
    {
        int dw = dash;

        if(dx + dw > w)
        {
            dw = w - dx;
        }
        if(dw < 2)
        {
            break;
        }
        (void)ink_fill_box(parent, x + dx, y, dw, h, (h > 2) ? (h / 2) : 1);
    }
}

static lv_obj_t *ink_stat_label(lv_obj_t *parent, const char *txt)
{
    return set_label(parent, &lv_font_unscii_8, lv_color_black(), txt);
}

/* 黄卡右上角状态簇：WIFI / BT / NFC 指示 + 时间 + 电量（与主菜单同一套数据） */
static void ink_build_status(lv_obj_t *card)
{
    /* 右边界与齿孔线右端对齐（418）；列距 2 让「三指示 + 时间 + 100%」共 ~182px 装进 192px */
    lv_obj_t *row = ink_box(card, 226, 15, 192, 14);

    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 2, LV_PART_MAIN);

    memset(&m_shell, 0, sizeof(m_shell));
    m_shell.wifi_label = ink_stat_label(row, "WIFI");
    m_shell.wifi_pip = ink_pip(row);
    m_shell.bt_label = ink_stat_label(row, "BT");
    m_shell.bt_pip = ink_pip(row);
    m_shell.nfc_label = ink_stat_label(row, "NFC");
    m_shell.nfc_pip = ink_pip(row);
    m_shell.time_label = ink_stat_label(row, "");
    m_shell.bat_label = ink_stat_label(row, "--%");
    app_shell_refresh_time(&m_shell);
}

/* 卡外静态墨迹：卡套/挂扣描边、FRIDGE TAG、底部操作提示（与主菜单一致） */
static void ink_build_static(lv_obj_t *root)
{
    lv_obj_t *o;

    (void)ink_ring_box(root, 12, 64, 456, 616, 44, 3);
    (void)ink_ring_box(root, 193, 45, 46, 30, 11, 3);
    (void)ink_ring_box(root, 210, 56, 12, 12, 6, 2);

    o = set_label(root, &ui_font_14, lv_color_black(), "FRIDGE TAG");
    lv_obj_set_style_text_letter_space(o, 3, LV_PART_MAIN);
    lv_obj_set_pos(o, 22, 18);

    m_ink_hint = set_label(root, &ui_font_18, lv_color_black(), "");
    lv_obj_align(m_ink_hint, LV_ALIGN_BOTTOM_MID, 0, -8);
}

/* 卡头：SET 黑标 + 标题 + 状态簇 + 行号/页码 + 齿孔点线 */
static void ink_build_header(lv_obj_t *card)
{
    lv_obj_t *chip = ink_fill_box(card, 14, 13, 54, 29, 9);
    lv_obj_t *t = set_label(chip, &lv_font_unscii_16, lv_color_white(), "SET");

    lv_obj_center(t);

    m_ink_title = set_label(card, &ui_font_36, lv_color_black(), "");
    lv_obj_set_pos(m_ink_title, 80, 8);

    ink_build_status(card);

    m_ink_idx = set_label(card, app_font_small(), lv_color_black(), "");
    lv_obj_set_width(m_ink_idx, 192);
    lv_obj_set_style_text_align(m_ink_idx, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_pos(m_ink_idx, 226, 36);

    ink_dash_line(card, 14, INK_PERF_Y, 404, 2, 8, 8);
}

/* 分节头：黑底编号 + 分节名 + 点线 + 小方点 */
static void set_ink_build_section(lv_obj_t *list, uint8_t sec, int32_t y)
{
    lv_obj_t *sh = ink_box(list, 14, y, 404, INK_SEC_H);
    lv_obj_t *no = ink_fill_box(sh, 0, 2, 26, 16, 4);
    lv_obj_t *n = set_label(no, &lv_font_unscii_8, lv_color_white(), "");
    lv_obj_t *name;
    int dash_x = (app_language_get() == APP_LANGUAGE_EN) ? 116 : 100;

    lv_label_set_text_fmt(n, "%02u", (unsigned)(sec + 1));
    lv_obj_center(n);

    name = set_label(sh, app_font_small(), lv_color_black(), "");
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 32, 0);
    m_sec_label[sec] = name;

    /* 英文分节名最长 10 字符（80px，止于 x=112），点线起点相应右移让开 */
    ink_dash_line(sh, dash_x, 9, 382 - dash_x, 2, 6, 5);
    (void)ink_fill_box(sh, 390, 7, 5, 5, 0);
}

/* 单行：电量条 / 开关 + 连接状态 / 循环取值 + 箭头 / 入口描边药丸 */
static void set_ink_build_row(lv_obj_t *list, uint8_t idx, int32_t y)
{
    const settings_row_t *r = &ROWS[idx];
    lv_obj_t *row = ink_box(list, 10, y, 412, INK_ROW_H);
    lv_obj_t *k;
    lv_obj_t *ptr;

    lv_obj_set_style_radius(row, 6, LV_PART_MAIN);
    m_rows[idx] = row;

    ptr = set_label(row, &ui_font_14, lv_color_white(), "▶");
    lv_obj_align(ptr, LV_ALIGN_LEFT_MID, 5, 0);
    m_row_ptr[idx] = ptr;

    k = set_label(row, app_font_small(), lv_color_black(),
                  app_text(r->key, ROW_KEYS_EN[idx]));
    lv_obj_align(k, LV_ALIGN_LEFT_MID, 20, 0);
    m_row_key[idx] = k;

    if(r->kind == SET_KIND_BAR)
    {
        lv_obj_t *track = ink_box(row, 0, 0, INK_BAT_TRACK_W, INK_BAT_TRACK_H);
        lv_obj_t *fill;
        lv_obj_t *v;

        lv_obj_set_style_border_width(track, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(track, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_radius(track, INK_BAT_TRACK_H / 2, LV_PART_MAIN);
        lv_obj_align(track, LV_ALIGN_RIGHT_MID, -52, 0);

        fill = ink_box(track, 0, 0, 0, INK_BAT_TRACK_H - 4);
        lv_obj_set_style_radius(fill, (INK_BAT_TRACK_H - 4) / 2, LV_PART_MAIN);
        lv_obj_set_style_bg_color(fill, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_align(fill, LV_ALIGN_LEFT_MID, 1, 0);
        m_row_fill[idx] = fill;

        v = set_label(row, app_font_small(), lv_color_black(), "");
        lv_obj_set_width(v, 38);
        lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
        lv_obj_align(v, LV_ALIGN_RIGHT_MID, -8, 0);
        m_row_val[idx] = v;
    }
    else if(r->kind == SET_KIND_TOGGLE)
    {
        lv_obj_t *tog = ink_box(row, 0, 0, 42, 20);
        lv_obj_t *v;

        lv_obj_set_style_border_width(tog, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(tog, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_radius(tog, 10, LV_PART_MAIN);
        lv_obj_align(tog, LV_ALIGN_RIGHT_MID, -8, 0);
        m_row_tog[idx] = tog;

        v = set_label(tog, app_font_small(), lv_color_black(), "");
        lv_obj_center(v);
        m_row_val[idx] = v;

        if(r->field == F_WIFI_ON || r->field == F_BT_ON
#if (SYS_NFC_ENABLE == 1)
           || r->field == F_NFC
#endif
          )
        {
            lv_obj_t *st = set_label(row, app_font_small(), lv_color_black(), "");

            lv_obj_align(st, LV_ALIGN_RIGHT_MID, -55, 0);
            m_row_st[idx] = st;
        }
    }
    else if(r->kind == SET_KIND_LINK)
    {
        lv_obj_t *pill = ink_box(row, 0, 0, 64, 22);
        lv_obj_t *v;

        lv_obj_set_style_border_width(pill, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(pill, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_radius(pill, 11, LV_PART_MAIN);
        lv_obj_align(pill, LV_ALIGN_RIGHT_MID, -8, 0);
        m_row_pill[idx] = pill;

        v = set_label(pill, app_font_small(), lv_color_black(), "");
        lv_obj_center(v);
        m_row_val[idx] = v;
    }
    else
    {
        lv_obj_t *v = set_label(row, app_font_small(), lv_color_black(), "");
        lv_obj_t *chev;

        lv_obj_set_width(v, 230);
        lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
        lv_obj_align(v, LV_ALIGN_RIGHT_MID, -24, 0);
        m_row_val[idx] = v;

        chev = set_label(row, &ui_font_14, lv_color_black(), ">");
        lv_obj_align(chev, LV_ALIGN_RIGHT_MID, -10, 0);
        m_row_chev[idx] = chev;
    }
}

/**
 * @brief 计算分页：按分节边界整节翻页，页首自带所属分节头
 *
 * 行高放宽到 28px；一页装不下「整节 + 节内所有行」就整节翻到下一页，
 * 不把同一分节拆到两页。满配 20 行时分成 15 + 5（第 2 / 3 节之间）；
 * 17 行的精简配置分成 13 + 4（同样是第 2 / 3 节之间）。
 */
static void set_ink_pages_build(void)
{
    uint8_t i = 0;
    uint8_t page = 0;

    while(i < SETTINGS_ROW_NUM && page < SETTINGS_ROW_NUM)
    {
        uint8_t j = i;
        int32_t h = 0;

        while(j < SETTINGS_ROW_NUM)
        {
            uint8_t sec = ROWS[j].sec;
            uint8_t k = j;
            int32_t add = 0;

            while(k < SETTINGS_ROW_NUM && ROWS[k].sec == sec)
            {
                k++;
            }
            /* 同一页里后续分节先留 4px 间隙，再算分节头 + 本节所有行 */
            if(j != i)
            {
                add += INK_SEC_GAP;
            }
            add += INK_SEC_H + (int32_t)(k - j) * INK_ROW_H;
            if(j > i && h + add > INK_LIST_H)
            {
                break;
            }
            h += add;
            j = k;
        }

        m_ink_pages[page].first = i;
        m_ink_pages[page].count = (uint8_t)(j - i);
        page++;
        i = j;
    }

    m_ink_page_num = page ? page : 1;
    if(m_ink_page >= m_ink_page_num)
    {
        m_ink_page = (uint8_t)(m_ink_page_num - 1);
    }
}

static uint8_t set_ink_page_of(uint8_t row)
{
    uint8_t p;

    for(p = 0; p < m_ink_page_num; p++)
    {
        if(row >= m_ink_pages[p].first &&
           row < (uint8_t)(m_ink_pages[p].first + m_ink_pages[p].count))
        {
            return p;
        }
    }
    return m_ink_page;
}

/**
 * @brief 重建当前页的列表控件（翻页时调用；旧页控件整棵删除）
 */
static void set_ink_build_list(void)
{
    uint8_t p = m_ink_page;
    uint8_t cur_sec = 0xFF;
    uint8_t first_sec = 1;
    uint8_t n;
    int32_t y = 0;

    if(m_ink_list != NULL)
    {
        lv_obj_delete(m_ink_list);
        m_ink_list = NULL;
    }

    memset(m_rows, 0, sizeof(m_rows));
    memset(m_row_key, 0, sizeof(m_row_key));
    memset(m_row_fill, 0, sizeof(m_row_fill));
    memset(m_row_val, 0, sizeof(m_row_val));
    memset(m_row_tog, 0, sizeof(m_row_tog));
    memset(m_row_ptr, 0, sizeof(m_row_ptr));
    memset(m_row_st, 0, sizeof(m_row_st));
    memset(m_row_pill, 0, sizeof(m_row_pill));
    memset(m_row_chev, 0, sizeof(m_row_chev));
    memset(m_sec_label, 0, sizeof(m_sec_label));

    m_ink_list = ink_box(m_ink_card, 0, INK_LIST_Y, INK_CARD_W, INK_LIST_H);

    for(n = 0; n < m_ink_pages[p].count; n++)
    {
        uint8_t idx = (uint8_t)(m_ink_pages[p].first + n);
        const settings_row_t *r = &ROWS[idx];

        if(r->sec != cur_sec)
        {
            if(!first_sec)
            {
                y += INK_SEC_GAP;
            }
            first_sec = 0;
            set_ink_build_section(m_ink_list, r->sec, y);
            y += INK_SEC_H;
            cur_sec = r->sec;
        }
        set_ink_build_row(m_ink_list, idx, y);
        y += INK_ROW_H;
    }
}

/* 重新生成并提交彩底：切语言后卡外静态提示变了，必须再走一次 ColorFast */
static void set_ink_rebg(void)
{
    uint8_t *frame;

    if(!m_ink_theme_live)
    {
        return;
    }
    frame = ui_display_bg_begin();
    if(frame != NULL)
    {
        ui_bg_menu(frame);
        ui_display_bg_commit();
    }
}

/**
 * @brief 按快照与当前选择刷新 Ink 页（只改黄卡内控件；卡外仅底部提示）
 */
static void set_ink_apply(void)
{
    uint8_t i;
    uint8_t en = (app_language_get() == APP_LANGUAGE_EN);
    uint8_t lang = app_language_get();

    /* 语言切换：列表依赖当前语言（分节头点线起点、字体、键名/取值），整页重建一次 */
    if(lang != m_ink_lang)
    {
        m_ink_lang = lang;
        set_ink_build_list();
        set_ink_rebg();
    }

    for(i = 0; i < SETTINGS_ROW_NUM; i++)
    {
        const settings_row_t *r = &ROWS[i];
        int sel;
        lv_color_t fg;

        if(m_rows[i] == NULL)
        {
            continue;
        }
        sel = (i == m_sel);
        fg = sel ? lv_color_white() : lv_color_black();

        lv_obj_set_style_bg_opa(m_rows[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_color(m_rows[i], lv_color_black(), LV_PART_MAIN);

        if(m_row_ptr[i] != NULL)
        {
            lv_obj_set_hidden(m_row_ptr[i], !(sel && !row_is_ro(i)));
        }
        if(m_row_key[i] != NULL)
        {
            lv_obj_set_style_text_color(m_row_key[i], fg, LV_PART_MAIN);
            lv_obj_set_style_text_font(m_row_key[i], app_font_small(), LV_PART_MAIN);
            lv_label_set_text(m_row_key[i], app_text(r->key, ROW_KEYS_EN[i]));
            lv_obj_align(m_row_key[i], LV_ALIGN_LEFT_MID, 20, 0);
        }

        if(r->kind == SET_KIND_BAR)
        {
            const char *txt = row_text(i);

            if(m_row_fill[i] != NULL)
            {
                lv_obj_set_style_bg_color(m_row_fill[i], lv_color_black(), LV_PART_MAIN);
                lv_obj_set_width(m_row_fill[i], (int32_t)(INK_BAT_FILL_W * m_snap.bat_pct / 100));
            }
            if(m_row_val[i] != NULL)
            {
                lv_obj_set_style_text_color(m_row_val[i], lv_color_black(), LV_PART_MAIN);
                lv_obj_set_style_text_font(m_row_val[i], app_font_small_text(txt), LV_PART_MAIN);
                lv_label_set_text(m_row_val[i], txt);
            }
        }
        else if(r->kind == SET_KIND_TOGGLE)
        {
            uint8_t on = row_on(i);
            const char *tog_txt = on ? app_text("开", "ON") : app_text("关", "OFF");

            if(m_row_tog[i] != NULL)
            {
                lv_obj_set_style_border_color(m_row_tog[i], fg, LV_PART_MAIN);
                lv_obj_set_style_bg_color(m_row_tog[i], fg, LV_PART_MAIN);
                lv_obj_set_style_bg_opa(m_row_tog[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
            }
            if(m_row_val[i] != NULL)
            {
                lv_label_set_text(m_row_val[i], tog_txt);
                lv_obj_set_style_text_font(m_row_val[i], app_font_small_text(tog_txt), LV_PART_MAIN);
                lv_obj_set_style_text_color(m_row_val[i],
                                            on ? (sel ? lv_color_black() : lv_color_white()) : fg,
                                            LV_PART_MAIN);
            }
            if(m_row_st[i] != NULL)
            {
                const char *st = row_text(i);

                lv_obj_set_style_text_color(m_row_st[i], fg, LV_PART_MAIN);
                lv_obj_set_style_text_font(m_row_st[i], app_font_small_text(st), LV_PART_MAIN);
                lv_label_set_text(m_row_st[i], st);
            }
        }
        else if(r->kind == SET_KIND_LINK)
        {
            const char *txt = app_text("查看 >", "OPEN >");

            if(m_row_pill[i] != NULL)
            {
                lv_obj_set_style_border_color(m_row_pill[i], fg, LV_PART_MAIN);
            }
            if(m_row_val[i] != NULL)
            {
                lv_obj_set_style_text_color(m_row_val[i], fg, LV_PART_MAIN);
                lv_obj_set_style_text_font(m_row_val[i], app_font_small_text(txt), LV_PART_MAIN);
                lv_label_set_text(m_row_val[i], txt);
            }
        }
        else
        {
            const char *txt = row_text(i);

            if(m_row_val[i] != NULL)
            {
                lv_obj_set_style_text_color(m_row_val[i], fg, LV_PART_MAIN);
                lv_obj_set_style_text_font(m_row_val[i], app_font_small_text(txt), LV_PART_MAIN);
                lv_label_set_text(m_row_val[i], txt);
            }
            if(m_row_chev[i] != NULL)
            {
                lv_obj_set_style_text_color(m_row_chev[i], fg, LV_PART_MAIN);
            }
        }
    }

    if(m_ink_title != NULL)
    {
        lv_label_set_text(m_ink_title, app_text("系统设置", "SETTINGS"));
        lv_obj_set_style_text_font(m_ink_title,
                                   en ? &lv_font_montserrat_24 : &ui_font_36,
                                   LV_PART_MAIN);
        lv_obj_set_pos(m_ink_title, 80, en ? 14 : 8);
    }

    for(i = 0; i < 3; i++)
    {
        if(m_sec_label[i] != NULL)
        {
            lv_label_set_text(m_sec_label[i], app_text(SEC_TITLES[i], SEC_EN[i]));
            lv_obj_set_style_text_font(m_sec_label[i], app_font_small(), LV_PART_MAIN);
            lv_obj_align(m_sec_label[i], LV_ALIGN_LEFT_MID, 32, 0);
        }
    }

    if(m_ink_idx != NULL)
    {
        lv_obj_set_style_text_font(m_ink_idx, app_font_small(), LV_PART_MAIN);
        if(m_sel < SETTINGS_ROW_NUM)
        {
            if(m_ink_page_num > 1)
            {
                lv_label_set_text_fmt(m_ink_idx,
                                      app_text("第 %02u / %02u 项 · %u/%u 页", "ROW %02u / %02u  P%u/%u"),
                                      (unsigned)(m_sel + 1), (unsigned)SETTINGS_ROW_NUM,
                                      (unsigned)(m_ink_page + 1), (unsigned)m_ink_page_num);
            }
            else
            {
                lv_label_set_text_fmt(m_ink_idx, app_text("第 %02u / %02u 项", "ROW %02u / %02u"),
                                      (unsigned)(m_sel + 1), (unsigned)SETTINGS_ROW_NUM);
            }
        }
        else
        {
            if(m_ink_page_num > 1)
            {
                lv_label_set_text_fmt(m_ink_idx,
                                      app_text("未选 / %02u 项 · %u/%u 页", "ROW -- / %02u  P%u/%u"),
                                      (unsigned)SETTINGS_ROW_NUM,
                                      (unsigned)(m_ink_page + 1), (unsigned)m_ink_page_num);
            }
            else
            {
                lv_label_set_text_fmt(m_ink_idx, app_text("未选 / %02u 项", "ROW -- / %02u"),
                                      (unsigned)SETTINGS_ROW_NUM);
            }
        }
    }

    if(m_ink_hint != NULL)
    {
        const char *hint = app_text("上下选择 · 确认修改 · 双击返回 · 长按休眠",
                                    "UP/DOWN  ENTER TOGGLE  DBL EXIT  HOLD SLEEP");

        lv_obj_set_style_text_font(m_ink_hint, en ? &lv_font_unscii_8 : &ui_font_18, LV_PART_MAIN);
        lv_label_set_text(m_ink_hint, hint);
        lv_obj_align(m_ink_hint, LV_ALIGN_BOTTOM_MID, 0, en ? -14 : -8);
    }

}

static void set_ink_ui_create(lv_obj_t *root)
{
    uint8_t *frame;

    sys_logi(APP_SET_TAG, "create ink settings page");

    m_page_root = root;
    m_sel = SET_SEL_NONE;
    m_ink_page = 0;
    m_ink_lang = app_language_get();
    m_ink_theme_live = 0;
    m_ink_card = NULL;
    m_ink_list = NULL;
    m_ink_title = NULL;
    m_ink_idx = NULL;
    m_ink_hint = NULL;
    memset(m_rows, 0, sizeof(m_rows));
    memset(m_row_key, 0, sizeof(m_row_key));
    memset(m_row_fill, 0, sizeof(m_row_fill));
    memset(m_row_val, 0, sizeof(m_row_val));
    memset(m_row_tog, 0, sizeof(m_row_tog));
    memset(m_row_ptr, 0, sizeof(m_row_ptr));
    memset(m_row_st, 0, sizeof(m_row_st));
    memset(m_row_pill, 0, sizeof(m_row_pill));
    memset(m_row_chev, 0, sizeof(m_row_chev));
    memset(m_sec_label, 0, sizeof(m_sec_label));

    frame = ui_display_bg_begin();
    if(frame != NULL)
    {
        ui_bg_menu(frame);
        ui_display_bg_commit();
        m_ink_theme_live = 1;
    }
    else
    {
        sys_loge(APP_SET_TAG, "background canvas unavailable, fallback to mono page");
    }

    ink_build_static(root);

    m_ink_card = ink_box(root, INK_CARD_X, INK_CARD_Y, INK_CARD_W, INK_CARD_H);
    ink_build_header(m_ink_card);

    set_ink_pages_build();
    set_ink_build_list();
    set_apply();

    (void)app_manager_post_ui_msg(APP_UI_REQ_SETTINGS_SYNC, NULL, 0);
    app_shell_start_tick(&m_shell, settings_tick_request);
}
#endif /* CONFIG_FILM_UI_INK */

/**
 * @brief 按快照与当前选择刷新整页
 *
 * 选中行 = 实心黑底 + 反白文字（1-bit 下最强的对比），并在行首给三角指针；
 * 只读行不给指针，明确传达"这行不可操作"。
 */
static void set_apply(void)
{
#if CONFIG_FILM_UI_INK
    set_ink_apply();
#else
    uint8_t i;

    for(i = 0; i < SETTINGS_ROW_NUM; i++)
    {
        int sel = (i == m_sel);
        lv_color_t fg = sel ? lv_color_white() : lv_color_black();
        const settings_row_t *r = &ROWS[i];

        if(m_rows[i] == NULL)
        {
            continue;
        }

        lv_obj_set_style_bg_opa(m_rows[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_color(m_rows[i], lv_color_black(), LV_PART_MAIN);

        /* 键名也要跟着反白：整行是黑底，键名不变色就成了黑底黑字 */
        if(m_row_key[i] != NULL)
        {
            lv_obj_set_style_text_color(m_row_key[i], fg, LV_PART_MAIN);
            lv_label_set_text(m_row_key[i], app_text(r->key, ROW_KEYS_EN[i]));
            lv_obj_set_style_text_font(m_row_key[i], app_font_small(), LV_PART_MAIN);
        }
        if(m_row_ptr[i] != NULL)
        {
            /* 只读行不给指针 */
            lv_obj_set_style_bg_opa(m_row_ptr[i], (sel && !row_is_ro(i)) ? LV_OPA_COVER : LV_OPA_TRANSP,
                                    LV_PART_MAIN);
        }
        if(m_row_val[i] != NULL)
        {
            lv_obj_set_style_text_color(m_row_val[i], fg, LV_PART_MAIN);
            lv_obj_set_style_text_font(m_row_val[i],
                                       app_font_small_text(row_text(i)), LV_PART_MAIN);
            /* 开关行的 ON/OFF 由下面的开关块分支接管，其余（含电量条的 "82%"）都取快照文本 */
            if(r->kind != SET_KIND_TOGGLE)
            {
                lv_label_set_text(m_row_val[i], row_text(i));
            }
        }
        if(m_row_tog[i] != NULL)
        {
            /* 开关块：ON 实心（黑底白字 / 选中行白底黑字），OFF 空心描边 */
            uint8_t on = row_on(i);

            lv_obj_set_style_border_color(m_row_tog[i], fg, LV_PART_MAIN);
            lv_obj_set_style_bg_color(m_row_tog[i], fg, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(m_row_tog[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
            if(m_row_val[i] != NULL)
            {
                lv_label_set_text(m_row_val[i], on ? app_text("开", "ON") : app_text("关", "OFF"));
                /* ON 时文字要相对开关自身底色反色 */
                lv_obj_set_style_text_color(m_row_val[i],
                                            on ? (sel ? lv_color_black() : lv_color_white()) : fg,
                                            LV_PART_MAIN);
            }
        }
        if(m_row_st[i] != NULL)
        {
            /* 开关行左侧的状态文案（WiFi / 蓝牙）：取设备侧真实状态，随快照刷新 */
            lv_obj_set_style_text_color(m_row_st[i], fg, LV_PART_MAIN);
            lv_obj_set_style_text_font(m_row_st[i], app_font_small(), LV_PART_MAIN);
            lv_label_set_text(m_row_st[i], row_text(i));
        }
        if(m_row_fill[i] != NULL)
        {
            /* 填充块按内宽等比：满电正好铺满外框内侧 */
            lv_obj_set_style_bg_color(m_row_fill[i], fg, LV_PART_MAIN);
            lv_obj_set_width(m_row_fill[i], (int32_t)(SET_BAR_FILL_W * m_snap.bat_pct / 100));
        }
    }

    if(m_row_idx_label != NULL)
    {
        lv_obj_set_style_text_font(m_row_idx_label, app_font_small(), LV_PART_MAIN);
        if(m_sel < SETTINGS_ROW_NUM)
        {
            lv_label_set_text_fmt(m_row_idx_label, app_text("第 %02u / %02u 项", "ROW %02u / %02u"),
                                  (unsigned)(m_sel + 1), (unsigned)SETTINGS_ROW_NUM);
        }
        else
        {
            /* 还没选中任何行（刚进页面） */
            lv_label_set_text_fmt(m_row_idx_label, app_text("未选 / %02u 项", "ROW -- / %02u"), (unsigned)SETTINGS_ROW_NUM);
        }
    }
    if(m_head_label != NULL)
    {
        lv_label_set_text(m_head_label, app_text("系统设置", "SYSTEM CONFIGURATION"));
        lv_obj_set_style_text_font(m_head_label, app_font_small(), LV_PART_MAIN);
    }
    for(i = 0; i < 3; i++)
    {
        if(m_sec_label[i] != NULL)
        {
            lv_label_set_text(m_sec_label[i], app_text(SEC_TITLES[i], SEC_EN[i]));
            lv_obj_set_style_text_font(m_sec_label[i], app_font_small(), LV_PART_MAIN);
        }
    }
    app_shell_set_text(&m_shell,
                       app_text("上下选择  确认修改  双击返回  长按休眠", "UP/DOWN  ENTER TOGGLE  DBL EXIT  HOLD SLEEP"),
                       app_text("设置", "SETTINGS"));
#endif
}

/**
 * @brief 跳到下一个可操作行（跳过只读行）
 *
 * 未选中时（刚进页面）从列表两端起算：UP 落第一条、DOWN 落最后一条。
 */
static void set_move(int delta)
{
    uint8_t i;
    uint8_t step;

    if(m_sel < SETTINGS_ROW_NUM)
    {
        i = m_sel;
    }
    else
    {
        i = (delta > 0) ? (uint8_t)(SETTINGS_ROW_NUM - 1) : 0;
    }

    for(step = 0; step < SETTINGS_ROW_NUM; step++)
    {
        i = (uint8_t)((i + delta + SETTINGS_ROW_NUM) % SETTINGS_ROW_NUM);
        if(!row_is_ro(i))
        {
            m_sel = i;
#if CONFIG_FILM_UI_INK
            {
                uint8_t pg = set_ink_page_of(i);

                if(pg != m_ink_page)
                {
                    m_ink_page = pg;
                    set_ink_build_list();
                }
            }
#endif
            set_apply();
            return;
        }
    }
}

/**
 * @brief ENTER：切换开关 / 循环取值，并把结果上报给 app 任务落盘
 *
 * 页面只做"乐观更新"以即时反馈；真正的 g_service_param 写入由 app 任务串行执行
 * （service_param 模块无内部锁）。
 */
static void set_toggle(void)
{
    uint8_t req[2];
    const settings_row_t *r;

    /* 未选中（刚进页面）不接受 ENTER：m_sel 越界时连 ROWS[m_sel] 都不能碰 */
    if(m_sel >= SETTINGS_ROW_NUM || row_is_ro(m_sel))
    {
        return;
    }

    r = &ROWS[m_sel];
    req[0] = m_sel;

    switch(r->field)
    {
    case F_ABOUT:       set_modal_open();   return;
    case F_WIFI_ON:     m_snap.wifi_on    = (uint8_t)!m_snap.wifi_on;    req[1] = m_snap.wifi_on;    break;
    case F_BT_ON:       m_snap.bt_on      = (uint8_t)!m_snap.bt_on;      req[1] = m_snap.bt_on;      break;
#if (SYS_NFC_ENABLE == 1)
    case F_NFC:         m_snap.nfc_on     = (uint8_t)!m_snap.nfc_on;     req[1] = m_snap.nfc_on;     break;
#endif
    case F_SLEEP:       m_snap.sleep_mode = (uint8_t)!m_snap.sleep_mode; req[1] = m_snap.sleep_mode; break;
    case F_AUTOWAKE:    m_snap.sleep_auto = (uint8_t)!m_snap.sleep_auto; req[1] = m_snap.sleep_auto; break;
    case F_LED:         m_snap.led_mode_sel = (uint8_t)((m_snap.led_mode_sel + 1) % LED_OPT_NUM);
                        req[1] = m_snap.led_mode_sel;  break;
    case F_LED_EFFECT:  m_snap.led_effect_sel = (uint8_t)((m_snap.led_effect_sel + 1) % LED_EFFECT_OPT_NUM);
                        req[1] = m_snap.led_effect_sel;  break;
    case F_WAKE_SEL:    m_snap.wake_sel   = (uint8_t)((m_snap.wake_sel + 1) % WAKE_OPT_NUM);
                        req[1] = m_snap.wake_sel;   break;
    case F_SLEEP_TIMEOUT: m_snap.sleep_timeout_sel = (uint8_t)((m_snap.sleep_timeout_sel + 1) % SLEEP_TO_OPT_NUM);
                        req[1] = m_snap.sleep_timeout_sel; break;
    case F_BOOT_PAGE:   m_snap.boot_page_sel = (uint8_t)((m_snap.boot_page_sel + 1) % BOOTPAGE_OPT_NUM);
                        req[1] = m_snap.boot_page_sel; break;
    case F_START_APP:   m_snap.start_app_sel = (uint8_t)((m_snap.start_app_sel + 1) % STARTAPP_OPT_NUM);
                        req[1] = m_snap.start_app_sel; break;
    case F_LANGUAGE:    m_snap.language_sel = (uint8_t)!m_snap.language_sel;
                        req[1] = m_snap.language_sel; break;
    case F_SCREENSHOT:  m_snap.screenshot_on = (uint8_t)!m_snap.screenshot_on;
                        req[1] = m_snap.screenshot_on; break;
    case F_IMG_PLAY:    m_snap.img_play_sel     = (uint8_t)((m_snap.img_play_sel + 1) % IMG_PLAY_OPT_NUM);
                        req[1] = m_snap.img_play_sel;      break;
    case F_IMG_INT:     m_snap.img_interval_sel = (uint8_t)((m_snap.img_interval_sel + 1) % IMG_INT_OPT_NUM);
                        req[1] = m_snap.img_interval_sel;  break;
    case F_ANIM_LOOP:   m_snap.anim_loop_sel    = (uint8_t)((m_snap.anim_loop_sel + 1) % ANIM_LOOP_OPT_NUM);
                        req[1] = m_snap.anim_loop_sel;     break;
    case F_ANIM_SPEED:  m_snap.anim_speed_sel   = (uint8_t)((m_snap.anim_speed_sel + 1) % ANIM_SPEED_OPT_NUM);
                        req[1] = m_snap.anim_speed_sel;    break;
#if SYS_GB_ENABLE
    case F_GB_RENDER:   m_snap.gb_render_sel    = (uint8_t)((m_snap.gb_render_sel + 1) % GB_RENDER_OPT_NUM);
                        req[1] = m_snap.gb_render_sel;     break;
#endif
    default:            return;
    }

    set_apply();
    app_manager_post_ui_msg(APP_UI_REQ_SETTINGS_APPLY, req, sizeof(req));
}

static void set_ui_create(lv_obj_t *root)
{
#if CONFIG_FILM_UI_INK
    set_ink_ui_create(root);
#else
    lv_obj_t *body;
    lv_obj_t *head;
    lv_obj_t *list;
    uint8_t i;
    uint8_t cur_sec = 0xFF;
    int32_t y = 0;

    sys_logi(APP_SET_TAG, "create settings page");

    m_page_root = root;

    /* 外壳：顶部状态栏 + 底部提示行（与主菜单同一套版式） */
    app_shell_build(root, app_text("上下选择  确认修改  双击返回  长按休眠",
                                   "UP/DOWN  ENTER TOGGLE  DBL EXIT  HOLD SLEEP"),
                    app_text("设置", "SETTINGS"), &m_shell);

    /* 正文：夹在状态栏与提示行之间，左右留安全边距 */
    body = lv_obj_create(root);
    lv_obj_remove_style_all(body);
    lv_obj_set_scrollable(body, false);
    lv_obj_set_size(body, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_top(body, SHELL_BODY_TOP, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, SHELL_BODY_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(body, SHELL_BODY_PAD_X, LV_PART_MAIN);

    /* 表头 */
    head = lv_obj_create(body);
    lv_obj_remove_style_all(head);
    lv_obj_set_scrollable(head, false);
    lv_obj_set_size(head, LV_PCT(100), 16);
    lv_obj_set_pos(head, 0, 0);
    m_head_label = set_label(head, app_font_small(), lv_color_black(), app_text("系统设置", "SYSTEM CONFIGURATION"));
    m_row_idx_label = set_label(head, app_font_small(), lv_color_black(), "");
    lv_obj_align(m_row_idx_label, LV_ALIGN_TOP_RIGHT, 0, 0);

    list = lv_obj_create(body);
    lv_obj_remove_style_all(list);
    lv_obj_set_scrollable(list, false);
    lv_obj_set_size(list, LV_PCT(100), SET_LIST_H);
    lv_obj_set_pos(list, 0, 24);

    for(i = 0; i < SETTINGS_ROW_NUM; i++)
    {
        const settings_row_t *r = &ROWS[i];
        lv_obj_t *row;

        /* 分节标题：实心小标签 + 横线 */
        if(r->sec != cur_sec)
        {
            lv_obj_t *sh = lv_obj_create(list);
            lv_obj_t *tab;
            lv_obj_t *line;

            cur_sec = r->sec;
            lv_obj_remove_style_all(sh);
            lv_obj_set_scrollable(sh, false);
            lv_obj_set_size(sh, LV_PCT(100), 17);
            lv_obj_set_pos(sh, 0, y);
            y += 19;

            tab = lv_obj_create(sh);
            lv_obj_remove_style_all(tab);
            lv_obj_set_scrollable(tab, false);
            lv_obj_set_size(tab, 96, 17);
            lv_obj_set_style_bg_color(tab, lv_color_black(), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(tab, LV_OPA_COVER, LV_PART_MAIN);
            {
                lv_obj_t *t = set_label(tab, app_font_small(), lv_color_white(),
                                        app_text(SEC_TITLES[cur_sec], SEC_EN[cur_sec]));
                lv_obj_center(t);
                m_sec_label[cur_sec] = t;
            }
            line = lv_obj_create(sh);
            lv_obj_remove_style_all(line);
            lv_obj_set_scrollable(line, false);
            lv_obj_set_size(line, 322, 1);
            lv_obj_set_style_bg_color(line, lv_color_black(), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(line, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_align(line, LV_ALIGN_LEFT_MID, 104, 0);
        }

        /* 行 */
        row = lv_obj_create(list);
        lv_obj_remove_style_all(row);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_size(row, LV_PCT(100), ROW_H);
        lv_obj_set_pos(row, 0, y);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_black(), LV_PART_MAIN);
        y += ROW_H;

        m_rows[i] = row;

        /* 选择指针（只读行恒隐藏） */
        {
            lv_obj_t *p = lv_obj_create(row);
            lv_obj_remove_style_all(p);
            lv_obj_set_scrollable(p, false);
            lv_obj_set_size(p, 9, 12);
            lv_obj_set_style_bg_color(p, lv_color_white(), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_align(p, LV_ALIGN_LEFT_MID, 0, 0);
            m_row_ptr[i] = p;
        }

        {
            /* 原版 29px 行高与行位置不变；中文字使用等尺寸字库。 */
            lv_obj_t *k = set_label(row, app_font_small(), lv_color_black(), app_text(r->key, ROW_KEYS_EN[i]));

            lv_obj_align(k, LV_ALIGN_LEFT_MID, 14, 0);
            m_row_key[i] = k;   // 选中行整行反白时，键名要跟着变白
        }

        if(r->kind == SET_KIND_BAR)
        {
            lv_obj_t *track = lv_obj_create(row);
            lv_obj_t *fill;

            lv_obj_remove_style_all(track);
            lv_obj_set_scrollable(track, false);
            lv_obj_set_size(track, SET_BAR_TRACK_W, SET_BAR_TRACK_H);
            lv_obj_set_style_border_width(track, 1, LV_PART_MAIN);
            lv_obj_set_style_border_color(track, lv_color_black(), LV_PART_MAIN);
            lv_obj_align(track, LV_ALIGN_RIGHT_MID, -54, 0);

            fill = lv_obj_create(track);
            lv_obj_remove_style_all(fill);
            lv_obj_set_scrollable(fill, false);
            /* remove_style_all 把 bg_opa 也清成透明了，这里必须显式打开，
               否则电量条是个只有外框的空槽（宽度由 set_apply 按电量给） */
            lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_size(fill, 0, SET_BAR_TRACK_H - 2);
            lv_obj_align(fill, LV_ALIGN_LEFT_MID, 0, 0);
            m_row_fill[i] = fill;

            m_row_val[i] = set_label(row, app_font_small(), lv_color_black(), "");
            lv_obj_align(m_row_val[i], LV_ALIGN_RIGHT_MID, 0, 0);
        }
        else if(r->kind == SET_KIND_TOGGLE)
        {
            lv_obj_t *tog = lv_obj_create(row);
            lv_obj_t *t;

            lv_obj_remove_style_all(tog);
            lv_obj_set_scrollable(tog, false);
            lv_obj_set_size(tog, 40, 18);
            lv_obj_set_style_border_width(tog, 1, LV_PART_MAIN);
            lv_obj_set_style_border_color(tog, lv_color_black(), LV_PART_MAIN);
            lv_obj_align(tog, LV_ALIGN_RIGHT_MID, 0, 0);
            m_row_tog[i] = tog;

            t = set_label(tog, app_font_small(), lv_color_black(), "开");
            lv_obj_center(t);
            m_row_val[i] = t;

            /* 开关行左侧的状态文案（WiFi / 蓝牙 / NFC：状态 + 开关同一行） */
            if(ROWS[i].field == F_WIFI_ON || ROWS[i].field == F_BT_ON
#if (SYS_NFC_ENABLE == 1)
               || ROWS[i].field == F_NFC
#endif
              )
            {
                lv_obj_t *st = set_label(row, app_font_small(), lv_color_black(), "");
                lv_obj_align(st, LV_ALIGN_RIGHT_MID, -48, 0);
                m_row_st[i] = st;   // 文字与颜色由 set_apply 按快照刷新
            }
        }
        else if(r->kind == SET_KIND_LINK)
        {
            /* 入口行：行尾一个 ">"，确认键打开弹窗 */
            m_row_val[i] = set_label(row, app_font_small(), lv_color_black(), ">");
            lv_obj_align(m_row_val[i], LV_ALIGN_RIGHT_MID, -2, 0);
        }
        else
        {
            m_row_val[i] = set_label(row, app_font_small(), lv_color_black(), "");
            lv_obj_set_width(m_row_val[i], 220);
            lv_label_set_long_mode(m_row_val[i], LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(m_row_val[i], LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
            lv_obj_align(m_row_val[i], LV_ALIGN_RIGHT_MID, 0, 0);
        }
    }

    set_apply();

    /* 首帧只是静态骨架（可见项为页面初始值）；真实设备状态由 app 任务侧采集后回投
       —— ui_task 不直接读 g_service_param / 电池 / WiFi，那些没有跨任务保证 */
    (void)app_manager_post_ui_msg(APP_UI_REQ_SETTINGS_SYNC, NULL, 0);

    /* 空闲时也要刷新（电量 / 状态栏时间）：本页数据全部来自快照，所以 tick 的钩子是
       "再要一份快照"而不是默认的 app_shell_request_status()。app 任务侧对快照做了
       去重，值没变不会回投，也就不会白刷屏。 */
    app_shell_start_tick(&m_shell, settings_tick_request);
#endif
}

static void set_ui_destroy(void)
{
    memset(m_rows, 0, sizeof(m_rows));
#if CONFIG_FILM_UI_INK
    memset(m_row_pill, 0, sizeof(m_row_pill));
    memset(m_row_chev, 0, sizeof(m_row_chev));
    m_ink_card = NULL;
    m_ink_list = NULL;
    m_ink_title = NULL;
    m_ink_idx = NULL;
    m_ink_hint = NULL;
    m_ink_lang = 0xFF;
    if(m_ink_theme_live)
    {
        ui_display_bg_clear();
        m_ink_theme_live = 0;
    }
#endif
    memset(m_row_key, 0, sizeof(m_row_key));
    memset(m_row_fill, 0, sizeof(m_row_fill));
    memset(m_row_val, 0, sizeof(m_row_val));
    memset(m_row_tog, 0, sizeof(m_row_tog));
    memset(m_row_ptr, 0, sizeof(m_row_ptr));
    memset(m_row_st, 0, sizeof(m_row_st));
    m_row_idx_label = NULL;
    m_head_label = NULL;
    memset(m_sec_label, 0, sizeof(m_sec_label));
    /* 释放外壳：顺带删周期定时器（它不在对象树里，不删会变野指针） */
    app_shell_release(&m_shell);

    /* 页面销毁时同步清掉弹窗状态：对象树由 ui_core 统一删除，这里只复位指针 */
    if(m_upd.state == SERVICE_UPDATE_CHECKING || m_upd.state == SERVICE_UPDATE_DOWNLOADING)
    {
        service_update_cancel();
    }
    m_modal = NULL;
    m_upd_btn = NULL;
    m_upd_btn_label = NULL;
    m_upd_status = NULL;
    m_upd_track = NULL;
    m_upd_fill = NULL;
    m_modal_hint = NULL;
#if CONFIG_FILM_UI_INK
    m_upd_tag = NULL;
    m_upd_tag_label = NULL;
#endif
    memset(m_about_val, 0, sizeof(m_about_val));
    m_page_root = NULL;
    atomic_store(&m_modal_active, 0);

    sys_logi(APP_SET_TAG, "destroy settings page");
}

/*********************************************************************
 * 「关于」弹窗
 *********************************************************************/

static const char *modal_about_value(uint8_t idx)
{
    switch(idx)
    {
    case 0: return m_about.panel[0]   ? m_about.panel   : "--";
    case 1: return m_about.storage[0] ? m_about.storage : "--";
    case 2: return m_about.fw[0]      ? m_about.fw      : SYS_FIRMWARE_VERSION;
    case 3: return m_about.hw[0]      ? m_about.hw      : "--";
    case 4: return m_about.dev[0]     ? m_about.dev     : "--";
    case 5: return m_about.net[0]     ? m_about.net     : "--";
    default: return "--";
    }
}

static const char *modal_update_text(void)
{
    static char buf[64];
    const char *ver = m_upd.version[0] ? m_upd.version : "";

    switch(m_upd.state)
    {
    case SERVICE_UPDATE_IDLE:
        return app_text("从 CI 检查并安装最新固件", "Check and install the latest CI build");

    case SERVICE_UPDATE_CHECKING:
        return app_text("正在检查 CI 最新构建…", "Checking the latest CI build...");

    case SERVICE_UPDATE_UP_TO_DATE:
        if(ver[0])
        {
            (void)snprintf(buf, sizeof(buf), app_text("已是最新版本 %s", "Up to date: %s"), ver);
            return buf;
        }
        return app_text("已是最新版本", "Already up to date");

    case SERVICE_UPDATE_DOWNLOADING:
        (void)snprintf(buf, sizeof(buf), app_text("正在下载 %s  %u%%", "Downloading %s  %u%%"),
                       ver[0] ? ver : "-", (unsigned)m_upd.progress);
        return buf;

    case SERVICE_UPDATE_APPLYING:
        return app_text("校验通过，正在重启…", "Verified, restarting...");

    case SERVICE_UPDATE_ERROR:
    default:
        switch(m_upd.error)
        {
        case SERVICE_UPDATE_ERR_WIFI_OFF:  return app_text("请先开启 WiFi", "Turn on WiFi first");
        case SERVICE_UPDATE_ERR_WIFI_CONN: return app_text("WiFi 未连接，请先连接网络", "WiFi not connected");
        case SERVICE_UPDATE_ERR_NO_CRED:   return app_text("未保存 WiFi 账号，请先配网", "No saved WiFi credentials");
        case SERVICE_UPDATE_ERR_NET:       return app_text("网络请求失败，请检查网络", "Network request failed");
        case SERVICE_UPDATE_ERR_HTTP:      return app_text("服务器返回异常", "Server returned an error");
        case SERVICE_UPDATE_ERR_MANIFEST:  return app_text("固件清单无效", "Invalid firmware manifest");
        case SERVICE_UPDATE_ERR_TARGET:    return app_text("没有匹配本机硬件的固件", "No firmware for this hardware");
        case SERVICE_UPDATE_ERR_SIZE:      return app_text("固件超出 OTA 分区容量", "Firmware exceeds OTA partition");
        case SERVICE_UPDATE_ERR_TIMEOUT:   return app_text("升级超时，请重试", "Upgrade timed out");
        case SERVICE_UPDATE_ERR_CANCEL:    return app_text("已取消", "Cancelled");
        case SERVICE_UPDATE_ERR_BUSY:      return app_text("设备正在传输其他内容", "Device is busy");
        case SERVICE_UPDATE_ERR_OTA:
        default:                           return app_text("写入固件失败", "Failed to write firmware");
        }
    }
}

static void set_modal_refresh_about(void)
{
    uint8_t i;

    for(i = 0; i < ABOUT_ROW_NUM; i++)
    {
        if(m_about_val[i] != NULL)
        {
            lv_label_set_text(m_about_val[i], modal_about_value(i));
        }
    }
}

static void set_modal_refresh_update(void)
{
    uint8_t busy;
    int32_t fill_w;

    if(m_modal == NULL)
    {
        return;
    }

    busy = (m_upd.state == SERVICE_UPDATE_CHECKING ||
            m_upd.state == SERVICE_UPDATE_DOWNLOADING ||
            m_upd.state == SERVICE_UPDATE_APPLYING);

#if CONFIG_FILM_UI_INK
    if(m_upd_btn_label != NULL)
    {
        if(m_upd.state == SERVICE_UPDATE_APPLYING)
        {
            lv_label_set_text(m_upd_btn_label, app_text("即将重启", "RESTARTING"));
        }
        else
        {
            lv_label_set_text(m_upd_btn_label,
                              busy ? app_text("处理中…", "WORKING...")
                                   : app_text("检查更新", "CHECK UPDATE"));
        }
    }
    if(m_upd_btn != NULL)
    {
        /* 空闲：实心黑按钮（黄字）；Busy：描边按钮（黑字） */
        lv_obj_set_style_bg_opa(m_upd_btn, busy ? LV_OPA_TRANSP : LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(m_upd_btn, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_border_color(m_upd_btn, lv_color_black(), LV_PART_MAIN);
    }
    if(m_upd_btn_label != NULL)
    {
        lv_obj_set_style_text_color(m_upd_btn_label,
                                    busy ? lv_color_black() : lv_color_white(), LV_PART_MAIN);
    }
    if(m_upd_tag != NULL && m_upd_tag_label != NULL)
    {
        const char *tag = "";

        if(m_upd.state == SERVICE_UPDATE_CHECKING || m_upd.state == SERVICE_UPDATE_DOWNLOADING)
        {
            tag = "CI";
        }
        else if(m_upd.state == SERVICE_UPDATE_UP_TO_DATE || m_upd.state == SERVICE_UPDATE_APPLYING)
        {
            tag = "OK";
        }
        else if(m_upd.state == SERVICE_UPDATE_ERROR)
        {
            tag = "ERR";
        }
        lv_obj_set_hidden(m_upd_tag, tag[0] == '\0');
        lv_label_set_text(m_upd_tag_label, tag);
    }
    if(m_upd_status != NULL)
    {
        lv_label_set_text(m_upd_status, modal_update_text());
    }
    if(m_upd_track != NULL)
    {
        lv_obj_set_hidden(m_upd_track, m_upd.state != SERVICE_UPDATE_DOWNLOADING);
    }
    if(m_upd_fill != NULL)
    {
        fill_w = 0;
        if(m_upd.state == SERVICE_UPDATE_DOWNLOADING)
        {
            fill_w = (m_upd.progress > 100 ? 100 : m_upd.progress);
        }
        lv_obj_set_width(m_upd_fill, (int32_t)(380 * fill_w / 100));
    }
    return;
#endif

    if(m_upd_btn_label != NULL)
    {
        if(m_upd.state == SERVICE_UPDATE_APPLYING)
        {
            lv_label_set_text(m_upd_btn_label, app_text("即将重启", "RESTARTING"));
        }
        else
        {
            lv_label_set_text(m_upd_btn_label,
                              busy ? app_text("处理中…", "WORKING...")
                                   : app_text("检查更新", "CHECK UPDATE"));
        }
    }
    if(m_upd_status != NULL)
    {
        lv_label_set_text(m_upd_status, modal_update_text());
    }
    if(m_upd_track != NULL)
    {
        lv_obj_set_hidden(m_upd_track, m_upd.state != SERVICE_UPDATE_DOWNLOADING);
    }
    if(m_upd_fill != NULL)
    {
        fill_w = 0;
        if(m_upd.state == SERVICE_UPDATE_DOWNLOADING)
        {
            fill_w = (m_upd.progress > 100 ? 100 : m_upd.progress);
        }
        lv_obj_set_width(m_upd_fill, (int32_t)(390 * fill_w / 100));
    }
}

#if CONFIG_FILM_UI_INK
/**
 * @brief Ink「关于」弹窗：收进黄卡内的卡片背面（白=透出黄卡底，黑=墨迹）
 */
static void set_ink_modal_open(void)
{
    lv_obj_t *panel;
    lv_obj_t *o;
    lv_obj_t *outer;
    uint8_t en = (app_language_get() == APP_LANGUAGE_EN);
    uint8_t i;

    if(m_modal != NULL || m_page_root == NULL)
    {
        return;
    }

    /* 覆盖整张黄卡：不透明“白”在 I1 层不落墨，等于露出黄卡底色并把列表盖住 */
    m_modal = ink_box(m_page_root, INK_CARD_X, INK_CARD_Y, INK_CARD_W, INK_CARD_H);
    lv_obj_set_style_bg_opa(m_modal, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(m_modal, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_radius(m_modal, 28, LV_PART_MAIN);

    (void)ink_ring_box(m_modal, 5, 5, INK_CARD_W - 10, INK_CARD_H - 10, 25, 3);

    /* 卡头：ABT 黑标 + 标题 + 版本药丸 + 点线 */
    panel = ink_fill_box(m_modal, 22, 26, 50, 29, 9);
    o = set_label(panel, &lv_font_unscii_16, lv_color_white(), "ABT");
    lv_obj_center(o);

    o = set_label(m_modal, app_font_hero(), lv_color_black(), app_text("关于", "ABOUT"));
    lv_obj_set_pos(o, 82, en ? 23 : 16);

    panel = ink_fill_box(m_modal, 340, 29, 70, 20, 10);
    o = set_label(panel, &lv_font_unscii_8, lv_color_white(), "v" SYS_FIRMWARE_VERSION);
    lv_obj_center(o);

    ink_dash_line(m_modal, 22, 65, 388, 2, 6, 6);

    /* 设备信息账目：6 行 + 虚线分隔 */
    for(i = 0; i < ABOUT_ROW_NUM; i++)
    {
        int32_t y = 72 + (int32_t)i * 29;
        const char *key = app_text(ABOUT_KEYS_ZH[i], ABOUT_KEYS_EN[i]);
        lv_obj_t *k = set_label(m_modal, app_font_small_text(key), lv_color_black(), key);
        lv_obj_t *v;

        lv_obj_align(k, LV_ALIGN_TOP_LEFT, 22, y + 6);
        v = set_label(m_modal, app_font_small(), lv_color_black(), "--");
        lv_obj_set_width(v, 250);
        lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
        lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -22, y + 6);
        m_about_val[i] = v;

        if(i + 1 < ABOUT_ROW_NUM)
        {
            ink_dash_line(m_modal, 22, y + 29, 388, 1, 10, 8);
        }
    }

    /* 检查更新按钮：状态决定实心/描边，样式交给 set_modal_refresh_update */
    m_upd_btn = ink_box(m_modal, 22, 258, 388, 42);
    lv_obj_set_style_radius(m_upd_btn, 12, LV_PART_MAIN);
    lv_obj_set_style_border_width(m_upd_btn, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(m_upd_btn, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_color(m_upd_btn, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(m_upd_btn, LV_OPA_COVER, LV_PART_MAIN);
    m_upd_btn_label = set_label(m_upd_btn,
                                en ? &lv_font_unscii_16 : &ui_font_18,
                                lv_color_white(), "");
    lv_obj_center(m_upd_btn_label);

    /* 状态行：小标（CI / OK / ERR）+ 文案，水平居中 */
    panel = ink_box(m_modal, 22, 310, 388, 24);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(panel, 6, LV_PART_MAIN);
    m_upd_tag = ink_fill_box(panel, 0, 0, 24, 16, 3);
    m_upd_tag_label = set_label(m_upd_tag, &lv_font_unscii_8, lv_color_white(), "CI");
    lv_obj_center(m_upd_tag_label);
    m_upd_status = set_label(panel, app_font_small(), lv_color_black(), "");

    /* 进度条（仅下载中显示） */
    m_upd_track = ink_box(m_modal, 22, 344, 388, 14);
    lv_obj_set_style_border_width(m_upd_track, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(m_upd_track, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_radius(m_upd_track, 7, LV_PART_MAIN);
    lv_obj_set_style_pad_all(m_upd_track, 2, LV_PART_MAIN);
    m_upd_fill = ink_box(m_upd_track, 0, 0, 0, 6);
    lv_obj_set_style_bg_color(m_upd_fill, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(m_upd_fill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(m_upd_fill, 3, LV_PART_MAIN);
    lv_obj_align(m_upd_fill, LV_ALIGN_LEFT_MID, 0, 0);

    /* 条码（装饰） */
    {
        static const uint8_t pat[22] = {
            3, 6, 3, 3, 9, 3, 6, 3, 3, 9, 6, 3, 3, 6, 3, 9, 3, 3, 6, 3, 3, 9,
        };
        int x = 24;

        for(unsigned k = 0; k < (sizeof(pat) / sizeof(pat[0])) && x <= 172; k++)
        {
            int w = pat[(k * 3u + 0u) % (sizeof(pat) / sizeof(pat[0]))];

            if(x + w > 172)
            {
                break;
            }
            if((k % 2u) == 0u)
            {
                (void)ink_fill_box(m_modal, x, 524, w, 26, 0);
            }
            x += w + 2;
        }
    }

    /* 圆章：双圈 + 两行小字 */
    outer = ink_ring_box(m_modal, 312, 468, 86, 86, 43, 3);
    (void)ink_ring_box(m_modal, 318, 474, 74, 74, 37, 1);
    o = set_label(outer, en ? &lv_font_unscii_16 : &ui_font_18, lv_color_black(),
                  app_text("CI\n更新", "CI\nBUILD"));
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(o);

    /* 弹窗内提示（外框底部页面级提示保持常驻） */
    m_modal_hint = set_label(m_modal, en ? &lv_font_unscii_8 : &ui_font_14, lv_color_black(),
                             app_text("确认键：检查更新    双击：返回",
                                      "ENTER: UPDATE    DBL: BACK"));
    lv_obj_set_width(m_modal_hint, 388);
    lv_obj_set_style_text_align(m_modal_hint, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(m_modal_hint, LV_ALIGN_BOTTOM_MID, 0, -19);

    m_upd.state = SERVICE_UPDATE_IDLE;
    m_upd.progress = 0;
    m_upd.error = SERVICE_UPDATE_ERR_NONE;
    m_upd.version[0] = '\0';

    atomic_store(&m_modal_active, 1);
    set_modal_refresh_about();
    set_modal_refresh_update();
    lv_obj_move_foreground(m_modal);

    (void)app_manager_post_ui_msg(APP_UI_REQ_ABOUT_SYNC, NULL, 0);
}
#endif /* CONFIG_FILM_UI_INK */

static void set_modal_open(void)
{
#if CONFIG_FILM_UI_INK
    set_ink_modal_open();
#else
    lv_obj_t *panel;
    lv_obj_t *title;
    lv_obj_t *ver;
    lv_obj_t *div;
    uint8_t i;

    if(m_modal != NULL || m_page_root == NULL)
    {
        return;
    }

    /* 整屏白底 + 居中描边面板：1-bit 下不透明遮罩最干净，也不会留下残影 */
    m_modal = lv_obj_create(m_page_root);
    lv_obj_remove_style_all(m_modal);
    lv_obj_set_scrollable(m_modal, false);
    lv_obj_set_size(m_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_pos(m_modal, 0, 0);
    lv_obj_set_style_bg_opa(m_modal, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(m_modal, lv_color_white(), LV_PART_MAIN);

    panel = lv_obj_create(m_modal);
    lv_obj_remove_style_all(panel);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_size(panel, 432, 470);
    lv_obj_center(panel);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(panel, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_black(), LV_PART_MAIN);

    title = set_label(panel, app_font_body(), lv_color_black(), app_text("关于", "ABOUT"));
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 20, 14);
    ver = set_label(panel, app_font_small(), lv_color_black(), SYS_FIRMWARE_VERSION);
    lv_obj_align(ver, LV_ALIGN_TOP_RIGHT, -20, 18);

    for(i = 0; i < ABOUT_ROW_NUM; i++)
    {
        int32_t y = 52 + (int32_t)i * 26;
        lv_obj_t *k = set_label(panel, app_font_small(), lv_color_black(),
                                app_text(ABOUT_KEYS_ZH[i], ABOUT_KEYS_EN[i]));
        lv_obj_t *v;

        lv_obj_set_pos(k, 20, y);
        v = set_label(panel, app_font_small(), lv_color_black(), "--");
        lv_obj_set_width(v, 280);
        lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
        lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -20, y);
        m_about_val[i] = v;
    }

    div = lv_obj_create(panel);
    lv_obj_remove_style_all(div);
    lv_obj_set_scrollable(div, false);
    lv_obj_set_size(div, 392, 2);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(div, lv_color_black(), LV_PART_MAIN);
    lv_obj_align(div, LV_ALIGN_TOP_MID, 0, 214);

    m_upd_btn = lv_obj_create(panel);
    lv_obj_remove_style_all(m_upd_btn);
    lv_obj_set_scrollable(m_upd_btn, false);
    lv_obj_set_size(m_upd_btn, 392, 38);
    lv_obj_align(m_upd_btn, LV_ALIGN_TOP_MID, 0, 228);
    lv_obj_set_style_bg_opa(m_upd_btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(m_upd_btn, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_border_width(m_upd_btn, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(m_upd_btn, lv_color_black(), LV_PART_MAIN);
    m_upd_btn_label = set_label(m_upd_btn, app_font_small(), lv_color_white(),
                                app_text("检查更新", "CHECK UPDATE"));
    lv_obj_center(m_upd_btn_label);

    m_upd_status = set_label(panel, app_font_small(), lv_color_black(), "");
    lv_obj_set_width(m_upd_status, 392);
    lv_label_set_long_mode(m_upd_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(m_upd_status, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(m_upd_status, LV_ALIGN_TOP_MID, 0, 278);

    m_upd_track = lv_obj_create(panel);
    lv_obj_remove_style_all(m_upd_track);
    lv_obj_set_scrollable(m_upd_track, false);
    lv_obj_set_size(m_upd_track, 392, 12);
    lv_obj_set_style_border_width(m_upd_track, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(m_upd_track, lv_color_black(), LV_PART_MAIN);
    lv_obj_align(m_upd_track, LV_ALIGN_TOP_MID, 0, 326);
    m_upd_fill = lv_obj_create(m_upd_track);
    lv_obj_remove_style_all(m_upd_fill);
    lv_obj_set_scrollable(m_upd_fill, false);
    lv_obj_set_size(m_upd_fill, 0, 10);
    lv_obj_set_style_bg_opa(m_upd_fill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(m_upd_fill, lv_color_black(), LV_PART_MAIN);
    lv_obj_align(m_upd_fill, LV_ALIGN_LEFT_MID, 0, 0);

    m_modal_hint = set_label(panel, app_font_small(), lv_color_black(),
                             app_text("确认键：检查更新    双击：返回",
                                      "ENTER: UPDATE    DBL: BACK"));
    lv_obj_align(m_modal_hint, LV_ALIGN_BOTTOM_MID, 0, -14);

    m_upd.state = SERVICE_UPDATE_IDLE;
    m_upd.progress = 0;
    m_upd.error = SERVICE_UPDATE_ERR_NONE;
    m_upd.version[0] = '\0';

    atomic_store(&m_modal_active, 1);
    set_modal_refresh_about();
    set_modal_refresh_update();
    lv_obj_move_foreground(m_modal);

    /* 页面（ui_task）不读服务层，信息由 app 任务采集后回投 */
    (void)app_manager_post_ui_msg(APP_UI_REQ_ABOUT_SYNC, NULL, 0);
#endif /* CONFIG_FILM_UI_INK */
}

static void set_modal_close(void)
{
    if(m_modal == NULL)
    {
        return;
    }

    /* 下载中途关闭 → 同步取消，避免用户以为已经退出、设备却在后台重启 */
    if(m_upd.state == SERVICE_UPDATE_CHECKING || m_upd.state == SERVICE_UPDATE_DOWNLOADING)
    {
        service_update_cancel();
    }

    lv_obj_delete(m_modal);
    m_modal = NULL;
    m_upd_btn = NULL;
    m_upd_btn_label = NULL;
    m_upd_status = NULL;
    m_upd_track = NULL;
    m_upd_fill = NULL;
    m_modal_hint = NULL;
#if CONFIG_FILM_UI_INK
    m_upd_tag = NULL;
    m_upd_tag_label = NULL;
#endif
    memset(m_about_val, 0, sizeof(m_about_val));
    atomic_store(&m_modal_active, 0);
}

static void settings_update_request(void)
{
    if(m_modal == NULL)
    {
        return;
    }
    if(m_upd.state == SERVICE_UPDATE_CHECKING ||
       m_upd.state == SERVICE_UPDATE_DOWNLOADING ||
       m_upd.state == SERVICE_UPDATE_APPLYING)
    {
        return;
    }

    m_upd.state = SERVICE_UPDATE_CHECKING;
    m_upd.progress = 0;
    m_upd.error = SERVICE_UPDATE_ERR_NONE;
    m_upd.version[0] = '\0';
    set_modal_refresh_update();

    (void)app_manager_post_ui_msg(APP_UI_REQ_UPDATE_CHECK, NULL, 0);
}

static void set_ui_on_key(input_press_type_t key)
{
    if(m_modal != NULL)
    {
        /* 弹窗打开时吃掉上下键；确认键 = 检查更新，双击由 app 层钩子关闭 */
        if(key == INPUT_PRESS_SHORT)
        {
            settings_update_request();
        }
        return;
    }

    switch(key)
    {
    case INPUT_PRESS_UP:    set_move(+1);   break;
    case INPUT_PRESS_DOWN:  set_move(-1);   break;
    case INPUT_PRESS_SHORT: set_toggle();   break;
    default:                                break;   // 长按/双击由 app_manager 处理（长按=休眠、双击=退回主菜单）
    }
}

static void set_ui_on_msg(uint32_t cmd, const void *data, uint8_t len)
{
    if(cmd == APP_UI_MSG_SETTINGS_SNAPSHOT && data != NULL && len == sizeof(settings_snapshot_t))
    {
        app_status_t st;

        memcpy(&m_snap, data, sizeof(m_snap));
        set_apply();

        /* 状态栏要的几项快照里都有，直接复用，省一次上行/下行往返 */
        st.bat_pct = m_snap.bat_pct;
        st.wifi_on = m_snap.wifi_on;
        st.wifi_conn = m_snap.wifi_conn;
        st.bt_on   = m_snap.bt_on;
        st.bt_conn = m_snap.bt_conn;
        st.nfc_on  = m_snap.nfc_on;
        st.nfc_emu = m_snap.nfc_emu;
        app_shell_apply(&m_shell, &st);
        return;
    }

    if(cmd == APP_UI_MSG_ABOUT_INFO && data != NULL && len == sizeof(app_about_info_t))
    {
        memcpy(&m_about, data, sizeof(m_about));
        set_modal_refresh_about();
        return;
    }

    if(cmd == APP_UI_MSG_UPDATE_STATUS && data != NULL && len == sizeof(app_update_status_t))
    {
        memcpy(&m_upd, data, sizeof(m_upd));
        set_modal_refresh_update();
        return;
    }

    if(cmd == APP_UI_MSG_MODAL_CLOSE)
    {
        set_modal_close();
        return;
    }

    (void)app_shell_handle_msg(&m_shell, cmd, data, len);
}

/*********************************************************************
 * GLOBAL VARIABLES
 */
static const app_ui_ops_t g_settings_ui_ops = {
    .create  = set_ui_create,
    .destroy = set_ui_destroy,
    .on_msg  = set_ui_on_msg,
    .on_key  = set_ui_on_key,
};

const app_entry_t g_app_settings_entry = {
    .id = APP_ID_SETTINGS,
    .name = "settings",
    .data_dir = NULL,
    .keys = APP_KEY_UP | APP_KEY_DOWN | APP_KEY_SHORT,   // 长按/双击由 app_manager 消费（休眠 / 返回）
    .tick_ms = 0,
    .events = NULL,
    .on_event = settings_on_event,
    .layer = APP_LAYER_UI,
    .ui_ops = &g_settings_ui_ops,
    /* 「关于」弹窗打开时，双击/BACK 先关弹窗；否则维持全局语义 */
    .on_back = settings_modal_on_back,
    .on_double = settings_modal_on_double,
};
