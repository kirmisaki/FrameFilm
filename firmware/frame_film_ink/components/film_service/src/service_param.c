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

/*********************************************************************
 * MACROS
 */
#define SERVICE_FACTORY_DEFAULT_FLAG                            (0x22)

/* app 状态 blob：6 字节头 + app 数据（app 数据上限见 service_param.h 的
 * SERVICE_PARAM_APP_DATA_MAX，各 app 以 _Static_assert 校验自身结构体不超限） */
#define SERVICE_PARAM_APP_MAGIC                                 (0xA55A)
#define SERVICE_PARAM_VER_V5                                    (5)
#define SERVICE_PARAM_V5_BLE_NAME_KEY                            "ble_name"
/* LED 灯效/灯色独立键：不参与主参数布局，升级不会重置 WiFi/时区/蓝牙名 */
#define SERVICE_LED_CFG_NVS_KEY                                 "FILMLED"

/*********************************************************************
* TYPEDEFS
*/
typedef struct __attribute__((packed))
{
    uint16_t magic;    // 0xA55A，不匹配视为无数据
    uint16_t size;     // 后续 app 数据有效字节数
    uint8_t  version;  // app 状态结构体版本
    uint8_t  rsvd;
} service_param_app_hdr_t;

/* v5 的唯一布局差异是 BLE 分组只有 ble_enable。沿用相同的分组类型和
 * 4 字节打包规则读取旧 blob，避免把新增的名称字段当作旧数据读取。 */
#pragma pack(4)
typedef struct
{
    uint8_t param_ver;
    ServiceSys_Def_t sys;
    ServiceSleep_Def_t sleep;
    ServiceNetwork_Def_t network;
    uint8_t ble_enable;
} service_param_v5_t;
#pragma pack()

/*********************************************************************
 * CONSTANTS
 */


/*********************************************************************
 * LOCAL VARIABLES
 */
static void nvs_init(void);
static void nvs_param_save(void);
static void service_param_set_default(void);
static void service_led_cfg_set_default(void);
static void nvs_led_cfg_load(void);
static void nvs_led_cfg_save(void);
static esp_err_t app_nvs_open(nvs_handle_t *handle);
static void app_key_build(char *key, size_t key_size, uint8_t app_id);

/*********************************************************************
 * GLOBAL VARIABLES
 */
ServiceParam_Def_t g_service_param = {0};
ServiceLedCfg_Def_t g_service_param_led_cfg = {0};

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
    nvs_led_cfg_load();
    service_param_ensure_device_id();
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
    nvs_handle_t handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if(err != ESP_OK)
    {
        sys_loge("param", "led cfg nvs open failed: %s", esp_err_to_name(err));
        service_led_cfg_set_default();
        return;
    }

    size_t size = sizeof(g_service_param_led_cfg);
    err = nvs_get_blob(handle, SERVICE_LED_CFG_NVS_KEY, &g_service_param_led_cfg, &size);
    if(err != ESP_OK || size != sizeof(g_service_param_led_cfg) ||
       g_service_param_led_cfg.ver != SERVICE_LED_CFG_VER)
    {
        service_led_cfg_set_default();
        err = nvs_set_blob(handle, SERVICE_LED_CFG_NVS_KEY,
                           &g_service_param_led_cfg, sizeof(g_service_param_led_cfg));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(handle);
            SYS_ERROR_CHECK(err);
        }
    }

    if(g_service_param_led_cfg.effect >= SERVICE_LED_EFFECT_NUM)
    {
        g_service_param_led_cfg.effect = SERVICE_LED_EFFECT_BREATH;
    }

    nvs_close(handle);
}

/**
 * [nvs_led_cfg_save 保存 LED 灯效配置]
 */
