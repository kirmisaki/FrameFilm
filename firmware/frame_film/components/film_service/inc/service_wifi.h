#ifndef __SERVICE_WIFI_H__
#define __SERVICE_WIFI_H__


/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>

/*********************************************************************
 * CPPMIX
 */
#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */


/*********************************************************************
* TYPEDEFS
*/
typedef enum {
    WIFI_DOWNLOAD_IDLE = 0,
    WIFI_DOWNLOAD_DOWNLOADING,
    WIFI_DOWNLOAD_DONE,
    WIFI_DOWNLOAD_ERROR
} wifi_download_state_t;

/* WiFi 扫描：结果按 RSSI 从强到弱，最多返回 5 个（BLE 单包可容纳） */
#define SERVICE_WIFI_SCAN_MAX_AP        (5)

typedef struct
{
    char    ssid[33];
    int8_t  rssi;
    uint8_t authmode;
} service_wifi_scan_ap_t;

#define WIFI_SCAN_IDLE                  (0)
#define WIFI_SCAN_RUNNING               (1)
#define WIFI_SCAN_DONE                  (2)
#define WIFI_SCAN_ERROR                 (3)


/*********************************************************************
 * CONSTANTS
 */


/*********************************************************************
 * LOCAL VARIABLES
 */


/*********************************************************************
 * GLOBAL VARIABLES
 */


/*********************************************************************
 * LOCAL FUNCTIONS
 */


/*********************************************************************
 * GLOBAL FUNCTIONS
 */
extern void service_wifi_init(void);
extern void service_wifi_deinit(void);
extern void service_wifi_connect(void);
extern void service_wifi_disconnect(void);
extern uint8_t service_wifi_get_connect_status(void);
extern void service_wifi_clear_config(void);

/* 异步 WiFi 扫描：start 返回 0=已开始 1=正在扫描 2=WiFi未启用/初始化失败 3=任务创建失败 */
extern uint8_t service_wifi_scan_start(void);
extern uint8_t service_wifi_scan_get_state(void);
extern uint8_t service_wifi_scan_get_results(service_wifi_scan_ap_t *out, uint8_t max);

extern void service_wifi_download_start(void);
extern void service_wifi_download_url(const char *url);
extern uint8_t service_wifi_download_get_progress(void);
extern wifi_download_state_t service_wifi_download_get_state(void);

extern void service_wifi_heartbeat_start(void);


#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_WIFI_H__ */
