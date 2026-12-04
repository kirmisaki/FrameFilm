#ifndef __HAL_WIFI_H__
#define __HAL_WIFI_H__

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "esp_wifi_types.h"

/* WiFi driver and runtime STA configuration stay in HAL. */
esp_err_t hal_wifi_init(bool ram_storage);
void hal_wifi_deinit(void);
esp_err_t hal_wifi_connect(const char *ssid, const char *password);
esp_err_t hal_wifi_reconnect(void);
void hal_wifi_disconnect(void);
bool hal_wifi_initialized(void);
bool hal_wifi_connected(void);
/* 取 STA 当前 IPv4 地址（点分十进制）。未连接/未拿到 IP 时返回错误。 */
esp_err_t hal_wifi_get_ip(char *buf, size_t size);
esp_err_t hal_wifi_get_sta_config(wifi_config_t *config);
esp_err_t hal_wifi_set_sta_config(const wifi_config_t *config);
esp_err_t hal_wifi_set_ram_storage(bool ram_storage);
esp_err_t hal_wifi_get_power_save(wifi_ps_type_t *type);
esp_err_t hal_wifi_set_power_save(wifi_ps_type_t type);
/* Temporary direct-transfer AP; credentials are RAM-only. */
esp_err_t hal_wifi_softap_identity(char *ssid, size_t size);
esp_err_t hal_wifi_softap_start(const char *ssid, const char *password);
esp_err_t hal_wifi_softap_stop(void);
/* 阻塞扫描一次，返回前 max 个非隐藏 AP（按驱动原始顺序，调用方自行排序）。 */
typedef struct
{
    char    ssid[33];
    int8_t  rssi;
    uint8_t authmode;
} hal_wifi_scan_ap_t;

esp_err_t hal_wifi_scan(hal_wifi_scan_ap_t *out, uint8_t max, uint8_t *count);

/* 临时诊断：阻塞扫描一次并打印 SSID/信道/RSSI。 */
esp_err_t hal_wifi_scan_dump(void);
/* 临时诊断：打印 SoftAP 信道/带宽/已连 station 数。 */
void hal_wifi_softap_status(void);

#endif /* __HAL_WIFI_H__ */