static void nvs_led_cfg_save(void)
{
    esp_err_t err;
    nvs_handle_t handle;

    err = nvs_open(SYS_M_NVS_NAMESPACE, NVS_READWRITE, &handle);
    SYS_ERROR_CHECK(err);
    if(err == ESP_OK)
    {
        err = nvs_set_blob(handle, SERVICE_LED_CFG_NVS_KEY,
                           &g_service_param_led_cfg, sizeof(g_service_param_led_cfg));
        SYS_ERROR_CHECK(err);
        if(err == ESP_OK)
        {
            err = nvs_commit(handle);
            SYS_ERROR_CHECK(err);
        }
    }

    nvs_close(handle);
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
 *
 * 上下文例外：本函数会调用 service_param_app_erase_all()，而 app 状态接口的约定是
 * “只在 app 任务上下文串行调用”。此处由 BLE 任务调用是安全的：
 *   1) 仅擦除 NVS，不读写任何 app 的 RAM 状态，不存在与 app 任务的数据竞争；
 *   2) 调用方随后立即 vTaskDelay + sys_reboot()，不会与正在运行的 app 状态机交错。
 * 除本场景外，请勿在 app 任务之外调用 service_param_app_* 系列接口。
 */
void service_param_reset(void)
{
    service_param_set_default();
    nvs_param_save();
    service_led_cfg_set_default();
    nvs_led_cfg_save();
    service_param_app_erase_all();
}


/**
 * [service_param_set_default 设置服务参数默认值]
 */
static void service_param_set_default(void)
{
    // 设置服务参数默认值
    g_service_param.param_ver = SERVICE_PARAM_VER;
    g_service_param.sys.factory_flag = SERVICE_FACTORY_DEFAULT_FLAG;
    /* 时区默认 UTC（= 改动前的行为）。想默认东八区就把它改成 +480。
       注意 localtime_r 依赖 TZ 环境变量，光设这个字段不生效 —— 由 service_time 应用。 */
    g_service_param.sys.tz_min = 0;
    g_service_param.sys.led_mode = SERVICE_LED_MODE_AUTO;

    g_service_param.sleep.sleep_mode = 1;  // 休眠模式默认开启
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
    memset(g_service_param.ble.ble_name, 0, sizeof(g_service_param.ble.ble_name)); // 空 = 未配置，用蓝牙 MAC 派生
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

    size_t stored_size = 0;
    err = nvs_get_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME, NULL, &stored_size);
    if(err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
    {
        SYS_ERROR_CHECK(err);
        nvs_close(my_nvs_handle);
        return;
    }

    if(err == ESP_OK && stored_size == sizeof(g_service_param))
    {
        ServiceParam_Def_t stored = {0};
        size_t size = sizeof(stored);
        err = nvs_get_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME, &stored, &size);
        if(err != ESP_OK)
        {
            SYS_ERROR_CHECK(err);
            nvs_close(my_nvs_handle);
            return;
        }
        if(err == ESP_OK && size == sizeof(stored) &&
           stored.param_ver == SERVICE_PARAM_VER &&
           stored.sys.factory_flag == SERVICE_FACTORY_DEFAULT_FLAG)
        {
            g_service_param = stored;
            nvs_close(my_nvs_handle);
            return;
        }
    }
    else if(err == ESP_OK && stored_size == sizeof(service_param_v5_t))
    {
        service_param_v5_t old = {0};
        size_t size = sizeof(old);
        err = nvs_get_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME, &old, &size);
        if(err != ESP_OK)
        {
            SYS_ERROR_CHECK(err);
            nvs_close(my_nvs_handle);
            return;
        }
        if(err == ESP_OK && size == sizeof(old) &&
           old.param_ver == SERVICE_PARAM_VER_V5 &&
           old.sys.factory_flag == SERVICE_FACTORY_DEFAULT_FLAG)
        {
            g_service_param = (ServiceParam_Def_t){
                .param_ver = SERVICE_PARAM_VER,
                .sys = old.sys,
                .sleep = old.sleep,
                .network = old.network,
            };
            g_service_param.ble.ble_enable = old.ble_enable;

            /* v5 的自定义后缀单独存放在同一 NVS namespace。缺失时保持空串，
             * 蓝牙初始化会沿用 MAC 派生的默认名。 */
            size_t name_size = sizeof(g_service_param.ble.ble_name);
            if(nvs_get_str(my_nvs_handle, SERVICE_PARAM_V5_BLE_NAME_KEY,
                           g_service_param.ble.ble_name, &name_size) != ESP_OK)
            {
                g_service_param.ble.ble_name[0] = '\0';
            }

            err = nvs_set_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME,
                               &g_service_param, sizeof(g_service_param));
            if(err == ESP_OK) err = nvs_commit(my_nvs_handle);
            /* 提交失败时必须中止启动：不能以 RAM 中的 v6 当作迁移成功，
             * 也不能让后续正常保存覆盖仍为 v5 的磁盘数据。 */
            ESP_ERROR_CHECK(err);
            nvs_close(my_nvs_handle);
            return;
        }
    }

    /* 未知旧版本、损坏的尺寸或无参数时沿用默认值。 */
    service_param_set_default();
    err = nvs_set_blob(my_nvs_handle, SYS_M_NVS_KEY_NAME,
                       &g_service_param, sizeof(g_service_param));
    if(err == ESP_OK) err = nvs_commit(my_nvs_handle);
    SYS_ERROR_CHECK(err);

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

