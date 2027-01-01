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
 * FileName : /film_service/src/service_param.c
 * Author: Kiritro  Version: v0.1  Date: 2026/4/7
 * Description: 服务参数初始化
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <string.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "nvs_flash.h"
#include "esp_mac.h"

#include "sys_log.h"
#include "service_param.h"

/* 休眠模式默认值：经典固件保持开启，板级工程可覆盖（blu_ink 默认关闭） */
#ifndef SYS_DEFAULT_SLEEP_MODE
#define SYS_DEFAULT_SLEEP_MODE 1
#endif

/*********************************************************************
 * MACROS
 */
#define SERVICE_FACTORY_DEFAULT_FLAG                            (0x22)
/* 运行期设置独立键：与 FILMEXTRA 分开，升级后不会重置 LED 模式 / 蓝牙名 */
#define SERVICE_SETTING_NVS_KEY                                 "FILMSET"
/* LED 灯效/灯色独立键：不参与主参数与 EXTRA 布局 */
#define SERVICE_LED_CFG_NVS_KEY                                 "FILMLED"
/* 屏幕旋转独立键：不参与主参数与 EXTRA 布局 */
#define SERVICE_ROTATE_NVS_KEY                                  "FILMROT"

/*********************************************************************
* TYPEDEFS
*/


/*********************************************************************
 * CONSTANTS
 */


/*********************************************************************
 * LOCAL VARIABLES
 */
static void nvs_init(void);
static void nvs_param_save(void);
static void service_param_set_default(void);
static void service_param_extra_set_default(void);
static void nvs_extra_load(void);
static void nvs_extra_save(void);
static void service_param_setting_set_default(void);
static void nvs_setting_load(void);
static void nvs_setting_save(void);
static void service_led_cfg_set_default(void);
static void nvs_led_cfg_load(void);
static void nvs_led_cfg_save(void);
static void service_rotate_cfg_set_default(void);
static void nvs_rotate_cfg_load(void);
static void nvs_rotate_cfg_save(void);

/*********************************************************************
 * GLOBAL VARIABLES
 */
ServiceParam_Def_t g_service_param = {0};
ServiceExtra_Def_t g_service_param_extra = {0};
ServiceSetting_Def_t g_service_param_setting = {0};
ServiceLedCfg_Def_t g_service_param_led_cfg = {0};
ServiceRotateCfg_Def_t g_service_param_rotate = {0};

/*********************************************************************
 * LOCAL FUNCTIONS
 */


/*********************************************************************
 * GLOBAL FUNCTIONS
 */


/**
 * [service_param_init 初始化服务参数]
 */
void service_param_init(void)
{
    nvs_init();
    nvs_extra_load();
    nvs_setting_load();
    nvs_led_cfg_load();
    nvs_rotate_cfg_load();
    service_param_ensure_device_id();
}

/**
 * [service_param_ensure_device_id 确保设备唯一ID存在（无则用 MAC 生成并保存）]
 */
