#ifndef __APP_SETTINGS_H__
#define __APP_SETTINGS_H__

/*********************************************************************
 * INCLUDES
 */
#include "app_interface.h"

/*********************************************************************
 * CPPMIX
 */
#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */
/* 参数行取值方式 */
#define SET_KIND_BAR        (0)   // 电量条（只读）
#define SET_KIND_TEXT       (1)   // 纯文本（只读）
#define SET_KIND_TOGGLE     (2)   // 开关：ENTER 切换
#define SET_KIND_CYCLE      (3)   // 枚举：ENTER 在候选值间循环
#define SET_KIND_LINK       (4)   // 入口行（行尾 ">"）：ENTER 打开弹窗

/* 行数：设备信息 + NFC 开关（仅 NFC 机型） + 截图开关（仅支持截图的机型）
   + 系统参数 + app 参数（4 行 + GB 渲染 1 行，GB 只在编入模拟器的机型上出现） */
#if CONFIG_INK_SCREENSHOT
#define SETTINGS_HAS_SHOT   (1)
#else
#define SETTINGS_HAS_SHOT   (0)
#endif
#define SETTINGS_ROW_NUM    (17 + (SYS_NFC_ENABLE) + (SETTINGS_HAS_SHOT) + (SYS_GB_ENABLE))

/*********************************************************************
* TYPEDEFS
*/
/**
 * @brief 设置页快照
 *
 * **页面（ui_task）不直接读 g_service_param / WiFi / 电池等** —— 那些没有线程安全保证。
 * 由 settings app 在 app_task 侧采集成本结构，经 ui_core_post(APP_UI_MSG_SETTINGS_SNAPSHOT)
 * 下发给页面；页面只渲染。改动则反向上报 APP_UI_REQ_SETTINGS_APPLY。
 */
typedef struct {
    /* 只读展示（已格式化的 ASCII） */
    char    bat[12];        // "82%"
    char    wifi[24];       // "CONNECTED 2.4G"
    char    bt[24];         // "CONNECTED"
    char    panel[24];      // "E6 3.70\" 720x480"
    char    storage[24];    // "23 FILM / 1.2G FREE"
    char    fw[24];         // "1.0.0  SN 000001"
    uint8_t bat_pct;        // 电量条填充百分比
    uint8_t wifi_conn;      // WiFi 已连接 0/1（状态栏第二档：开启=空框、连接=实心）
    uint8_t bt_conn;        // 蓝牙已连接 0/1

    /* 可操作项当前值 */
    uint8_t sleep_mode;     // 0/1
    uint8_t sleep_auto;     // 0/1
    uint8_t wifi_on;        // 0/1
    uint8_t bt_on;          // 0/1
    uint8_t nfc_on;         // NFC 总开关 0/1（无 NFC 机型恒 0）
    uint8_t nfc_emu;        // NFC 正在模拟卡片 0/1
    uint8_t led_mode_sel;   // LED 模式候选下标（0=ALWAYS 1=OFF 2=AUTO）
    uint8_t led_effect_sel; // LED 灯效候选下标（0=呼吸 1=渐变）
    uint8_t wake_sel;       // WAKE INTERVAL 候选下标
    uint8_t sleep_timeout_sel; // 自动休眠超时候选下标
    uint8_t boot_page_sel;  // BOOT PAGE 候选下标（0=SHOW 1=SKIP）
    uint8_t start_app_sel;  // START APP 候选下标（app_start_t）
    uint8_t language_sel;   // 0=简体中文 1=English
    uint8_t screenshot_on;  // 返回键双击截图开关 0/1（默认 0）

    /* app 参数（IMG PLAY / IMG INTERVAL / ANIM LOOP / ANIM SPEED / GB RENDER）
       —— 归属 app 的参数，由 app_manager_param_get 读回、param_set 写回 */
    uint8_t img_play_sel;       // 图片播放模式候选下标
    uint8_t img_interval_sel;   // 图片自动切换间隔候选下标
    uint8_t anim_loop_sel;      // 动图播放模式候选下标
    uint8_t anim_speed_sel;     // 动图帧间隔（播放速度）候选下标
#if SYS_GB_ENABLE
    uint8_t gb_render_sel;      // GB 画面渲染模式候选下标（APP_GB_RENDER_*）
#endif
} settings_snapshot_t;

/*********************************************************************
 * GLOBAL VARIABLES
 */

/**
 * @brief 系统设置 app 接口实例（UI 层）
 */
extern const app_entry_t g_app_settings_entry;

/**
 * @brief 载入设置页持久化参数（自动休眠超时）并应用到 monitor
 *
 * 必须在首个 app 启动、可能触发自动休眠之前调用（见 film_app_init）。
 */
void app_settings_init(void);

/**
 * @brief BLE 系统设置通道（0x62 / 0x6F）的读写入口（app_task 上下文）
 *
 * 覆盖设备设置页里除 app 参数外的全部项：休眠超时、LED 亮度/模式、语言、
 * 开机画面、启动应用、截图、NFC、蓝牙、WiFi 与休眠开关。
 *
 * @param tlv TLV 列表（TAG 定义见 service_ble.h 的 BLE_SETTINGS_TAG_*）
 * @param len 列表长度
 */
void app_settings_ble_set(const uint8_t *tlv, uint8_t len);

/**
 * @brief 组当前设置快照 TLV（供 0x6F 查询与 0x62 写入后的回包）
 *
 * @return 写入字节数；0 表示缓冲不足
 */
uint8_t app_settings_ble_get(uint8_t *out, uint8_t max);

#ifdef __cplusplus
}
#endif

#endif /* __APP_SETTINGS_H__ */
