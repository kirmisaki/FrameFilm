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
 *
 * FileName : /film_service/src/service_update.c
 * Description : 设备侧固件在线检查（CI 最新构建）与 OTA 升级
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"

#include "sys_log.h"
#include "sys_cfg.h"
#include "sys_hw.h"

#include "service_ota.h"
#include "service_wifi.h"
#include "service_update.h"

/*********************************************************************
 * MACROS
 */
#define UPDATE_TAG              "svc_update"

/* CI 最新构建固定发布在这个 tag 下，清单与 OTA 镜像同名规则见 tools/ci。 */
#define UPDATE_MANIFEST_URL     "https://github.com/kirmisaki/FrameFilm/releases/download/" \
                                "ark-ci-latest/framefilm-ark-firmware.json"
#define UPDATE_ASSET_BASE       "https://github.com/kirmisaki/FrameFilm/releases/download/" \
                                "ark-ci-latest/"

#define UPDATE_MANIFEST_CAP     (16 * 1024)
#define UPDATE_TASK_STACK       (8192)
#define UPDATE_TASK_PRIO        (4)
#define UPDATE_POLL_MS          (200)
#define UPDATE_TIMEOUT_MS       (10 * 60 * 1000)

/*********************************************************************
* TYPEDEFS
*/
typedef struct {
    char ssid[64];
    char password[64];
    service_update_notify_t notify;
} update_args_t;

typedef struct {
    char *buf;
    uint32_t cap;
    uint32_t len;
} manifest_rx_t;

typedef struct {
    char version[24];
    char asset[40];
    uint32_t size;
    uint8_t sha[32];
    bool is_current;
} update_candidate_t;

/*********************************************************************
 * LOCAL VARIABLES
 */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static service_update_status_t s_status;
static bool s_busy;
static volatile bool s_cancel;

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static void update_task(void *arg);

static void update_publish(uint8_t state, uint8_t error, uint8_t progress,
                           const char *version, service_update_notify_t notify)
{
    service_update_status_t snap;

    portENTER_CRITICAL(&s_lock);
    s_status.state = state;
    s_status.error = error;
    s_status.progress = progress;
    if(version != NULL)
    {
        strlcpy(s_status.version, version, sizeof(s_status.version));
    }
    snap = s_status;
    portEXIT_CRITICAL(&s_lock);

    if(notify != NULL)
    {
        notify(&snap);
    }
}

static esp_err_t manifest_http_event(esp_http_client_event_t *evt)
{
    manifest_rx_t *rx = (manifest_rx_t *)evt->user_data;

    /* GitHub 会把 Releases 资产 302 到 release-assets.githubusercontent.com：
       把跳转目标打出来，便于区分是首跳失败还是 CDN 那跳失败 */
    if(evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key != NULL && evt->header_value != NULL &&
       strcasecmp(evt->header_key, "Location") == 0)
    {
        char loc[96];
        uint32_t len = (uint32_t)strlen(evt->header_value);
        uint32_t n = (len > sizeof(loc) - 1u) ? (sizeof(loc) - 1u) : len;

        memcpy(loc, evt->header_value, n);
        loc[n] = '\0';
        sys_logi(UPDATE_TAG, "redirect (%u B) -> %s", (unsigned)len, loc);
    }

    if(evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0 && rx != NULL)
    {
        if(rx->len + (uint32_t)evt->data_len >= rx->cap)
        {
            sys_logw(UPDATE_TAG, "manifest too large (>%u)", (unsigned)rx->cap);
            return ESP_FAIL;
        }
        memcpy(rx->buf + rx->len, evt->data, (size_t)evt->data_len);
        rx->len += (uint32_t)evt->data_len;
        rx->buf[rx->len] = '\0';
    }
    return ESP_OK;
}

/**
 * @brief 打印设备侧 DNS 与 github.com 的解析结果
 *
 * 用来区分"设备解析到错误 IP"和"网络本身连不上"：把这里的 IP 与
 * 电脑上 `nslookup github.com` 的结果对比即可。
 */