/**
 * [app_nvs_open 打开 app 状态命名空间]
 */
static esp_err_t app_nvs_open(nvs_handle_t *handle)
{
    return nvs_open(SYS_M_NVS_APP_NAMESPACE, NVS_READWRITE, handle);
}

/**
 * [app_key_build 构造 app 状态 key：app<id>]
 */
static void app_key_build(char *key, size_t key_size, uint8_t app_id)
{
    snprintf(key, key_size, "%s%u", SYS_M_NVS_APP_KEY_PREFIX, (unsigned)app_id);
}

/**
 * [service_param_app_load 读取 app 状态；失败返回负值（调用方回落默认值）]
 */
int service_param_app_load(uint8_t app_id, void *buf, uint16_t size, uint8_t ver)
{
    if(app_id >= SERVICE_PARAM_APP_NUM || buf == NULL || size == 0 || size > SERVICE_PARAM_APP_DATA_MAX)
    {
        return -1;
    }

    nvs_handle_t handle;
    if(app_nvs_open(&handle) != ESP_OK)
    {
        return -1;
    }

    char key[16] = {0};
    app_key_build(key, sizeof(key), app_id);

    /* 先读进栈缓冲校验头部，避免校验失败时污染调用方的 app 状态 */
    uint8_t raw[sizeof(service_param_app_hdr_t) + SERVICE_PARAM_APP_DATA_MAX];
    size_t len = sizeof(raw);
    esp_err_t err = nvs_get_blob(handle, key, raw, &len);
    nvs_close(handle);

    if(err != ESP_OK)
    {
        sys_logi("param", "app%u state not found: %d", (unsigned)app_id, (int)err);
        return -1;
    }

    /* 长度不足以容纳头部时直接判为无数据：必须先判，再解头部，
       否则 len < sizeof(hdr) 时会读到 raw 中未初始化的字节 */
    if(len < sizeof(service_param_app_hdr_t))
    {
        sys_logw("param", "app%u state too short: len %u", (unsigned)app_id, (unsigned)len);
        return -1;
    }

    service_param_app_hdr_t hdr;
    memcpy(&hdr, raw, sizeof(hdr));

    if(hdr.magic != SERVICE_PARAM_APP_MAGIC || hdr.size != size || hdr.version != ver ||
       len < (sizeof(hdr) + size))
    {
        sys_logw("param", "app%u state invalid (magic %04x size %u/%u ver %u/%u len %u)",
                 (unsigned)app_id, hdr.magic, hdr.size, size, hdr.version, ver, (unsigned)len);
        return -1;
    }

    memcpy(buf, raw + sizeof(hdr), size);
    return 0;
}

