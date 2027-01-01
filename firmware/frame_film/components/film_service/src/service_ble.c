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
 * FileName : /film_service/src/service_ble.c
 * Author: Kiritro  Version: v0.1  Date: 2026/4/5
 * Description: ble gatt服务
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_system.h"
#include "esp_mac.h"
#include "esp_app_desc.h"

#include "sys_log.h"
#include "sys_hw.h"

#include "service_ble_gatts.h"
#include "service_ble.h"
#include "service_file.h"
#include "service_film.h"
#include "service_ota.h"
#include "service_param.h"
#include "service_monitor.h"
#include "service_wifi.h"
#include "service_log.h"

#include "hal_api.h"

/*********************************************************************
 * MACROS
 */
#define BLE_RESP_DATA_MAX          (192)

/* 系统设置 TLV 组包：TAG(1) + LEN(1) + VALUE，多字节大端 */
static uint8_t settings_tlv_put_u8(uint8_t *out, uint8_t tag, uint8_t v)
{
    out[0] = tag;
    out[1] = 1;
    out[2] = v;
    return 3;
}

static uint8_t settings_tlv_put_u16(uint8_t *out, uint8_t tag, uint16_t v)
{
    out[0] = tag;
    out[1] = 2;
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
    return 4;
}

static uint8_t settings_tlv_put_rgb(uint8_t *out, uint8_t tag, uint32_t rgb)
{
    out[0] = tag;
    out[1] = 3;
    out[2] = (uint8_t)(rgb >> 16);
    out[3] = (uint8_t)(rgb >> 8);
    out[4] = (uint8_t)rgb;
    return 5;
}

/* 经典固件支持的设置快照（TAG 与 Ark 共用） */
static uint8_t settings_snapshot_build(uint8_t *out, uint8_t max)
{
    uint8_t n = 0;
    uint16_t sleep_sec = g_service_param_setting.auto_sleep_sec;

    if(sleep_sec < 10u)
    {
        sleep_sec = 60u;   // 未设置时与固件默认值一致（1 分钟）
    }
    if((uint16_t)(n + 4u) <= max)
    {
        n += settings_tlv_put_u16(&out[n], BLE_SETTINGS_TAG_SLEEP_TIMEOUT, sleep_sec);
    }
    if((uint16_t)(n + 3u) <= max)
    {
        n += settings_tlv_put_u8(&out[n], BLE_SETTINGS_TAG_LED_BRIGHTNESS,
                                 g_service_param_setting.led_brightness);
    }
    if((uint16_t)(n + 3u) <= max)
    {
        n += settings_tlv_put_u8(&out[n], BLE_SETTINGS_TAG_LED_MODE,
                                 g_service_param_extra.led_mode);
    }
    if((uint16_t)(n + 3u) <= max)
    {
        n += settings_tlv_put_u8(&out[n], BLE_SETTINGS_TAG_LED_EFFECT,
                                 g_service_param_led_cfg.effect);
    }
    if((uint16_t)(n + 5u) <= max)
    {
        n += settings_tlv_put_rgb(&out[n], BLE_SETTINGS_TAG_LED_BREATH_COLOR,
                                  g_service_param_led_cfg.breath_color);
    }
    if((uint16_t)(n + 5u) <= max)
    {
        n += settings_tlv_put_rgb(&out[n], BLE_SETTINGS_TAG_LED_RAINBOW_COLOR,
                                  g_service_param_led_cfg.rainbow_color);
    }
    if((uint16_t)(n + 3u) <= max)
    {
        n += settings_tlv_put_u8(&out[n], BLE_SETTINGS_TAG_WIFI,
                                 g_service_param.network.wifi_enable ? 1u : 0u);
    }
    if((uint16_t)(n + 3u) <= max)
    {
        n += settings_tlv_put_u8(&out[n], BLE_SETTINGS_TAG_SLEEP_MODE,
                                 g_service_param.sleep.sleep_mode ? 1u : 0u);
    }
    if((uint16_t)(n + 3u) <= max)
    {
        n += settings_tlv_put_u8(&out[n], BLE_SETTINGS_TAG_AUTO_WAKE,
                                 g_service_param.sleep.sleep_auto ? 1u : 0u);
    }
    if((uint16_t)(n + 4u) <= max)
    {
        n += settings_tlv_put_u16(&out[n], BLE_SETTINGS_TAG_WAKE_INTERVAL,
                                  g_service_param.sleep.sleep_time);
    }
#if FRAMEFILM_STILL == 1
    if((uint16_t)(n + 3u) <= max)
    {
        n += settings_tlv_put_u8(&out[n], BLE_SETTINGS_TAG_ROTATE_180,
                                 g_service_param_rotate.rotate180 ? 1u : 0u);
    }
#endif
    return n;
}

/* 设备名固定前缀（机型识别用，用户只能改后缀）。
   完整名受广播名上限 29B 约束：不同机型前缀长度不同（blu_ink 的
   FRAMEFILMBLUINK- 已占 16B），后缀上限按前缀就地推算。 */
#define BLE_NAME_PREFIX            SYS_DEVICE_NAME "-"
#define BLE_NAME_PREFIX_LEN        (sizeof(BLE_NAME_PREFIX) - 1)
/* 后缀同时受两件事约束：广播名总长，以及参数缓冲（SERVICE_BLE_NAME_SUFFIX_MAX） */
#define BLE_NAME_SUFFIX_LIMIT      (BLE_DEVICE_NAME_MAX_BYTES - BLE_NAME_PREFIX_LEN)
#define BLE_NAME_SUFFIX_MAX        ((size_t)SERVICE_BLE_NAME_SUFFIX_MAX < (size_t)BLE_NAME_SUFFIX_LIMIT ? \
                                    (size_t)SERVICE_BLE_NAME_SUFFIX_MAX : (size_t)BLE_NAME_SUFFIX_LIMIT)

_Static_assert(BLE_NAME_PREFIX_LEN < BLE_DEVICE_NAME_MAX_BYTES,
               "BLE name prefix too long");


/*********************************************************************
 * TYPEDEFS
 */
#define BEL_SERVICE_TAG            "ble_service"

#define BLE_MSG_QUEUE_LENGTH       50
#define BLE_MSG_QUEUE_ITEM_SIZE    sizeof( ble_msg_t )

#define BLE_FILM_TRANS_IDLE       0
#define BLE_FILM_TRANS_STARTED    1
#define BLE_FILM_TRANS_RECV_NAME  2
#define BLE_FILM_TRANS_RECV_LEN   3
#define BLE_FILM_TRANS_RECV_DATA  4
#define BLE_FILM_TRANS_STOPPED    5

#define BLE_OTA_TRANS_IDLE        0
#define BLE_OTA_TRANS_STARTED     1
#define BLE_OTA_TRANS_RECV_LEN    2
#define BLE_OTA_TRANS_RECV_DATA   3
#define BLE_OTA_TRANS_STOPPED     4


/*********************************************************************
 * CONSTANTS
 */


