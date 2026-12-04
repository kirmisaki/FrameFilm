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

#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_MONITOR_H__ */