/**
 * [service_param_app_save 保存 app 状态]
 */
int service_param_app_save(uint8_t app_id, const void *buf, uint16_t size, uint8_t ver)
{
    if(app_id >= SERVICE_PARAM_APP_NUM || buf == NULL || size == 0 || size > SERVICE_PARAM_APP_DATA_MAX)
    {
        return -1;
    }

    nvs_handle_t handle;
    if(app_nvs_open(&handle) != ESP_OK)
    {
        return -1;
    }

    uint8_t raw[sizeof(service_param_app_hdr_t) + SERVICE_PARAM_APP_DATA_MAX];
    service_param_app_hdr_t hdr = {
        .magic   = SERVICE_PARAM_APP_MAGIC,
        .size    = size,
        .version = ver,
        .rsvd    = 0,
    };
    memcpy(raw, &hdr, sizeof(hdr));
    memcpy(raw + sizeof(hdr), buf, size);

    char key[16] = {0};
    app_key_build(key, sizeof(key), app_id);

    esp_err_t err = nvs_set_blob(handle, key, raw, sizeof(hdr) + size);
    if(err == ESP_OK)
    {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    if(err != ESP_OK)
    {
        sys_logw("param", "app%u state save failed: %d", (unsigned)app_id, (int)err);
        return -1;
    }
    return 0;
}

/**
 * [service_param_app_erase 清除单个 app 状态]
 */
int service_param_app_erase(uint8_t app_id)
{
    if(app_id >= SERVICE_PARAM_APP_NUM)
    {
        return -1;
    }

    nvs_handle_t handle;
    if(app_nvs_open(&handle) != ESP_OK)
    {
        return -1;
    }

    char key[16] = {0};
    app_key_build(key, sizeof(key), app_id);

    esp_err_t err = nvs_erase_key(handle, key);
    if(err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND)
    {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    return (err == ESP_OK) ? 0 : -1;
}

/**
 * [service_param_app_erase_all 清除全部 app 状态（出厂重置）]
 */
void service_param_app_erase_all(void)
{
    for(uint8_t i = 0; i < SERVICE_PARAM_APP_NUM; i++)
    {
        service_param_app_erase(i);
    }

    nvs_handle_t handle;
    if(app_nvs_open(&handle) == ESP_OK)
    {
        if(nvs_erase_key(handle, SYS_M_NVS_APP_KEY_CURRENT) == ESP_OK)
        {
            nvs_commit(handle);
        }
        nvs_close(handle);
    }
}

/**
 * [service_param_app_current_get 读取上次运行的 app id；无记录返回 -1]
 */
int service_param_app_current_get(void)
{
    nvs_handle_t handle;
    if(app_nvs_open(&handle) != ESP_OK)
    {
        return -1;
    }

    uint8_t app_id = 0;
    esp_err_t err = nvs_get_u8(handle, SYS_M_NVS_APP_KEY_CURRENT, &app_id);
    nvs_close(handle);

    if(err != ESP_OK || app_id >= SERVICE_PARAM_APP_NUM)
    {
        return -1;
    }
    return (int)app_id;
}

/**
 * [service_param_app_current_set 记录当前运行的 app id]
 */
int service_param_app_current_set(uint8_t app_id)
{
    if(app_id >= SERVICE_PARAM_APP_NUM)
    {
        return -1;
    }

    nvs_handle_t handle;
    if(app_nvs_open(&handle) != ESP_OK)
    {
        return -1;
    }

    esp_err_t err = nvs_set_u8(handle, SYS_M_NVS_APP_KEY_CURRENT, app_id);
    if(err == ESP_OK)
    {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    return (err == ESP_OK) ? 0 : -1;
}