static void update_log_net_diag(void)
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_dns_info_t dns;
    struct addrinfo hints = {0};
    struct addrinfo *res = NULL;

    if(netif != NULL && esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK &&
       dns.ip.type == ESP_IPADDR_TYPE_V4)
    {
        sys_logi(UPDATE_TAG, "dns main: " IPSTR, IP2STR(&dns.ip.u_addr.ip4));
    }

    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if(getaddrinfo("github.com", "443", &hints, &res) == 0 && res != NULL)
    {
        char ip[16] = {0};
        struct sockaddr_in *sa = (struct sockaddr_in *)res->ai_addr;

        inet_ntoa_r(sa->sin_addr, ip, sizeof(ip));
        sys_logi(UPDATE_TAG, "github.com -> %s", ip);
        freeaddrinfo(res);
    }
    else
    {
        sys_logw(UPDATE_TAG, "resolve github.com failed");
    }
}

/**
 * @brief 拉取 CI 清单（HTTPS + 证书包）。返回 SERVICE_UPDATE_ERR_*
 */
static uint8_t update_fetch_manifest(char *buf, uint32_t cap, uint32_t *out_len)
{
    manifest_rx_t rx = {.buf = buf, .cap = cap, .len = 0};
    esp_http_client_config_t cfg = {
        .url = UPDATE_MANIFEST_URL,
        .timeout_ms = 20000,
        /* GitHub Releases 会 302 到 objects.githubusercontent.com 的签名地址：
           Location 头和重定向后的请求行（path + 超长 query）都可能超过默认 1KB，
           默认缓冲会报 "Out of buffer" / 截断 Location */
        .buffer_size = 4096,
        .buffer_size_tx = 4096,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = manifest_http_event,
        .user_data = &rx,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    esp_err_t err;

    if(client == NULL)
    {
        return SERVICE_UPDATE_ERR_NET;
    }

    err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if(err != ESP_OK)
    {
        sys_logw(UPDATE_TAG, "manifest request failed: %s", esp_err_to_name(err));
        return SERVICE_UPDATE_ERR_NET;
    }
    if(status != 200 || rx.len == 0)
    {
        sys_logw(UPDATE_TAG, "manifest http status=%d len=%u", status, (unsigned)rx.len);
        return SERVICE_UPDATE_ERR_HTTP;
    }

    *out_len = rx.len;
    return SERVICE_UPDATE_ERR_NONE;
}

static const char *json_str(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);

    return (cJSON_IsString(item) && item->valuestring != NULL) ? item->valuestring : NULL;
}

static bool json_u32(const cJSON *obj, const char *key, uint32_t *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);

    if(!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > 4294967295.0)
    {
        return false;
    }
    *out = (uint32_t)item->valuedouble;
    return true;
}