/*********************************************************************
 * LOCAL VARIABLES
 */
static TaskHandle_t m_ble_task_hdl = NULL;
static QueueHandle_t m_ble_msg_hdl = NULL;
static uint8_t m_film_trans_state = BLE_FILM_TRANS_IDLE;
static uint8_t m_film_trans_filename[256];
static uint32_t m_film_trans_file_size = 0;
static uint32_t m_film_trans_received = 0;
static uint8_t m_film_trans_compressed = 0;  // 1=本次传输为 zlib 压缩流
static uint8_t m_ota_trans_state = BLE_OTA_TRANS_IDLE;
static uint32_t m_ota_trans_file_size = 0;
static uint32_t m_ota_trans_received = 0;
static char m_ble_device_name[BLE_DEVICE_NAME_MAX_BYTES + 1];


/*********************************************************************
 * GLOBAL VARIABLES
 */


/*********************************************************************
 * LOCAL FUNCTIONS
 */
static void ble_task_handle(void *pvParameters);
static uint8_t ble_checksum(uint8_t arr[], int len);
static void ble_cmd_process(ble_cmd_t *cmd);
static bool ble_name_suffix_valid(const uint8_t *bytes, size_t len);
static const char *ble_name_suffix_or_default(void);

/*********************************************************************
 * GLOBAL FUNCTIONS
 */



/**
 * [service_ble_init 初始化ble服务]
 */
void service_ble_init(void)
{
    // 初始化ble服务
    service_ble_gatt_server_init();
    service_ble_gatts_cmd_register_cb(service_ble_msg_gatts_cmd_send);

    if(m_ble_task_hdl == NULL)
    {
        if ( pdPASS != xTaskCreate( ble_task_handle, SYS_OS_NAME_BLE_TASK, SYS_OS_SIZE_BLE_TASK, NULL, SYS_OS_PRI_BLE_TASK, &m_ble_task_hdl ))
        {
            sys_loge(BEL_SERVICE_TAG, "ble task create error!");
        }
    }
}

/**
 * [service_ble_msg_send ble事件msg发送]
 * @param p_msg  [msg]
 * @param in_isr [is in interrupt]
 */
void service_ble_msg_send(void *p_msg, bool in_isr)
{
    /* The queue could not be created. */
    if(m_ble_msg_hdl != NULL)
    {
        if(in_isr == 0)
        {
            SYS_ERROR_CHECK((xQueueSend(m_ble_msg_hdl, p_msg, portMAX_DELAY) != pdPASS));
        }
        else /* Is In interrupt.*/
        {
            BaseType_t xHigherPriorityTaskWoken;
            /* No tasks have yet been unblocked. */
            xHigherPriorityTaskWoken = pdFALSE;

            /* Write the byte to the queue. xHigherPriorityTaskWoken will get set to
            pdTRUE if writing to the queue causes a task to leave the Blocked state,
            and the task leaving the Blocked state has a priority higher than the
            currently executing task (the task that was interrupted). */
            xQueueSendFromISR( m_ble_msg_hdl, p_msg, &xHigherPriorityTaskWoken );
            /* Now the buffer is empty, and the interrupt source has been cleared, a context
            switch should be performed if xHigherPriorityTaskWoken is equal to pdTRUE.
            NOTE: The syntax required to perform a context switch from an ISR varies from
            port to port, and from compiler to compiler. Check the web documentation and
            examples for the port being used to find the syntax required for your
            application. */
            portYIELD_FROM_ISR( xHigherPriorityTaskWoken );
        }
    }
}

/**
 * [service_ble_msg_gatts_cmd_send 发送命令获取msg]
 * @param p_data [命令buf]
 * @param len    [长度]
 */
void service_ble_msg_gatts_cmd_send( uint8_t const *p_data, uint16_t len )
{
    /* The queue could not be created. */
    if(m_ble_msg_hdl != NULL)
    {
        BaseType_t pxHigherPriorityTaskWoken = pdFALSE;

        ble_msg_t msg = {0};

        msg.ID = MSG_BLE_CH1_IN_CMD;
        msg.pdata = pvPortMalloc(len);
        msg.len = len;

        if(msg.pdata)
        {
            memcpy(msg.pdata, p_data, len);
            msg.len = len;
        }
        xQueueSendFromISR( m_ble_msg_hdl, &msg, &pxHigherPriorityTaskWoken );
        portYIELD_FROM_ISR( pxHigherPriorityTaskWoken );
    }
}

/**
 * [service_ble_msg_gatts_data_send 发送数据msg]
 * @param p_data [命令buf]
 * @param len    [长度]
 * @param ch     [val MSG_BLE_CH1_OUT_DATA MSG_BLE_CH2_OUT_DATA MSG_BLE_CH3_OUT_DATA]
 */
void service_ble_msg_gatts_data_send( uint8_t const *p_data, uint16_t len, uint8_t ch)
{
    /* The queue could not be created. */
    if(m_ble_msg_hdl != NULL)
    {
        BaseType_t pxHigherPriorityTaskWoken = pdFALSE;

        ble_msg_t msg = {0};

        msg.ID = ch;
        msg.pdata = pvPortMalloc(len);
        msg.len = len;

        if(msg.pdata)
        {
            memcpy(msg.pdata, p_data, len);
            msg.len = len;
        }
        xQueueSendFromISR( m_ble_msg_hdl, &msg, &pxHigherPriorityTaskWoken );
        portYIELD_FROM_ISR( pxHigherPriorityTaskWoken );
    }
}

static void ble_task_handle(void *pvParameters)
{
    m_ble_msg_hdl = xQueueCreate( BLE_MSG_QUEUE_LENGTH, BLE_MSG_QUEUE_ITEM_SIZE );
    SYS_ERROR_CHECK(m_ble_msg_hdl == NULL);

    for(;;)
    {
        ble_msg_t msg;
        SYS_ERROR_CHECK( xQueueReceive( m_ble_msg_hdl, (void *const)&msg, portMAX_DELAY ) != pdPASS );

        switch(msg.ID)
        {
        case MSG_BLE_CH1_IN_CMD :
        {
            if( msg.len )
            {
                if(msg.pdata[0] ==  BLE_CMD_HEAD)
                {
                    uint8_t sum = ble_checksum(msg.pdata, msg.len - 1);
                    // sys_logi(BEL_SERVICE_TAG, "sum:0x%02x", sum);

                    if(sum == msg.pdata[msg.len - 1])
                    {
                        ble_cmd_t cmd = {0};

                        cmd.ch = msg.pdata[1];
                        cmd.len = msg.pdata[2];
                        if(cmd.len == msg.len - 4)
                        {
                            cmd.pdata = msg.pdata + 3;
                            if(cmd.pdata)
                            {
                                ble_cmd_process(&cmd);
                            }
                        }
                    }
                }
                vPortFree(msg.pdata);
            }
            break;
        }
        case MSG_BLE_CH1_OUT_DATA :
        {
            if( msg.len )
            {
                service_ble_send_notify_data(BLE_NOTIFY_SEND_CH1, msg.pdata, msg.len);
                vPortFree(msg.pdata);
            }
            break;
        }
        case MSG_BLE_CH2_OUT_DATA :
        {
            if( msg.len )
            {
                service_ble_send_notify_data(BLE_NOTIFY_SEND_CH2, msg.pdata, msg.len);
                vPortFree(msg.pdata);
            }
            break;
        }
        case MSG_BLE_CH3_OUT_DATA :
        {
            if( msg.len )
            {
                service_ble_send_notify_data(BLE_NOTIFY_SEND_CH3, msg.pdata, msg.len);
                vPortFree(msg.pdata);
            }
            break;
        }
        case MSG_BLE_GAP_DISCONNECT:
            service_ble_gatts_dev_disconnect();
            break;
        default :
        {
            if( msg.len )
            {
                vPortFree(msg.pdata);
            }
            break;
        }
        }
    }
}

