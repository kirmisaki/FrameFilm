#ifndef __SERVICE_PARAM_H__
#define __SERVICE_PARAM_H__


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
typedef struct
{
    uint32_t current_file_id;  // 当前显示的文件ID
    uint8_t load_complete;     // 加载完成标志
    uint8_t play_mode;         // FILM模式（0：手动，1：本地切换 2.网络拉取）
} ServiceFilm_Def_t;

typedef struct
{
    uint8_t sleep_mode;        // 休眠模式开关 0：关闭 1：开启
    uint8_t sleep_auto;        // 定时唤醒开关 0：关闭 1：开启
    uint16_t sleep_time;       // 定时唤醒时间（单位分钟 10min - 48h(48*60min)）
} ServiceSleep_Def_t;

typedef struct
{
    uint8_t wifi_enable;       // WiFi开关 0：关闭 1：开启
    uint8_t film_heartbeat_interval; // 心跳间隔（单位秒 5s - 180s）
    char wifi_ssid[64];        // WiFi SSID（最大63字符）
    char wifi_password[64];    // WiFi 密码（最大63字符）
    char film_api_url[128];    // HTTP下载film文件的API地址
    char film_heartbeat_url[128]; // HTTP心跳地址，用于检查服务是否正常以及是否发起film下载
    char film_device_id[32];   // 设备唯一ID（MAC地址派生，与服务端 device_id 对应）
    char film_token[64];       // 服务端注册token（首次心跳下发，持久化避免认领后失联）
} ServiceNetwork_Def_t;

typedef struct
{
    uint8_t ble_enable;       // BLE开关 0：关闭 1：开启
    uint8_t ble_mode;         // BLE模式 0：常开 1：手动打开（休眠按键双击）
} ServiceBle_Def_t;

/* ---- 附加设置：故意放在独立 NVS 键，不并入 ServiceParam_Def_t ----
 * 改主结构体布局会触发整体重置，连带清掉 WiFi 配网等既有配置；
 * 这里只放"新增的、与配网无关"的设置。 */
#define SERVICE_LED_MODE_ALWAYS    (0)   // 常亮：灯效持续运行
#define SERVICE_LED_MODE_OFF       (1)   // 常灭：不亮
#define SERVICE_LED_MODE_AUTO      (2)   // 自动：断开且闲置超时后熄灭
#define SERVICE_LED_MODE_NUM       (3)

/* LED 灯效（与模式正交：模式管"什么时候亮"，灯效管"怎么亮"）。 */
#define SERVICE_LED_EFFECT_BREATH   (0)   // 呼吸：单色明暗往复
#define SERVICE_LED_EFFECT_RAINBOW  (1)   // 渐变：以主色为起点的全色相流动
#define SERVICE_LED_EFFECT_NUM      (2)

/* 蓝牙名后缀缓冲（不含机型前缀与 "-"）：1..16 字节 UTF-8 + NUL（缓冲 17B） */
#define SERVICE_BLE_NAME_SUFFIX_MAX                                (16)

#define SERVICE_EXTRA_VER                                          (1)

typedef struct
{
    uint8_t ver;                                            // 版本不符则重建默认值
    uint8_t led_mode;                                       // SERVICE_LED_MODE_*
    char ble_name[SERVICE_BLE_NAME_SUFFIX_MAX + 1];         // 蓝牙名后缀，空串 = 用 MAC 派生
} ServiceExtra_Def_t;

/* ---- 运行期可调设置：同样独立 NVS 键 ----
 * 不并入 ServiceExtra_Def_t：改它的尺寸/版本会让既有 LED 模式与蓝牙名一起被重置。
 * auto_sleep_sec = 0 表示"未设置"，沿用按唤醒原因给出的机型默认值。 */
#define SERVICE_SETTING_VER                                        (1)
#define SERVICE_LED_BRIGHTNESS_DEFAULT                             (10)    // 实际 WS2812 亮度上限（%），10 保持原观感
#define SERVICE_SETTING_AUTO_SLEEP_UNSET                           (0)

typedef struct
{
    uint8_t ver;                                            // 版本不符则重建默认值
    uint16_t auto_sleep_sec;                                // 自动休眠超时（秒），0 = 未设置
    uint8_t led_brightness;                                 // LED 亮度百分比 1~100
} ServiceSetting_Def_t;

/* ---- LED 灯效/灯色：独立 NVS key ----
 * 不并入 ServiceExtra_Def_t：改它的尺寸/版本会把 LED 模式与蓝牙名一起重置。 */
#define SERVICE_LED_CFG_VER                                        (1)
#define SERVICE_LED_DEFAULT_BREATH_COLOR                           (0xFFFFFF)  // 白
#define SERVICE_LED_DEFAULT_RAINBOW_COLOR                          (0x00FFFF)  // 青

typedef struct
{
    uint8_t ver;                                            // 版本不符则重建默认值
    uint8_t effect;                                         // SERVICE_LED_EFFECT_*
    uint32_t breath_color;                                  // 0xRRGGBB
    uint32_t rainbow_color;                                 // 0xRRGGBB，渐变主色
} ServiceLedCfg_Def_t;

/* ---- 屏幕旋转（Still 相框正放/反放）：独立 NVS key ---- */
#define SERVICE_ROTATE_VER                                         (2)

typedef struct
{
    uint8_t ver;                                            // 版本不符则重建默认值
    uint8_t rotate180;                                      // 0=正常 1=旋转 180°
} ServiceRotateCfg_Def_t;

#pragma pack(4)
typedef struct
{
    uint8_t factory_flag;
    ServiceFilm_Def_t film;
    ServiceSleep_Def_t sleep;
    ServiceNetwork_Def_t network;
    ServiceBle_Def_t ble;
} ServiceParam_Def_t; /*服务参数*/
#pragma pack()

/*********************************************************************
 * CONSTANTS
 */


/*********************************************************************
 * LOCAL VARIABLES
 */


/*********************************************************************
 * GLOBAL VARIABLES
 */
extern ServiceParam_Def_t g_service_param;
extern ServiceExtra_Def_t g_service_param_extra;
extern ServiceSetting_Def_t g_service_param_setting;
extern ServiceLedCfg_Def_t g_service_param_led_cfg;
extern ServiceRotateCfg_Def_t g_service_param_rotate;

/*********************************************************************
 * LOCAL FUNCTIONS
 */


/*********************************************************************
 * GLOBAL FUNCTIONS
 */
extern void service_param_init(void);
extern void service_param_save(void);
extern void service_param_reset(void);
extern void service_param_ensure_device_id(void);
extern void service_param_extra_save(void);
extern void service_param_setting_save(void);
extern void service_param_rotate_save(void);

/* LED 灯效配置：读取/写入（RAM），落盘由 service_led_cfg_save() 完成。 */
extern void service_led_cfg_save(void);
extern void service_led_cfg_get(ServiceLedCfg_Def_t *out);
extern void service_led_cfg_set_effect(uint8_t effect);
extern void service_led_cfg_set_breath_color(uint32_t rgb);
extern void service_led_cfg_set_rainbow_color(uint32_t rgb);


#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_PARAM_H__ */