void service_param_ensure_device_id(void)
{
    if(g_service_param.network.film_device_id[0] != '\0')
    {
        return;
    }

    uint8_t mac[6];
    if(esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK)
    {
        sys_loge("param", "read mac failed");
        return;
    }

    snprintf(g_service_param.network.film_device_id,
             sizeof(g_service_param.network.film_device_id),
             "%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    nvs_param_save();
}

/**
 * [service_param_save 保存服务参数]
 */
void service_param_save(void)
{
    nvs_param_save();
}

/**
 * [service_param_reset 重置服务参数]
 */
void service_param_reset(void)
{
    service_param_set_default();
    nvs_param_save();
    service_param_extra_set_default();
    nvs_extra_save();
    service_param_setting_set_default();
    nvs_setting_save();
    service_led_cfg_set_default();
    nvs_led_cfg_save();
    service_rotate_cfg_set_default();
    nvs_rotate_cfg_save();
}

/**
 * [service_param_extra_save 保存附加设置]
 */
void service_param_extra_save(void)
{
    nvs_extra_save();
}

/**
 * [service_param_setting_save 保存运行期设置]
 */
void service_param_setting_save(void)
{
    nvs_setting_save();
}

/**
 * [service_param_setting_set_default 运行期设置默认值]
 */
static void service_param_setting_set_default(void)
{
    memset(&g_service_param_setting, 0, sizeof(g_service_param_setting));
    g_service_param_setting.ver = SERVICE_SETTING_VER;
    g_service_param_setting.auto_sleep_sec = SERVICE_SETTING_AUTO_SLEEP_UNSET;
    g_service_param_setting.led_brightness = SERVICE_LED_BRIGHTNESS_DEFAULT;
}

/**
 * [nvs_setting_load 读取运行期设置；缺失/版本不符/长度不符时重建默认值]
 */
static void nvs_setting_load(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    if(err != ESP_OK)
    {
        sys_loge("param", "setting nvs open failed: %s", esp_err_to_name(err));
        service_param_setting_set_default();
        return;
    }

    size_t required_size = sizeof(g_service_param_setting);
    err = nvs_get_blob(my_nvs_handle, SERVICE_SETTING_NVS_KEY,
                       &g_service_param_setting, &required_size);

    if(err != ESP_OK || required_size != sizeof(g_service_param_setting) ||
       g_service_param_setting.ver != SERVICE_SETTING_VER)
    {
        service_param_setting_set_default();
        err = nvs_set_blob(my_nvs_handle, SERVICE_SETTING_NVS_KEY,
                           &g_service_param_setting, sizeof(g_service_param_setting));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    /* 值域兜底：旧数据/脏数据 */
    if(g_service_param_setting.led_brightness < 1 ||
       g_service_param_setting.led_brightness > 100)
    {
        g_service_param_setting.led_brightness = SERVICE_LED_BRIGHTNESS_DEFAULT;
    }

    nvs_close(my_nvs_handle);
}

/**
 * [nvs_setting_save 保存运行期设置]
 */
static void nvs_setting_save(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    SYS_ERROR_CHECK(err);
    if(err == ESP_OK)
    {
        err = nvs_set_blob(my_nvs_handle, SERVICE_SETTING_NVS_KEY,
                           &g_service_param_setting, sizeof(g_service_param_setting));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    nvs_close(my_nvs_handle);
}

/**
 * [service_led_cfg_set_default LED 灯效默认值]
 */
static void service_led_cfg_set_default(void)
{
    memset(&g_service_param_led_cfg, 0, sizeof(g_service_param_led_cfg));
    g_service_param_led_cfg.ver = SERVICE_LED_CFG_VER;
    g_service_param_led_cfg.effect = SERVICE_LED_EFFECT_BREATH;
    g_service_param_led_cfg.breath_color = SERVICE_LED_DEFAULT_BREATH_COLOR;
    g_service_param_led_cfg.rainbow_color = SERVICE_LED_DEFAULT_RAINBOW_COLOR;
}

/**
 * [nvs_led_cfg_load 读取 LED 灯效配置；缺失/版本不符/长度不符时重建默认值]
 */
static void nvs_led_cfg_load(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    if(err != ESP_OK)
    {
        sys_loge("param", "led cfg nvs open failed: %s", esp_err_to_name(err));
        service_led_cfg_set_default();
        return;
    }

    size_t required_size = sizeof(g_service_param_led_cfg);
    err = nvs_get_blob(my_nvs_handle, SERVICE_LED_CFG_NVS_KEY,
                       &g_service_param_led_cfg, &required_size);

    if(err != ESP_OK || required_size != sizeof(g_service_param_led_cfg) ||
       g_service_param_led_cfg.ver != SERVICE_LED_CFG_VER)
    {
        service_led_cfg_set_default();
        err = nvs_set_blob(my_nvs_handle, SERVICE_LED_CFG_NVS_KEY,
                           &g_service_param_led_cfg, sizeof(g_service_param_led_cfg));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    if(g_service_param_led_cfg.effect >= SERVICE_LED_EFFECT_NUM)
    {
        g_service_param_led_cfg.effect = SERVICE_LED_EFFECT_BREATH;
    }

    nvs_close(my_nvs_handle);
}

/**
 * [nvs_led_cfg_save 保存 LED 灯效配置]
 */
static void nvs_led_cfg_save(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    SYS_ERROR_CHECK(err);
    if(err == ESP_OK)
    {
        err = nvs_set_blob(my_nvs_handle, SERVICE_LED_CFG_NVS_KEY,
                           &g_service_param_led_cfg, sizeof(g_service_param_led_cfg));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    nvs_close(my_nvs_handle);
}

void service_led_cfg_save(void)
{
    nvs_led_cfg_save();
}

void service_led_cfg_get(ServiceLedCfg_Def_t *out)
{
    if(out != NULL)
    {
        *out = g_service_param_led_cfg;
    }
}

void service_led_cfg_set_effect(uint8_t effect)
{
    if(effect < SERVICE_LED_EFFECT_NUM)
    {
        g_service_param_led_cfg.effect = effect;
    }
}

void service_led_cfg_set_breath_color(uint32_t rgb)
{
    g_service_param_led_cfg.breath_color = rgb & 0xFFFFFFu;
}

void service_led_cfg_set_rainbow_color(uint32_t rgb)
{
    g_service_param_led_cfg.rainbow_color = rgb & 0xFFFFFFu;
}

/**
 * [service_rotate_cfg_set_default 屏幕旋转默认值]
 */
static void service_rotate_cfg_set_default(void)
{
    memset(&g_service_param_rotate, 0, sizeof(g_service_param_rotate));
    g_service_param_rotate.ver = SERVICE_ROTATE_VER;
    g_service_param_rotate.rotate180 = 1;   // Still 相框默认开启 180°
}

/**
 * [nvs_rotate_cfg_load 读取屏幕旋转配置；缺失/版本不符/长度不符时重建默认值]
 */
static void nvs_rotate_cfg_load(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    if(err != ESP_OK)
    {
        sys_loge("param", "rotate cfg nvs open failed: %s", esp_err_to_name(err));
        service_rotate_cfg_set_default();
        return;
    }

    size_t required_size = sizeof(g_service_param_rotate);
    err = nvs_get_blob(my_nvs_handle, SERVICE_ROTATE_NVS_KEY,
                       &g_service_param_rotate, &required_size);

    if(err != ESP_OK || required_size != sizeof(g_service_param_rotate) ||
       g_service_param_rotate.ver != SERVICE_ROTATE_VER)
    {
        service_rotate_cfg_set_default();
        err = nvs_set_blob(my_nvs_handle, SERVICE_ROTATE_NVS_KEY,
                           &g_service_param_rotate, sizeof(g_service_param_rotate));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    if(g_service_param_rotate.rotate180 > 1u)
    {
        g_service_param_rotate.rotate180 = 0;
    }

    nvs_close(my_nvs_handle);
}

/**
 * [nvs_rotate_cfg_save 保存屏幕旋转配置]
 */
static void nvs_rotate_cfg_save(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    SYS_ERROR_CHECK(err);
    if(err == ESP_OK)
    {
        err = nvs_set_blob(my_nvs_handle, SERVICE_ROTATE_NVS_KEY,
                           &g_service_param_rotate, sizeof(g_service_param_rotate));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    nvs_close(my_nvs_handle);
}

void service_param_rotate_save(void)
{
    nvs_rotate_cfg_save();
}

/**
 * [service_param_extra_set_default 附加设置默认值]
 */
static void service_param_extra_set_default(void)
{
    memset(&g_service_param_extra, 0, sizeof(g_service_param_extra));
    g_service_param_extra.ver = SERVICE_EXTRA_VER;
    g_service_param_extra.led_mode = SERVICE_LED_MODE_ALWAYS;
    g_service_param_extra.ble_name[0] = '\0';
}

/**
 * [nvs_extra_load 读取附加设置；缺失/版本不符/长度不符时重建默认值]
 */
static void nvs_extra_load(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    if(err != ESP_OK)
    {
        sys_loge("param", "extra nvs open failed: %s", esp_err_to_name(err));
        service_param_extra_set_default();
        return;
    }

    size_t required_size = sizeof(g_service_param_extra);
    err = nvs_get_blob(my_nvs_handle, SYS_M_NVS_KEY_EXTRA, &g_service_param_extra, &required_size);

    if(err != ESP_OK || required_size != sizeof(g_service_param_extra) ||
       g_service_param_extra.ver != SERVICE_EXTRA_VER)
    {
        service_param_extra_set_default();
        err = nvs_set_blob(my_nvs_handle, SYS_M_NVS_KEY_EXTRA,
                           &g_service_param_extra, sizeof(g_service_param_extra));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    nvs_close(my_nvs_handle);
}

/**
 * [nvs_extra_save 保存附加设置]
 */
static void nvs_extra_save(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    SYS_ERROR_CHECK(err);
    if(err == ESP_OK)
    {
        err = nvs_set_blob(my_nvs_handle, SYS_M_NVS_KEY_EXTRA,
                           &g_service_param_extra, sizeof(g_service_param_extra));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    nvs_close(my_nvs_handle);
}


/**
 * [service_param_set_default 设置服务参数默认值]
 */
static void service_param_set_default(void)
{
    // 设置服务参数默认值
    g_service_param.factory_flag = SERVICE_FACTORY_DEFAULT_FLAG;

    // 参数还原
    g_service_param.film.load_complete = 0;
    g_service_param.film.play_mode = 0;
    g_service_param.film.current_file_id = 0;

    g_service_param.sleep.sleep_mode = SYS_DEFAULT_SLEEP_MODE;  // 休眠模式默认值
    g_service_param.sleep.sleep_auto = 0;  // 自动唤醒默认关闭
    g_service_param.sleep.sleep_time = 10; // 默认10分钟

    // 网络参数重置
    g_service_param.network.wifi_enable = 0; // WiFi默认关闭
    g_service_param.network.film_heartbeat_interval = 5; // 默认5秒心跳间隔
    memset(g_service_param.network.wifi_ssid, 0, sizeof(g_service_param.network.wifi_ssid));
    memset(g_service_param.network.wifi_password, 0, sizeof(g_service_param.network.wifi_password));
    memset(g_service_param.network.film_api_url, 0, sizeof(g_service_param.network.film_api_url));
    memset(g_service_param.network.film_heartbeat_url, 0, sizeof(g_service_param.network.film_heartbeat_url));
    memset(g_service_param.network.film_device_id, 0, sizeof(g_service_param.network.film_device_id));
    memset(g_service_param.network.film_token, 0, sizeof(g_service_param.network.film_token));

    // BLE参数重置
    g_service_param.ble.ble_enable = 1; // BLE默认开启
    g_service_param.ble.ble_mode = 0; // BLE默认常开
}

/**
 * [nvs_init 初始化nvs]
 */
static void nvs_init(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        SYS_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    SYS_ERROR_CHECK(err);

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    SYS_ERROR_CHECK(err);

    int retry = 6;
    while(retry--)
    {
        size_t required_size = sizeof(g_service_param);
        err = nvs_get_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME, &g_service_param, &required_size);

        if(err == ESP_ERR_NVS_NOT_FOUND || g_service_param.factory_flag != SERVICE_FACTORY_DEFAULT_FLAG) //FACTORY RESET
        {
            service_param_set_default();

            err = nvs_set_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME, &g_service_param, sizeof(g_service_param));
            SYS_ERROR_CHECK(err);
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
        else
        {
            SYS_ERROR_CHECK(err);
            if(err == ESP_OK)
            {
                break;
            }
        }
        if(retry == 1)
        {
            SYS_ERROR_CHECK(nvs_flash_erase());
            err = nvs_flash_init();
        }
    }

    nvs_close(my_nvs_handle);
}

/**
 * [nvs_param_save 保存nvs参数]
 */
static void nvs_param_save(void)
{
    esp_err_t err;
    nvs_handle_t my_nvs_handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &my_nvs_handle);
    SYS_ERROR_CHECK(err);

    if(err == ESP_OK)
    {
        err = nvs_set_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME, &g_service_param, sizeof(g_service_param));
        SYS_ERROR_CHECK(err);

        if(err == ESP_OK)
        {
            err = nvs_commit(my_nvs_handle);
            SYS_ERROR_CHECK(err);
        }
    }

    nvs_close(my_nvs_handle);
}