/* ---------------- 蓝牙设备名（0x54 / 0x55） ----------------
 * 完整名 = 编译期机型前缀 BLE_NAME_PREFIX + 可配置后缀；后缀持久化在
 * g_service_param_extra.ble_name。仅 gatts 在蓝牙初始化时取当前名，
 * 故改名要重启或关开蓝牙才会反映到广播上。 */

/* 后缀必须是 1..16 字节合法 UTF-8 + NUL：名字会进广播包与 GATT Device Name，
 * 且任何 BLE 中心设备都能写 0x55，不能信客户端。 */
static bool ble_name_suffix_valid(const uint8_t *bytes, size_t len)
{
    if(bytes == NULL || len <= 1 || len > BLE_NAME_SUFFIX_MAX + 1 || bytes[len - 1] != 0)
        return false;

    /* Validate UTF-8 scalar values and reject C0/C1 control characters. */
    for(size_t i = 0; i + 1 < len;)
    {
        uint32_t cp;
        uint8_t first = bytes[i++];
        size_t more;
        if(first < 0x80) { cp = first; more = 0; }
        else if(first >= 0xC2 && first <= 0xDF) { cp = first & 0x1F; more = 1; }
        else if(first >= 0xE0 && first <= 0xEF) { cp = first & 0x0F; more = 2; }
        else if(first >= 0xF0 && first <= 0xF4) { cp = first & 0x07; more = 3; }
        else return false;

        if(i + more > len - 1) return false;
        for(size_t j = 0; j < more; j++)
        {
            if((bytes[i] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (bytes[i++] & 0x3F);
        }
        if((more == 1 && cp < 0x80) || (more == 2 && cp < 0x800) ||
           (more == 3 && cp < 0x10000) || cp > 0x10FFFF ||
           (cp >= 0xD800 && cp <= 0xDFFF) || cp < 0x20 ||
           (cp >= 0x7F && cp <= 0x9F)) return false;
    }
    return true;
}

/* 返回有效后缀；未配置（空串）或存值非法时用蓝牙 MAC 派生，作为默认名。 */
static const char *ble_name_suffix_or_default(void)
{
    char *suffix = g_service_param_extra.ble_name;
    size_t stored = strnlen(suffix, sizeof(g_service_param_extra.ble_name)) + 1;
    if(ble_name_suffix_valid((const uint8_t *)suffix, stored))
    {
        return suffix;
    }

    if(suffix[0] != '\0')
    {
        sys_logw(BEL_SERVICE_TAG, "stored name invalid, fallback to MAC");
    }

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BT);
    snprintf(suffix, sizeof(g_service_param_extra.ble_name), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return suffix;
}

/* 按前缀 + 后缀拼完整名。显式截断，避免不同机型前缀长度触发
   -Wformat-truncation（blu_ink 的 FRAMEFILMBLUINK- 已占 16B）。 */
static void ble_device_name_build(const char *suffix)
{
    size_t prefix_len = BLE_NAME_PREFIX_LEN;
    size_t suffix_len = strnlen(suffix, BLE_NAME_SUFFIX_MAX);

    if(prefix_len + suffix_len > BLE_DEVICE_NAME_MAX_BYTES)
    {
        suffix_len = BLE_DEVICE_NAME_MAX_BYTES - prefix_len;
    }

    memcpy(m_ble_device_name, BLE_NAME_PREFIX, prefix_len);
    memcpy(m_ble_device_name + prefix_len, suffix, suffix_len);
    m_ble_device_name[prefix_len + suffix_len] = '\0';
}

void service_ble_device_name_init(void)
{
    ble_device_name_build(ble_name_suffix_or_default());
}

const char *service_ble_device_name_get(void)
{
    return m_ble_device_name;
}

uint8_t service_ble_device_name_set(const uint8_t *suffix, size_t payload_len)
{
    if(!ble_name_suffix_valid(suffix, payload_len)) return 1;

    memcpy(g_service_param_extra.ble_name, suffix, payload_len);
    g_service_param_extra.ble_name[payload_len - 1] = '\0'; /* 校验已保证末字节为 NUL */
    service_param_extra_save();

    ble_device_name_build(g_service_param_extra.ble_name);
    return 0;
}

void service_ble_send_resp(uint8_t ch, const uint8_t *data, uint8_t len)
{
    uint8_t frame[BLE_RESP_DATA_MAX + 4];
    uint8_t n = 0;

    if(len > BLE_RESP_DATA_MAX)
    {
        len = BLE_RESP_DATA_MAX;
    }

    frame[n++] = BLE_CMD_HEAD;
    frame[n++] = ch;
    frame[n++] = len;
    if(data != NULL && len > 0)
    {
        memcpy(&frame[n], data, len);
    }
    n = (uint8_t)(n + len);
    frame[n] = ble_checksum(frame, n);
    n++;

    service_ble_msg_gatts_data_send(frame, n, MSG_BLE_CH1_OUT_DATA);
}

static void ble_cmd_process(ble_cmd_t *cmd)
{
    if(cmd == NULL)
    {
        sys_logw(BEL_SERVICE_TAG, "cmd is NULL");
        return;
    }

    switch(cmd->ch)
    {
        case BLE_FILM_TRANS_CH_FILE_START :
        {
            if(m_film_trans_state == BLE_FILM_TRANS_IDLE || m_film_trans_state == BLE_FILM_TRANS_STOPPED)
            {
                m_film_trans_state = BLE_FILM_TRANS_STARTED;
                m_film_trans_received = 0;
                memset(m_film_trans_filename, 0, sizeof(m_film_trans_filename));
                m_film_trans_file_size = 0;
                m_film_trans_compressed = 0;
                sys_logi(BEL_SERVICE_TAG, "Film transfer started");
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state for FILE_START: %d", m_film_trans_state);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_NAME :
        {
            if(m_film_trans_state == BLE_FILM_TRANS_STARTED && cmd->len > 0)
            {
                memcpy(m_film_trans_filename, cmd->pdata, cmd->len);
                m_film_trans_filename[cmd->len] = '\0';
                m_film_trans_state = BLE_FILM_TRANS_RECV_NAME;
                sys_logi(BEL_SERVICE_TAG, "Received filename: %s", m_film_trans_filename);
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state or length for FILE_NAME: state=%d, len=%d", m_film_trans_state, cmd->len);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_LEN :
        {
            /* len=4：原始 film（向后兼容）；len=5 且 pdata[4]=0x5A：zlib 压缩流 */
            if(m_film_trans_state == BLE_FILM_TRANS_RECV_NAME &&
               (cmd->len == 4 || (cmd->len == 5 && cmd->pdata[4] == FILM_COMPRESSED_FLAG)))
            {
                m_film_trans_file_size = (cmd->pdata[0] << 24) | (cmd->pdata[1] << 16) | (cmd->pdata[2] << 8) | cmd->pdata[3];
                m_film_trans_compressed = (cmd->len == 5) ? 1 : 0;
                m_film_trans_state = BLE_FILM_TRANS_RECV_LEN;
                sys_logi(BEL_SERVICE_TAG, "Received file size: %d, compressed: %d",
                         m_film_trans_file_size, m_film_trans_compressed);

                service_file_save_start((const char*)m_film_trans_filename, m_film_trans_file_size,
                                        m_film_trans_compressed);
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state or length for FILE_LEN: state=%d, len=%d", m_film_trans_state, cmd->len);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_DATA :
        {
            if((m_film_trans_state == BLE_FILM_TRANS_RECV_LEN || m_film_trans_state == BLE_FILM_TRANS_RECV_DATA) && cmd->len > 0)
            {
                uint8_t *pdata_copy = (uint8_t*)pvPortMalloc(cmd->len);
                if(pdata_copy)
                {
                    memcpy(pdata_copy, cmd->pdata, cmd->len);
                    service_file_save_data((const char*)m_film_trans_filename, m_film_trans_file_size, pdata_copy, cmd->len);
                    m_film_trans_received += cmd->len;
                    m_film_trans_state = BLE_FILM_TRANS_RECV_DATA;
                }
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state or length for FILE_DATA: state=%d, len=%d", m_film_trans_state, cmd->len);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_STOP :
        {
            if(m_film_trans_state == BLE_FILM_TRANS_RECV_DATA)
            {
                // 静默保存 flag：0x04 LEN=1 DATA=[0x01] 时保存后不自动加载（批量上传用）
                uint8_t auto_load = 1;
                if(cmd->len == 1 && cmd->pdata[0] == 0x01)
                {
                    auto_load = 0;
                }
                service_file_save_stop(auto_load);
                sys_logi(BEL_SERVICE_TAG, "Film transfer stopped, received: %d/%d bytes", m_film_trans_received, m_film_trans_file_size);
                m_film_trans_state = BLE_FILM_TRANS_STOPPED;
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state for FILE_STOP: %d", m_film_trans_state);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_DELETE : // 删除文件
        {
            if(cmd->len == 1)
            {
                uint8_t file_id = cmd->pdata[0];
                sys_logi(BEL_SERVICE_TAG, "Delete file id: %d", file_id);
                service_file_delete(file_id);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_LIST : // 查询文件列表
        {
            uint32_t file_count = service_file_get_count();
            sys_logi(BEL_SERVICE_TAG, "File list count: %d", file_count);

            uint8_t *cmd_buf = pvPortMalloc(150);
            if(cmd_buf == NULL) break;

            for(uint32_t i = 0; i < file_count; i++)
            {
                memset(cmd_buf, 0, 150);

                char filename[256];
                if(service_file_get_filename_safe(i, filename, sizeof(filename)) != 0)
                {
                    sys_logw(BEL_SERVICE_TAG, "File list changed during query, abort at index: %d", i);
                    break;
                }
                uint8_t name_len = strlen(filename) + 1;

                cmd_buf[0] = BLE_CMD_HEAD;
                cmd_buf[1] = BLE_FILM_TRANS_CH_FILE_LIST;
                cmd_buf[2] = 2 + name_len;
                cmd_buf[3] = i & 0xff;
                cmd_buf[4] = name_len;

                memcpy(&cmd_buf[5], filename, name_len);

                uint8_t checksum = ble_checksum(cmd_buf, 5 + name_len);
                cmd_buf[5 + name_len] = checksum;

                service_ble_send_notify_data(BLE_NOTIFY_SEND_CH1, cmd_buf, 6 + name_len);

                vTaskDelay(50 / portTICK_PERIOD_MS);
            }

            vPortFree(cmd_buf);
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_DISPLAY : // 显示id对应的文件
        {
            if(cmd->len == 1)
            {
                uint8_t file_id = cmd->pdata[0];
                sys_logi(BEL_SERVICE_TAG, "Display file id: %d", file_id);
                service_film_display(file_id);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_FILE_DISPLAY_GET : // 查询当前显示的文件id
        {
            uint32_t current_id = service_film_get_current_id();
            sys_logi(BEL_SERVICE_TAG, "Current display file id: %d", current_id);

            uint8_t cmd_buf[5];
            cmd_buf[0] = BLE_CMD_HEAD;
            cmd_buf[1] = BLE_FILM_TRANS_CH_FILE_DISPLAY_GET;
            cmd_buf[2] = 1;
            cmd_buf[3] = current_id & 0xFF;
            cmd_buf[4] = ble_checksum(cmd_buf, 4);
            service_ble_msg_gatts_data_send(cmd_buf, sizeof(cmd_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_OTA_LEN :
        {
            if(m_ota_trans_state == BLE_OTA_TRANS_IDLE && cmd->len == 4)
            {
                m_ota_trans_file_size = (cmd->pdata[0] << 24) | (cmd->pdata[1] << 16) | (cmd->pdata[2] << 8) | cmd->pdata[3];
                m_ota_trans_received = 0;
                m_ota_trans_state = BLE_OTA_TRANS_RECV_LEN;
                sys_logi(BEL_SERVICE_TAG, "OTA file size: %d bytes", m_ota_trans_file_size);
                service_ota_start();
                service_set_length(m_ota_trans_file_size);
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state or length for OTA_LEN: state=%d, len=%d", m_ota_trans_state, cmd->len);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_OTA_DATA :
        {
            if((m_ota_trans_state == BLE_OTA_TRANS_RECV_LEN || m_ota_trans_state == BLE_OTA_TRANS_RECV_DATA) && cmd->len > 0)
            {
                service_ota_write(cmd->pdata, cmd->len);
                m_ota_trans_received += cmd->len;
                m_ota_trans_state = BLE_OTA_TRANS_RECV_DATA;
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state or length for OTA_DATA: state=%d, len=%d", m_ota_trans_state, cmd->len);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_OTA_START :
        {
            if(m_ota_trans_state == BLE_OTA_TRANS_IDLE)
            {
                m_ota_trans_state = BLE_OTA_TRANS_STARTED;
                m_ota_trans_received = 0;
                service_ota_start();
                sys_logi(BEL_SERVICE_TAG, "OTA started (without length)");
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state for OTA_START: %d", m_ota_trans_state);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_OTA_STOP :
        {
            if(m_ota_trans_state == BLE_OTA_TRANS_RECV_DATA || m_ota_trans_state == BLE_OTA_TRANS_RECV_LEN)
            {
                service_ota_stop();
                sys_logi(BEL_SERVICE_TAG, "OTA stopped, received: %d/%d bytes", m_ota_trans_received, m_ota_trans_file_size);
                m_ota_trans_state = BLE_OTA_TRANS_STOPPED;
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "Invalid state for OTA_STOP: %d", m_ota_trans_state);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_MODE : // Film模式切换
        {
            if(cmd->len == 1 && (cmd->pdata[0] == 0 || cmd->pdata[0] == 1 || cmd->pdata[0] == 2))
            {
                uint8_t mode = cmd->pdata[0];
                sys_logi(BEL_SERVICE_TAG, "Set play mode: %d", mode);
                g_service_param.film.play_mode = mode;
                service_param_save();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_MODE_GET : // Film模式查询
        {
            sys_logi(BEL_SERVICE_TAG, "Current play mode: %d", g_service_param.film.play_mode);
            uint8_t cmd_buf[6];
            cmd_buf[0] = BLE_CMD_HEAD;
            cmd_buf[1] = BLE_FILM_TRANS_CH_CTRL_MODE_GET;
            cmd_buf[2] = 1;
            cmd_buf[3] = g_service_param.film.play_mode & 0xFF;
            cmd_buf[4] = ble_checksum(cmd_buf, 4);
            service_ble_msg_gatts_data_send(cmd_buf, sizeof(cmd_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_RESET : // 重置
        {
            sys_logi(BEL_SERVICE_TAG, "Resetting parameters...");
            service_param_reset();
            vTaskDelay(100 / portTICK_PERIOD_MS);
            sys_reboot();
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_PWRREAD : // 读取电池电压
        {
            uint8_t *cmd = NULL;
            cmd = pvPortMalloc(BLE_CMD_LEN_MIN + 1);
            if(cmd)
            {
                cmd[0] = BLE_CMD_HEAD;
                cmd[1] = BLE_FILM_TRANS_CH_CTRL_PWRREAD;
                cmd[2] = 1;
                cmd[3] = hal_bat_get_percent();
                cmd[4] = ble_checksum(cmd, BLE_CMD_LEN_MIN);
                service_ble_msg_gatts_data_send(cmd, BLE_CMD_LEN_MIN + 1, MSG_BLE_CH1_OUT_DATA);
                vPortFree(cmd);
                cmd = NULL;
                sys_logi(BEL_SERVICE_TAG, "Battery level: %d%%", hal_bat_get_percent());
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_REBOOT : // 重启
        {
            sys_logi(BEL_SERVICE_TAG, "Rebooting...");
            sys_reboot();
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF : // 休眠模式开关
        {
            if(cmd->len == 1 && (cmd->pdata[0] == 0 || cmd->pdata[0] == 1))
            {
                uint8_t mode = cmd->pdata[0];
                sys_logi(BEL_SERVICE_TAG, "Set sleep mode: %s", mode ? "ON" : "OFF");
                g_service_param.sleep.sleep_mode = mode;
                service_param_save();
            }
            break;
        }         
        case BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET : // 休眠模式开关查询
        {
            sys_logi(BEL_SERVICE_TAG, "Sleep mode: %s", g_service_param.sleep.sleep_mode ? "ON" : "OFF");
            uint8_t resp_buf[6];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET;
            resp_buf[2] = 1;
            resp_buf[3] = g_service_param.sleep.sleep_mode & 0xFF;
            resp_buf[4] = ble_checksum(resp_buf, 4);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SLEEPMODE : // 定时唤醒开关
        {
            if(cmd->len == 1 && (cmd->pdata[0] == 0 || cmd->pdata[0] == 1))
            {
                uint8_t auto_wake = cmd->pdata[0];
                sys_logi(BEL_SERVICE_TAG, "Set auto wake: %s", auto_wake ? "ON" : "OFF");
                g_service_param.sleep.sleep_auto = auto_wake;
                service_param_save();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET : // 定时唤醒开关查询
        {
            sys_logi(BEL_SERVICE_TAG, "Auto wake: %s", g_service_param.sleep.sleep_auto ? "ON" : "OFF");
            uint8_t resp_buf[6];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET;
            resp_buf[2] = 1;
            resp_buf[3] = g_service_param.sleep.sleep_auto & 0xFF;
            resp_buf[4] = ble_checksum(resp_buf, 4);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME : // 定时唤醒时间（单位分钟）
        {
            if(cmd->len == 2)
            {
                uint16_t time_min = (cmd->pdata[0] << 8) | cmd->pdata[1];
                if(time_min >= 10 && time_min <= 2880)
                {
                    sys_logi(BEL_SERVICE_TAG, "Set sleep wake time: %d min", time_min);
                    g_service_param.sleep.sleep_time = time_min;
                    service_param_save();
                }
            }
            break;
        }   
        case BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET : // 定时唤醒时间查询（单位分钟）
        {
            sys_logi(BEL_SERVICE_TAG, "Sleep wake time: %d min", g_service_param.sleep.sleep_time);
            uint8_t resp_buf[7];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET;
            resp_buf[2] = 2;
            resp_buf[3] = (g_service_param.sleep.sleep_time >> 8) & 0xFF;
            resp_buf[4] = g_service_param.sleep.sleep_time & 0xFF;
            resp_buf[5] = ble_checksum(resp_buf, 5);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SDRESET : // SD卡格式化
        {
            sys_logi(BEL_SERVICE_TAG, "SD card format requested");
            int ret = hal_sd_format();
            uint8_t resp_buf[6];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_SDRESET;
            resp_buf[2] = 1;
            resp_buf[3] = (ret == 0) ? 0 : 1;
            resp_buf[4] = ble_checksum(resp_buf, 4);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            if(ret == 0)
            {
                sys_logi(BEL_SERVICE_TAG, "SD card formatted, rebooting...");
                vTaskDelay(500 / portTICK_PERIOD_MS);
                sys_reboot();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_START : // 启动 WiFi 扫描
        {
            uint8_t status = service_wifi_scan_start();
            service_ble_send_resp(cmd->ch, &status, 1);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_RESULT : // 查询 WiFi 扫描结果
        {
            uint8_t out[192];
            uint8_t state = service_wifi_scan_get_state();
            uint8_t n = 0;

            out[n++] = state;
            if(state == WIFI_SCAN_DONE)
            {
                service_wifi_scan_ap_t aps[SERVICE_WIFI_SCAN_MAX_AP];
                uint8_t count = service_wifi_scan_get_results(aps, SERVICE_WIFI_SCAN_MAX_AP);

                out[n++] = count;
                for(uint8_t i = 0; i < count; i++)
                {
                    uint8_t len = (uint8_t)strnlen(aps[i].ssid, sizeof(aps[i].ssid) - 1);

                    out[n++] = (uint8_t)aps[i].rssi;
                    out[n++] = aps[i].authmode;
                    out[n++] = len;
                    memcpy(&out[n], aps[i].ssid, len);
                    n = (uint8_t)(n + len);
                }
            }
            else
            {
                out[n++] = 0;
            }
            service_ble_send_resp(cmd->ch, out, n);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE : // WiFi开关设置
        {
            if(cmd->len == 1 && (cmd->pdata[0] == 0 || cmd->pdata[0] == 1))
            {
                uint8_t enable = cmd->pdata[0];
                sys_logi(BEL_SERVICE_TAG, "Set WiFi enable: %s", enable ? "ON" : "OFF");
                g_service_param.network.wifi_enable = enable;
                service_param_save();
                if(enable)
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
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET : // WiFi开关查询
        {
            sys_logi(BEL_SERVICE_TAG, "WiFi enable: %s", g_service_param.network.wifi_enable ? "ON" : "OFF");
            uint8_t resp_buf[6];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET;
            resp_buf[2] = 1;
            resp_buf[3] = g_service_param.network.wifi_enable & 0xFF;
            resp_buf[4] = ble_checksum(resp_buf, 4);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_SSID : // WiFi SSID设置
        {
            if(cmd->len > 0 && cmd->len < sizeof(g_service_param.network.wifi_ssid))
            {
                memset(g_service_param.network.wifi_ssid, 0, sizeof(g_service_param.network.wifi_ssid));
                memcpy(g_service_param.network.wifi_ssid, cmd->pdata, cmd->len);
                sys_logi(BEL_SERVICE_TAG, "Set WiFi SSID: %s", g_service_param.network.wifi_ssid);
                service_param_save();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET : // WiFi SSID查询
        {
            uint8_t ssid_len = strlen(g_service_param.network.wifi_ssid);
            sys_logi(BEL_SERVICE_TAG, "WiFi SSID: %s", g_service_param.network.wifi_ssid);
            uint8_t resp_ssid_len = 4 + ssid_len; // HEAD + CH + LEN + DATA
            uint8_t *resp_buf = pvPortMalloc(resp_ssid_len);
            if(resp_buf)
            {
                resp_buf[0] = BLE_CMD_HEAD;
                resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET;
                resp_buf[2] = ssid_len;
                if(ssid_len > 0)
                {
                    memcpy(&resp_buf[3], g_service_param.network.wifi_ssid, ssid_len);
                }
                resp_buf[3 + ssid_len] = ble_checksum(resp_buf, 3 + ssid_len);
                service_ble_msg_gatts_data_send(resp_buf, resp_ssid_len, MSG_BLE_CH1_OUT_DATA);
                vPortFree(resp_buf);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD : // WiFi 密码设置
        {
            if(cmd->len > 0 && cmd->len < sizeof(g_service_param.network.wifi_password))
            {
                memset(g_service_param.network.wifi_password, 0, sizeof(g_service_param.network.wifi_password));
                memcpy(g_service_param.network.wifi_password, cmd->pdata, cmd->len);
                sys_logi(BEL_SERVICE_TAG, "Set WiFi password");
                service_param_save();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET : // WiFi 密码查询
        {
            uint8_t pwd_len = strlen(g_service_param.network.wifi_password);
            sys_logi(BEL_SERVICE_TAG, "WiFi password query");
            uint8_t resp_pwd_len = 4 + pwd_len;
            uint8_t *resp_buf = pvPortMalloc(resp_pwd_len);
            if(resp_buf)
            {
                resp_buf[0] = BLE_CMD_HEAD;
                resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET;
                resp_buf[2] = pwd_len;
                if(pwd_len > 0)
                {
                    memcpy(&resp_buf[3], g_service_param.network.wifi_password, pwd_len);
                }
                resp_buf[3 + pwd_len] = ble_checksum(resp_buf, 3 + pwd_len);
                service_ble_msg_gatts_data_send(resp_buf, resp_pwd_len, MSG_BLE_CH1_OUT_DATA);
                vPortFree(resp_buf);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_API_URL : // HTTP下载film文件的API地址设置
        {
            if(cmd->len > 0 && cmd->len < sizeof(g_service_param.network.film_api_url))
            {
                memset(g_service_param.network.film_api_url, 0, sizeof(g_service_param.network.film_api_url));
                memcpy(g_service_param.network.film_api_url, cmd->pdata, cmd->len);
                sys_logi(BEL_SERVICE_TAG, "Set film API URL: %s", g_service_param.network.film_api_url);
                service_param_save();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET : // HTTP下载film文件的API地址查询
        {
            uint8_t url_len = strlen(g_service_param.network.film_api_url);
            sys_logi(BEL_SERVICE_TAG, "Film API URL: %s", g_service_param.network.film_api_url);
            uint8_t resp_url_len = 4 + url_len;
            uint8_t *resp_buf = pvPortMalloc(resp_url_len);
            if(resp_buf)
            {
                resp_buf[0] = BLE_CMD_HEAD;
                resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET;
                resp_buf[2] = url_len;
                if(url_len > 0)
                {
                    memcpy(&resp_buf[3], g_service_param.network.film_api_url, url_len);
                }
                resp_buf[3 + url_len] = ble_checksum(resp_buf, 3 + url_len);
                service_ble_msg_gatts_data_send(resp_buf, resp_url_len, MSG_BLE_CH1_OUT_DATA);
                vPortFree(resp_buf);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT : // 连接WiFi
        {
            sys_logi(BEL_SERVICE_TAG, "WiFi connect requested");
            service_wifi_connect();
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_DISCONNECT : // 断开WiFi连接
        {
            sys_logi(BEL_SERVICE_TAG, "WiFi disconnect requested");
            service_wifi_disconnect();
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET : // 查询WiFi连接状态
        {
            uint8_t status = service_wifi_get_connect_status();
            sys_logi(BEL_SERVICE_TAG, "WiFi connect status: %s", status ? "Connected" : "Disconnected");
            uint8_t resp_buf[6];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET;
            resp_buf[2] = 1;
            resp_buf[3] = status;
            resp_buf[4] = ble_checksum(resp_buf, 4);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_WIFI_CLEAR : // 清除网络配置信息
        {
            sys_logi(BEL_SERVICE_TAG, "WiFi config clear requested");
            service_wifi_clear_config();
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD : // 开始下载film文件
        {
            sys_logi(BEL_SERVICE_TAG, "Film download requested");
            service_wifi_download_start();
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE : // 查询下载状态
        {
            wifi_download_state_t state = service_wifi_download_get_state();
            uint8_t progress = service_wifi_download_get_progress();
            sys_logi(BEL_SERVICE_TAG, "Download state: %d, progress: %d%%", state, progress);
            uint8_t resp_buf[7];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE;
            resp_buf[2] = 2;
            resp_buf[3] = (uint8_t)state;
            resp_buf[4] = progress;
            resp_buf[5] = ble_checksum(resp_buf, 5);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL : // HTTP心跳地址设置
        {
            if(cmd->len > 0 && cmd->len < sizeof(g_service_param.network.film_heartbeat_url))
            {
                memset(g_service_param.network.film_heartbeat_url, 0, sizeof(g_service_param.network.film_heartbeat_url));
                memcpy(g_service_param.network.film_heartbeat_url, cmd->pdata, cmd->len);
                sys_logi(BEL_SERVICE_TAG, "Set heartbeat URL: %s", g_service_param.network.film_heartbeat_url);
                service_param_save();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL_GET : // HTTP心跳地址查询
        {
            uint8_t url_len = strlen(g_service_param.network.film_heartbeat_url);
            sys_logi(BEL_SERVICE_TAG, "Heartbeat URL: %s", g_service_param.network.film_heartbeat_url);
            uint8_t resp_url_len = 4 + url_len;
            uint8_t *resp_buf = pvPortMalloc(resp_url_len);
            if(resp_buf)
            {
                resp_buf[0] = BLE_CMD_HEAD;
                resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL_GET;
                resp_buf[2] = url_len;
                if(url_len > 0)
                {
                    memcpy(&resp_buf[3], g_service_param.network.film_heartbeat_url, url_len);
                }
                resp_buf[3 + url_len] = ble_checksum(resp_buf, 3 + url_len);
                service_ble_msg_gatts_data_send(resp_buf, resp_url_len, MSG_BLE_CH1_OUT_DATA);
                vPortFree(resp_buf);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL : // 心跳间隔设置
        {
            if(cmd->len == 1 && cmd->pdata[0] >= 5 && cmd->pdata[0] <= 180)
            {
                g_service_param.network.film_heartbeat_interval = cmd->pdata[0];
                sys_logi(BEL_SERVICE_TAG, "Set heartbeat interval: %ds", cmd->pdata[0]);
                service_param_save();
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET : // 心跳间隔查询
        {
            sys_logi(BEL_SERVICE_TAG, "Heartbeat interval: %ds", g_service_param.network.film_heartbeat_interval);
            uint8_t resp_buf[5];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET;
            resp_buf[2] = 1;
            resp_buf[3] = g_service_param.network.film_heartbeat_interval;
            resp_buf[4] = ble_checksum(resp_buf, 4);
            service_ble_msg_gatts_data_send(resp_buf, 5, MSG_BLE_CH1_OUT_DATA);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET : // 查询屏幕面板 ID 与分辨率
        {
            uint8_t resp_buf[9];
            resp_buf[0] = BLE_CMD_HEAD;
            resp_buf[1] = BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET;
            resp_buf[2] = 5;
            resp_buf[3] = EPD_PANEL_ID;
            resp_buf[4] = (EPD_WIDTH >> 8) & 0xFF;
            resp_buf[5] = EPD_WIDTH & 0xFF;
            resp_buf[6] = (EPD_HEIGHT >> 8) & 0xFF;
            resp_buf[7] = EPD_HEIGHT & 0xFF;
            resp_buf[8] = ble_checksum(resp_buf, 8);
            service_ble_msg_gatts_data_send(resp_buf, sizeof(resp_buf), MSG_BLE_CH1_OUT_DATA);
            sys_logi(BEL_SERVICE_TAG, "Screen info: panel_id=0x%02x, %d x %d", EPD_PANEL_ID, EPD_WIDTH, EPD_HEIGHT);
            break;
        }
        case BLE_FILM_TRANS_CH_BUILD_INFO_GET : // 构建信息（版本 / ELF 指纹 / OTA 槽）
        {
            if(cmd->len != 0)
            {
                break;
            }
            const esp_app_desc_t *desc = esp_app_get_description();
            uint32_t ota_max = service_ota_get_max_size();
            uint8_t data[37 + sizeof(desc->version) + sizeof(desc->project_name)] = {1};
            for(unsigned i = 0; i < 4; ++i)
            {
                data[1 + i] = (uint8_t)(ota_max >> (24 - i * 8));
            }
            memcpy(data + 5, desc->app_elf_sha256, 32);
            size_t version_len = strnlen(desc->version, sizeof(desc->version) - 1);
            size_t project_len = strnlen(desc->project_name, sizeof(desc->project_name) - 1);
            memcpy(data + 37, desc->version, version_len);
            memcpy(data + 38 + version_len, desc->project_name, project_len);
            service_ble_send_resp(cmd->ch, data, (uint8_t)(39 + version_len + project_len));
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_LED_MODE : // LED模式设置
        {
            if(cmd->len == 1 && cmd->pdata[0] < SERVICE_LED_MODE_NUM)
            {
                g_service_param_extra.led_mode = cmd->pdata[0];
                service_param_extra_save();
                service_monitor_led_notify();
            }
            uint8_t mode = g_service_param_extra.led_mode;
            service_ble_send_resp(cmd->ch, &mode, 1);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_LED_MODE_GET : // LED模式查询
        {
            uint8_t mode = g_service_param_extra.led_mode;
            service_ble_send_resp(cmd->ch, &mode, 1);
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SETTINGS : // 系统设置 TLV（写）
        {
            uint8_t off = 0;
            uint8_t changed = 0;
            uint8_t led_changed = 0;
            uint8_t led_preview = 0;
#if FRAMEFILM_STILL == 1
            uint8_t rotate_changed = 0;
#endif

            while((uint16_t)off + 2u <= cmd->len)
            {
                uint8_t tag = cmd->pdata[off];
                uint8_t vlen = cmd->pdata[off + 1u];
                const uint8_t *v;

                if((uint16_t)off + 2u + vlen > cmd->len)
                {
                    break;
                }
                v = &cmd->pdata[off + 2u];

                switch(tag)
                {
                case BLE_SETTINGS_TAG_SLEEP_TIMEOUT:
                    if(vlen == 2)
                    {
                        uint16_t sec = (uint16_t)(((uint16_t)v[0] << 8) | v[1]);
                        if(sec >= 10u && sec <= 3600u)
                        {
                            g_service_param_setting.auto_sleep_sec = sec;
                            service_monitor_set_auto_sleep_timeout(sec);
                            changed = 1;
                        }
                    }
                    break;
                case BLE_SETTINGS_TAG_LED_BRIGHTNESS:
                    if(vlen == 1 && v[0] >= 1u && v[0] <= 100u)
                    {
                        g_service_param_setting.led_brightness = v[0];
                        service_monitor_set_led_brightness(v[0]);
                        changed = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_LED_MODE:
                    if(vlen == 1 && v[0] < SERVICE_LED_MODE_NUM)
                    {
                        g_service_param_extra.led_mode = v[0];
                        service_param_extra_save();
                        changed = 1;
                        led_changed = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_LED_EFFECT:
                    if(vlen == 1 && v[0] < SERVICE_LED_EFFECT_NUM)
                    {
                        service_led_cfg_set_effect(v[0]);
                        led_changed = 1;
                        led_preview = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_LED_BREATH_COLOR:
                    if(vlen == 3)
                    {
                        service_led_cfg_set_breath_color(((uint32_t)v[0] << 16) |
                                                         ((uint32_t)v[1] << 8) | v[2]);
                        led_changed = 1;
                        led_preview = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_LED_RAINBOW_COLOR:
                    if(vlen == 3)
                    {
                        service_led_cfg_set_rainbow_color(((uint32_t)v[0] << 16) |
                                                          ((uint32_t)v[1] << 8) | v[2]);
                        led_changed = 1;
                        led_preview = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_WIFI:
                    if(vlen == 1 && v[0] <= 1u)
                    {
                        g_service_param.network.wifi_enable = v[0];
                        service_param_save();
                        if(v[0])
                        {
                            service_wifi_init();
                        }
                        else
                        {
                            service_wifi_disconnect();
                            service_wifi_deinit();
                        }
                        changed = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_SLEEP_MODE:
                    if(vlen == 1 && v[0] <= 1u)
                    {
                        g_service_param.sleep.sleep_mode = v[0];
                        service_param_save();
                        changed = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_AUTO_WAKE:
                    if(vlen == 1 && v[0] <= 1u)
                    {
                        g_service_param.sleep.sleep_auto = v[0];
                        service_param_save();
                        changed = 1;
                    }
                    break;
                case BLE_SETTINGS_TAG_WAKE_INTERVAL:
                    if(vlen == 2)
                    {
                        uint16_t min = (uint16_t)(((uint16_t)v[0] << 8) | v[1]);
                        if(min >= 10u && min <= 2880u)
                        {
                            g_service_param.sleep.sleep_time = min;
                            service_param_save();
                            changed = 1;
                        }
                    }
                    break;
#if FRAMEFILM_STILL == 1
                case BLE_SETTINGS_TAG_ROTATE_180:
                    if(vlen == 1 && v[0] <= 1u)
                    {
                        g_service_param_rotate.rotate180 = v[0];
                        service_param_rotate_save();
                        rotate_changed = 1;
                    }
                    break;
#endif
                default:
                    break;
                }
                off = (uint8_t)(off + 2u + vlen);
            }

            if(changed)
            {
                service_param_setting_save();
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
#if FRAMEFILM_STILL == 1
            if(rotate_changed)
            {
                service_film_display(service_film_get_current_id());
            }
#endif
            {
                uint8_t out[64];
                uint8_t n = settings_snapshot_build(out, (uint8_t)sizeof(out));
                service_ble_send_resp(cmd->ch, out, n);
            }
            break;
        }
        case BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET : // 系统设置 TLV（读）
        {
            uint8_t out[64];
            uint8_t n = settings_snapshot_build(out, (uint8_t)sizeof(out));
            service_ble_send_resp(cmd->ch, out, n);
            break;
        }
        case BLE_FILM_TRANS_CH_DEVICE_NAME_GET : // 查询蓝牙完整名
        case BLE_FILM_TRANS_CH_DEVICE_NAME_SET : // 设置蓝牙名后缀
        {
            uint8_t status = 0;
            if(cmd->ch == BLE_FILM_TRANS_CH_DEVICE_NAME_GET)
            {
                status = (cmd->len == 0) ? 0 : 1;
            }
            else
            {
                status = service_ble_device_name_set(cmd->pdata, cmd->len);
            }

            uint8_t response[1 + BLE_DEVICE_NAME_MAX_BYTES + 1] = {status};
            uint8_t response_len = 1;
            if(status == 0)
            {
                const char *name = service_ble_device_name_get();
                size_t name_len = strlen(name) + 1;
                memcpy(&response[1], name, name_len);
                response_len = (uint8_t)(response_len + name_len);
            }
            service_ble_send_resp(cmd->ch, response, response_len);
            break;
        }
        case BLE_FILM_TRANS_CH_CAPABILITIES_GET : // 能力协商
        {
            if(cmd->len != 0)
            {
                break;
            }
            /* version(1) + flags(4，大端)。flags 位定义与 Ark 对齐：
               bit1=WiFi 文件传输，bit6=硬件识别，bit16=灯效/灯色设置。
               本固件暂不支持 8bpp / 目录 / 校验 OTA。 */
            uint8_t caps[5] = {1, 0, 0, 0x00, 0x42};
            caps[2] |= 0x01;   /* bit16：支持 LED 灯效 / 呼吸色 / 渐变主色 */
            caps[2] |= 0x02;   /* bit17：支持 zlib 压缩 film 传输（FILE_LEN 5B flag） */
            service_ble_send_resp(cmd->ch, caps, sizeof(caps));
            break;
        }
        case BLE_FILM_TRANS_CH_HARDWARE_INFO_GET : // 硬件识别
        {
            if(cmd->len != 0)
            {
                break;
            }
            SysHwInfo_t info;
            sys_hw_get_info(&info);
            /* 与 Ark 一致：状态(1)+chip(2)+rev(2)+flash(4)+psram(4)+bus(1)+target+NUL */
            uint8_t data[14 + 32] = {1};
            data[1] = (uint8_t)(info.chip_id >> 8);
            data[2] = (uint8_t)info.chip_id;
            data[3] = (uint8_t)(info.chip_revision >> 8);
            data[4] = (uint8_t)info.chip_revision;
            for(unsigned i = 0; i < 4; ++i)
            {
                data[5 + i] = (uint8_t)(info.flash_bytes >> (24 - i * 8));
                data[9 + i] = (uint8_t)(info.psram_bytes >> (24 - i * 8));
            }
            data[13] = info.psram_bus;
            size_t target_len = strlen(info.target_id);
            if(target_len > 31)
            {
                target_len = 31;   /* 预留结尾 NUL 的 1 字节 */
            }
            memcpy(data + 14, info.target_id, target_len);
            service_ble_send_resp(cmd->ch, data, (uint8_t)(15 + target_len));
            break;
        }
        case BLE_FILM_TRANS_CH_LOG_STREAM_CTRL : // 蓝牙实时日志开关/查询
        {
            if(cmd->len == 1 && (cmd->pdata[0] == 0 || cmd->pdata[0] == 1))
            {
                service_log_stream_set(cmd->pdata[0]);
                uint8_t state = service_log_stream_get();
                service_ble_send_resp(cmd->ch, &state, 1);
            }
            else if(cmd->len == 0)
            {
                uint8_t state = service_log_stream_get();
                service_ble_send_resp(cmd->ch, &state, 1);
            }
            else
            {
                sys_logw(BEL_SERVICE_TAG, "log stream: bad payload (len=%u)", (unsigned)cmd->len);
            }
            break;
        }
        default :
        {
            break;
        }
    }
}

/**
 * [ble_checksum 和校验]
 * @param  arr [校验函数]
 * @param  len [校验长度]
 * @return     [校验值]
 */
static uint8_t ble_checksum(uint8_t arr[], int len)
{
    uint8_t sum = 0;
    for (int i = 0; i < len; i++)
    {
        sum += arr[i];
    }
    return sum;
}