static int hex_nibble(char c)
{
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t bytes)
{
    size_t i;

    if(hex == NULL || strlen(hex) != bytes * 2u)
    {
        return false;
    }
    for(i = 0; i < bytes; i++)
    {
        int hi = hex_nibble(hex[i * 2u]);
        int lo = hex_nibble(hex[i * 2u + 1u]);

        if(hi < 0 || lo < 0)
        {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static void current_elf_sha_hex(char out[65])
{
    const esp_app_desc_t *desc = esp_app_get_description();
    size_t i;

    for(i = 0; i < sizeof(desc->app_elf_sha256); i++)
    {
        snprintf(out + i * 2u, 3, "%02x", (unsigned)desc->app_elf_sha256[i]);
    }
    out[64] = '\0';
}

/**
 * @brief 从清单里挑出匹配本机硬件的 OTA 条目。返回 SERVICE_UPDATE_ERR_*
 */
static uint8_t update_pick(const char *json, update_candidate_t *out)
{
    SysHwInfo_t hw;
    cJSON *root;
    const cJSON *firmwares;
    const cJSON *item;
    char cur_sha[65];
    bool found = false;

    sys_hw_get_info(&hw);
    if(hw.target_id == NULL || hw.target_id[0] == '\0')
    {
        return SERVICE_UPDATE_ERR_TARGET;
    }

    root = cJSON_Parse(json);
    if(root == NULL)
    {
        return SERVICE_UPDATE_ERR_MANIFEST;
    }

    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(root, "schemaVersion");
    const char *project = json_str(root, "project");
    firmwares = cJSON_GetObjectItemCaseSensitive(root, "firmwares");

    if(!cJSON_IsNumber(schema) || schema->valueint != 1 ||
       project == NULL || strcmp(project, SYS_PROJECT_NAME) != 0 ||
       !cJSON_IsArray(firmwares))
    {
        cJSON_Delete(root);
        return SERVICE_UPDATE_ERR_MANIFEST;
    }

    current_elf_sha_hex(cur_sha);

    cJSON_ArrayForEach(item, firmwares)
    {
        const char *target = json_str(item, "targetId");
        const char *asset = json_str(item, "asset");
        const char *sha_hex = json_str(item, "sha256");
        const char *elf_hex = json_str(item, "elfSha256");
        const char *psram_bus = json_str(item, "psramBus");
        const char *version = json_str(item, "displayVersion");
        uint32_t chip = 0, flash = 0, psram = 0, size = 0;

        if(target == NULL || strcmp(target, hw.target_id) != 0)
        {
            continue;
        }
        if(asset == NULL || asset[0] == '\0' || strlen(asset) >= sizeof(out->asset) ||
           strchr(asset, '/') != NULL || strchr(asset, '\\') != NULL)
        {
            cJSON_Delete(root);
            return SERVICE_UPDATE_ERR_MANIFEST;
        }
        if(!json_u32(item, "chipId", &chip) || !json_u32(item, "flashBytes", &flash) ||
           !json_u32(item, "psramBytes", &psram) || !json_u32(item, "size", &size) || size == 0)
        {
            cJSON_Delete(root);
            return SERVICE_UPDATE_ERR_MANIFEST;
        }
        if((uint16_t)chip != hw.chip_id || flash != hw.flash_bytes || psram != hw.psram_bytes)
        {
            cJSON_Delete(root);
            return SERVICE_UPDATE_ERR_TARGET;
        }
        if((hw.psram_bus == 1 && (psram_bus == NULL || strcmp(psram_bus, "quad") != 0)) ||
           (hw.psram_bus == 2 && (psram_bus == NULL || strcmp(psram_bus, "octal") != 0)))
        {
            cJSON_Delete(root);
            return SERVICE_UPDATE_ERR_TARGET;
        }
        if(!hex_to_bytes(sha_hex, out->sha, sizeof(out->sha)) ||
           elf_hex == NULL || strlen(elf_hex) != 64)
        {
            cJSON_Delete(root);
            return SERVICE_UPDATE_ERR_MANIFEST;
        }

        strlcpy(out->asset, asset, sizeof(out->asset));
        out->size = size;
        out->is_current = (strcasecmp(elf_hex, cur_sha) == 0);
        if(version != NULL)
        {
            strlcpy(out->version, version, sizeof(out->version));
        }
        found = true;
        break;
    }

    cJSON_Delete(root);
    return found ? SERVICE_UPDATE_ERR_NONE : SERVICE_UPDATE_ERR_TARGET;
}

static uint8_t map_direct_error(uint8_t direct_error)
{
    switch(direct_error)
    {
    case WIFI_DIRECT_ERR_CONNECT:       return SERVICE_UPDATE_ERR_NET;
    case WIFI_DIRECT_ERR_HTTP:          return SERVICE_UPDATE_ERR_HTTP;
    case WIFI_DIRECT_ERR_OTA:
    case WIFI_DIRECT_ERR_INTEGRITY:
    case WIFI_DIRECT_ERR_SAVE:
    case WIFI_DIRECT_ERR_RESTORE:
    case WIFI_DIRECT_ERR_RESOURCE:      return SERVICE_UPDATE_ERR_OTA;
    case WIFI_DIRECT_ERR_CANCELLED:     return SERVICE_UPDATE_ERR_CANCEL;
    case WIFI_DIRECT_ERR_READY_TIMEOUT: return SERVICE_UPDATE_ERR_TIMEOUT;
    default:                            return SERVICE_UPDATE_ERR_OTA;
    }
}

static void update_run(update_args_t *args)
{
    char *manifest = NULL;
    uint32_t len = 0;
    uint8_t error;
    update_candidate_t pick;
    char url[192];

    memset(&pick, 0, sizeof(pick));

    update_publish(SERVICE_UPDATE_CHECKING, SERVICE_UPDATE_ERR_NONE, 0, "", args->notify);

    update_log_net_diag();

    /* TLS 握手失败排查：mbedtls 走内部 RAM 时，这里能直接看出空量/碎片是否够 */
    sys_logi(UPDATE_TAG, "heap before TLS: internal free=%u largest=%u, psram free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    manifest = heap_caps_malloc(UPDATE_MANIFEST_CAP, MALLOC_CAP_SPIRAM);
    if(manifest == NULL)
    {
        update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_NET, 0, "", args->notify);
        return;
    }
    manifest[0] = '\0';

    error = update_fetch_manifest(manifest, UPDATE_MANIFEST_CAP, &len);
    if(error != SERVICE_UPDATE_ERR_NONE)
    {
        free(manifest);
        update_publish(SERVICE_UPDATE_ERROR, error, 0, "", args->notify);
        return;
    }
    if(s_cancel)
    {
        free(manifest);
        update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_CANCEL, 0, "", args->notify);
        return;
    }

    error = update_pick(manifest, &pick);
    free(manifest);
    if(error != SERVICE_UPDATE_ERR_NONE)
    {
        update_publish(SERVICE_UPDATE_ERROR, error, 0, "", args->notify);
        return;
    }
    if(s_cancel)
    {
        update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_CANCEL, 0,
                       pick.version, args->notify);
        return;
    }

    if(pick.is_current)
    {
        update_publish(SERVICE_UPDATE_UP_TO_DATE, SERVICE_UPDATE_ERR_NONE, 100,
                       pick.version, args->notify);
        return;
    }

    if(pick.size > service_ota_direct_max())
    {
        update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_SIZE, 0,
                       pick.version, args->notify);
        return;
    }

    snprintf(url, sizeof(url), UPDATE_ASSET_BASE "%s", pick.asset);
    sys_logi(UPDATE_TAG, "update to %s (%u bytes): %s",
             pick.version[0] ? pick.version : "?", (unsigned)pick.size, url);

    {
        uint8_t r = service_wifi_direct_ota_start(args->ssid, args->password, url, pick.size, pick.sha);

        if(r != 0)
        {
            sys_logw(UPDATE_TAG, "wifi direct OTA start failed: r=%u", (unsigned)r);
            update_publish(SERVICE_UPDATE_ERROR,
                           r == 1 ? SERVICE_UPDATE_ERR_BUSY : SERVICE_UPDATE_ERR_OTA,
                           0, pick.version, args->notify);
            return;
        }
    }

    int64_t deadline = esp_timer_get_time() + (int64_t)UPDATE_TIMEOUT_MS * 1000;
    uint8_t last_progress = 0xFF;

    for(;;)
    {
        wifi_direct_status_t st;

        if(s_cancel)
        {
            service_wifi_direct_cancel();
            update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_CANCEL, 0,
                           pick.version, args->notify);
            return;
        }

        service_wifi_direct_get_status(&st);
        if(st.state == WIFI_DIRECT_DOWNLOADING)
        {
            uint8_t progress = st.total ? (uint8_t)((uint64_t)st.received * 100u / st.total) : 0;

            if(progress != last_progress)
            {
                last_progress = progress;
                update_publish(SERVICE_UPDATE_DOWNLOADING, SERVICE_UPDATE_ERR_NONE, progress,
                               pick.version, args->notify);
            }
        }
        else if(st.state == WIFI_DIRECT_READY)
        {
            if(service_wifi_direct_ota_apply() == 0)
            {
                update_publish(SERVICE_UPDATE_APPLYING, SERVICE_UPDATE_ERR_NONE, 100,
                               pick.version, args->notify);
            }
            else
            {
                update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_OTA, 0,
                               pick.version, args->notify);
            }
            return;
        }
        else if(st.state == WIFI_DIRECT_ERROR)
        {
            update_publish(SERVICE_UPDATE_ERROR, map_direct_error(st.error), 0,
                           pick.version, args->notify);
            return;
        }
        else if(st.state == WIFI_DIRECT_CANCELLED)
        {
            update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_CANCEL, 0,
                           pick.version, args->notify);
            return;
        }

        if(esp_timer_get_time() > deadline)
        {
            service_wifi_direct_cancel();
            update_publish(SERVICE_UPDATE_ERROR, SERVICE_UPDATE_ERR_TIMEOUT, 0,
                           pick.version, args->notify);
            return;
        }

        vTaskDelay(pdMS_TO_TICKS(UPDATE_POLL_MS));
    }
}

