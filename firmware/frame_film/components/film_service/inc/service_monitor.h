#ifndef __SERVICE_MONITOR_H__
#define __SERVICE_MONITOR_H__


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
enum
{
    MSG_LED_MANAGER = 0x01,
    MSG_BATTERY_MANAGER,
    MSG_AUTO_SLEEP_MANAGER,
    MSG_ENTER_SLEEP,        // 手动休眠（确认键长按）：不经过休眠开关判定，直接进低功耗
    MSG_LED_PREVIEW,        // 灯效/灯色刚改：短时预览实际效果，之后恢复连接状态色
};

typedef struct
{
    uint8_t ID;
} monitor_msg_t;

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
extern void service_monitor_init(void);

/**
 * @brief 请求手动休眠（确认键长按）
 *
 * 不看休眠模式开关：用户明确按下的动作就该执行，那个开关管的是自动休眠。
 * 实际断电由 monitor 任务在唤醒条件解除后执行。
 */
extern void service_monitor_request_sleep(void);

/**
 * @brief 设置"无操作多久后自动休眠"（秒）
 *
 * 覆盖按唤醒原因给出的机型默认值；取值会被钳在 [10s, 3600s]。
 * 由 BLE 系统设置通道调用，设置值另由 service_param 持久化。
 */
extern void service_monitor_set_auto_sleep_timeout(uint32_t sec);

/**
 * @brief 设置 LED 呼吸亮度（1~100，百分比）
 *
 * 相对现有呼吸上限缩放（100 = 保持原有亮度），0 会被钳到 1。
 */
extern void service_monitor_set_led_brightness(uint8_t percent);

/**
 * @brief 立即触发一次 LED 重新评估（灯效/灯色/模式刚被修改时调用）
 *
 * 不调用也会在下一个 500ms 心跳生效；设置页和 BLE 写入后调用可获得即时反馈。
 */
extern void service_monitor_led_notify(void);

/**
 * @brief 灯效/灯色修改后预览 5 秒
 *
 * 蓝牙连接时灯通常固定为纯绿，改完灯效或颜色看不到结果；此接口让实际灯效
 * 临时显示 5 秒，再恢复正常的连接/低电状态色。常灭与自动熄灯期间不预览。
 */
extern void service_monitor_led_preview(void);

#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_MONITOR_H__ */
