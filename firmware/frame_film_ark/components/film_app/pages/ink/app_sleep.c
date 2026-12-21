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
 * FileName : /film_app/pages/app_sleep.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/20
 * Description: 休眠卡（frame_film_ark 墨水屏冰箱贴 UI）：夜紫彩底 + 旋转黄卡「打烊 / 晚安」
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdio.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sys_log.h"
#include "hal_pwr.h"
#include "service_param.h"
#include "service_monitor.h"

#include "ui_core.h"
#include "ui_display.h"
#include "ui_bg.h"
#include "ui_fonts.h"
#include "app_typography.h"
#include "ui_ops.h"
#include "app_language.h"
#include "app_manager.h"
#include "app_sleep.h"

/*********************************************************************
 * MACROS
 */
#define APP_SLEEP_TAG       "app_sleep"

/* 入睡前的地板时间：切到休眠卡后先等这么久，再允许断电。
 *
 * 休眠卡是假彩色页：首帧要 ColorFast 整屏刷彩底（含清屏约 3~4.5s），之后才断电。
 * 旧 mono 页取 4s；彩底页取 6.5s 给 ColorFast 最坏情况留余量。
 * （EPD 在外设供电轨上，断电即停在半途，宁可多等一秒也不能刷到一半断电。） */
#define SP_DRAW_WAIT_MS     (6500)

/* 除地板时间外，还要等唤醒条件解除（ext0 电平触发，长按期间它一直是成立的）。
 * 这条只会让入睡**更晚**、不会更早，所以与地板时间是叠加关系而非二选一。 */
#define SP_RELEASE_MAX_MS   (15000)  // app 阻塞等待上限；超时后由 monitor 继续等松手
#define SP_POLL_MS          (50)

/*********************************************************************
 * LOCAL VARIABLES
 */
/* 定时唤醒信息（app 任务侧在展示前填好；假彩色卡不再显示，保留接口） */
static uint8_t  m_auto_on = 0;
static uint16_t m_minutes = 0;
static uint8_t  m_theme_live = 0;

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static void sleep_ui_create(lv_obj_t *root);
static void sleep_ui_destroy(void);
static void sleep_wait_ready(uint8_t wait_frame);

/*********************************************************************
 * GLOBAL VARIABLES
 */
/**
 * @brief UI 页面契约
 *
 * 本页无交互：睡眠期间没有按键语义（按确认键是硬件唤醒，不走软件）。
 */
static const app_ui_ops_t g_sleep_ui_ops = {
    .create  = sleep_ui_create,
    .destroy = sleep_ui_destroy,
    .on_msg  = NULL,
    .on_key  = NULL,
};

/*********************************************************************
 * LOCAL FUNCTIONS
 */

/**
 * @brief 彩底画布申请失败时的退化页：黑字白底，至少让用户看到"晚安"
 */
static void sleep_fallback(lv_obj_t *root)
{
    lv_obj_t *o;

    o = lv_label_create(root);
    lv_obj_set_style_text_font(o, app_font_hero(), LV_PART_MAIN);
    lv_obj_set_style_text_color(o, lv_color_black(), LV_PART_MAIN);
    lv_label_set_text(o, app_text("晚安", "GOOD NIGHT"));
    lv_obj_center(o);
}

static void sleep_ui_create(lv_obj_t *root)
{
    time_t now = time(NULL);
    struct tm tmv;
    uint8_t *frame;

    sys_logi(APP_SLEEP_TAG, "create sleep card (auto_wake=%u, %u min)",
             (unsigned)m_auto_on, (unsigned)m_minutes);

    frame = ui_display_bg_begin();
    if (frame == NULL)
    {
        sys_loge(APP_SLEEP_TAG, "background canvas unavailable, fallback to mono card");
        m_theme_live = 0;
        sleep_fallback(root);
        return;
    }

    if (localtime_r(&now, &tmv) != NULL)
    {
        ui_bg_sleep(frame, (uint8_t)(tmv.tm_mon + 1), (uint8_t)tmv.tm_mday,
                    (uint8_t)tmv.tm_wday,
                    app_language_get() == APP_LANGUAGE_EN ? 1u : 0u);
    }
    else
    {
        ui_bg_sleep(frame, 1, 1, UI_BG_WD_SUN,
                    app_language_get() == APP_LANGUAGE_EN ? 1u : 0u);
    }
    ui_display_bg_commit();
    m_theme_live = 1;

    /* 休眠卡全部内容（含墨迹与白字）都烘在彩底里，I1 层留空，不再产生任何刷新 */
}

static void sleep_ui_destroy(void)
{
    sys_logi(APP_SLEEP_TAG, "destroy sleep card");

    if (m_theme_live)
    {
        ui_display_bg_clear();
        m_theme_live = 0;
    }
}

/**
 * @brief 等"卡片已画完 + 唤醒条件已解除"（见 SP_DRAW_WAIT_MS 的说明）
 */
static void sleep_wait_ready(uint8_t wait_frame)
{
    TickType_t t0 = xTaskGetTickCount();
    TickType_t wait = wait_frame ? pdMS_TO_TICKS(SP_DRAW_WAIT_MS) : 0;
    TickType_t limit = pdMS_TO_TICKS(SP_RELEASE_MAX_MS);

    for(;;)
    {
        TickType_t elapsed = xTaskGetTickCount() - t0;

        if(!hal_pwr_wake_condition_met() && (elapsed >= wait))
        {
            return;
        }
        if(elapsed >= limit)
        {
            sys_logw(APP_SLEEP_TAG, "wake pin still active after %u ms, monitor will wait for release",
                     (unsigned)SP_RELEASE_MAX_MS);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(SP_POLL_MS));
    }
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

const app_ui_ops_t *app_sleep_ops(void)
{
    return &g_sleep_ui_ops;
}

void app_sleep_set_info(uint8_t auto_on, uint16_t minutes)
{
    m_auto_on = auto_on ? 1 : 0;
    m_minutes = minutes;
}

void app_sleep_present(uint8_t show_card, uint8_t from_armed_timer)
{
    if(show_card)
    {
        if(!ui_core_is_ready())
        {
            sys_logw(APP_SLEEP_TAG, "ui layer not ready, sleep without card");
            show_card = 0;
        }
        else
        {
            uint32_t wake_min;

            if(from_armed_timer)
                wake_min = hal_pwr_get_timer_wakeup();
            else
                wake_min = (g_service_param.sleep.sleep_auto && g_service_param.sleep.sleep_time > 0)
                           ? g_service_param.sleep.sleep_time : 0;
            app_sleep_set_info(wake_min > 0 ? 1 : 0, (uint16_t)wake_min);

            /* 出示休眠卡：ui_task 建页并做彩底 ColorFast（异步，故第 3 步按时间兜） */
            app_manager_sleep_show(app_sleep_ops());
        }
    }

    /* 等卡片画完（只画了卡才等）+ 唤醒条件解除 */
    sleep_wait_ready(show_card);
}

void app_sleep_run(uint8_t show_card)
{
    app_sleep_present(show_card, 0);

    /* 交给 monitor 任务走上既有的低功耗路径（停心跳 → 逐个 deinit → deep sleep） */
    sys_logi(APP_SLEEP_TAG, "entering low power (card=%u)", (unsigned)show_card);
    service_monitor_request_sleep();
}