static void update_task(void *arg)
{
    update_args_t *args = (update_args_t *)arg;

    update_run(args);

    portENTER_CRITICAL(&s_lock);
    s_busy = false;
    portEXIT_CRITICAL(&s_lock);

    free(args);
    vTaskDelete(NULL);
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */
int service_update_check_start(const char *ssid, const char *password, service_update_notify_t notify)
{
    update_args_t *args;

    if(ssid == NULL || ssid[0] == '\0')
    {
        sys_logw(UPDATE_TAG, "check start rejected: empty SSID");
        return 2;
    }

    portENTER_CRITICAL(&s_lock);
    if(s_busy)
    {
        portEXIT_CRITICAL(&s_lock);
        return 1;
    }
    s_busy = true;
    s_cancel = false;
    s_status = (service_update_status_t){.state = SERVICE_UPDATE_CHECKING};
    portEXIT_CRITICAL(&s_lock);

    args = calloc(1, sizeof(*args));
    if(args == NULL)
    {
        sys_loge(UPDATE_TAG, "check start failed: no memory");
        portENTER_CRITICAL(&s_lock);
        s_busy = false;
        portEXIT_CRITICAL(&s_lock);
        return 3;
    }
    strlcpy(args->ssid, ssid, sizeof(args->ssid));
    strlcpy(args->password, password == NULL ? "" : password, sizeof(args->password));
    args->notify = notify;

    if(xTaskCreate(update_task, "svc_update", UPDATE_TASK_STACK, args, UPDATE_TASK_PRIO, NULL) != pdPASS)
    {
        sys_loge(UPDATE_TAG, "check start failed: task create (stack=%u, internal free=%u largest=%u)",
                 (unsigned)UPDATE_TASK_STACK,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        free(args);
        portENTER_CRITICAL(&s_lock);
        s_busy = false;
        portEXIT_CRITICAL(&s_lock);
        return 3;
    }
    return 0;
}

void service_update_get_status(service_update_status_t *out)
{
    if(out == NULL)
    {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    *out = s_status;
    portEXIT_CRITICAL(&s_lock);
}

void service_update_cancel(void)
{
    s_cancel = true;
    if(service_wifi_direct_busy())
    {
        service_wifi_direct_cancel();
    }
}

bool service_update_busy(void)
{
    bool busy;

    portENTER_CRITICAL(&s_lock);
    busy = s_busy;
    portEXIT_CRITICAL(&s_lock);
    return busy;
}
