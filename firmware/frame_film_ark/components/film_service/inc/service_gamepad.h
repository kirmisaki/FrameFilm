#ifndef __SERVICE_GAMEPAD_H__
#define __SERVICE_GAMEPAD_H__

/*********************************************************************
 * 游戏手柄输入状态（BLE 0x75 GAMEPAD_INPUT 的落点）
 *
 * 全屏手柄把「当前按下的整帧位图」高频下发（无响应写、设备不回包）。
 * 这里只保存最近一次的位图 + 时间戳，由 app 层（GB 模拟器等）在自身
 * 任务里轮询读取。高频状态不适合走事件总线（每包都投递会淹没队列），
 * 因此用原子变量做单写多读。
 *********************************************************************/

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 位序与 ForFilm js/gamepad.js、协议文档 0x75 一致：1 = 按下 */
#define SERVICE_GAMEPAD_A       (1u << 0)
#define SERVICE_GAMEPAD_B       (1u << 1)
#define SERVICE_GAMEPAD_SELECT  (1u << 2)
#define SERVICE_GAMEPAD_START   (1u << 3)
#define SERVICE_GAMEPAD_RIGHT   (1u << 4)
#define SERVICE_GAMEPAD_LEFT    (1u << 5)
#define SERVICE_GAMEPAD_UP      (1u << 6)
#define SERVICE_GAMEPAD_DOWN    (1u << 7)
#define SERVICE_GAMEPAD_R       (1u << 8)
#define SERVICE_GAMEPAD_L       (1u << 9)
/* bit10 不是 GB 的按键，而是手柄界面上的「退出游戏」按钮：
 * 手机端点一下即下发，设备按「0→1 边沿」消费一次。
 * 放在 bit10 而不是复用某个 GB 键，是因为 8 个原生机按键在游戏里都有用途，
 * 借任何一个都会被游戏吃到（例如用 B 退出就会顺便在游戏里按一下 B）。 */
#define SERVICE_GAMEPAD_EXIT    (1u << 10)

/**
 * @brief 写入一帧手柄位图（BLE 0x75 收到即调用）
 */
void service_gamepad_set(uint16_t state);

/**
 * @brief 读取最近一帧手柄位图（无按下时为 0）
 */
uint16_t service_gamepad_get(void);

/**
 * @brief 取走「自上次调用以来发生过的按下」位图（0→1 边沿锁存）
 *
 * 轮询式读取会漏掉比采样间隔更短的按键（手机上轻点一下可能只有 30~50ms）。
 * 这里在写入端把每个 0→1 跳变锁存下来，读取端取走并清零，因此：
 *   - 任何短按都至少会被消费一次，不会因为采样错过；
 *   - 取走后不清空「当前按住」状态，长按仍由 service_gamepad_get() 反映。
 * 只在接入手柄的 app 里调用；不使用手柄的 app 不取，锁存会被下一次写入覆盖。
 */
uint16_t service_gamepad_take_pressed(void);

/**
 * @brief 最近 max_age_ms 毫秒内是否收到过手柄数据
 *
 * 用于判断手柄是否在线；超时后不应用陈旧位图（避免"卡键"）。
 */
bool service_gamepad_is_live(uint32_t max_age_ms);

#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_GAMEPAD_H__ */
