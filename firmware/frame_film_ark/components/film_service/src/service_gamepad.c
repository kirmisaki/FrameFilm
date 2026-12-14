/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (c) 2026 kiritro
 *
 * FileName : /film_service/src/service_gamepad.c
 * Description: 游戏手柄输入状态桥（BLE 0x75 → app 层轮询）
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdatomic.h>

#include "esp_timer.h"

#include "service_gamepad.h"

/*********************************************************************
 * LOCAL VARIABLES
 */
static atomic_uint_fast32_t s_state   = 0;      // 最近一帧位图
static atomic_int_fast64_t s_last_us  = 0;      // 最近一次收到的时间（us，0=从未）
static atomic_uint_fast32_t s_latch   = 0;      // 待消费的按下边沿（0→1 锁存）

/*********************************************************************
 * GLOBAL FUNCTIONS
 */
void service_gamepad_set(uint16_t state)
{
    /* 先记边沿再做可见性更新：高 16 位始终为 0，故 old/new 掩码不会串位 */
    const uint_fast32_t old = atomic_load_explicit(&s_state, memory_order_relaxed);
    const uint_fast32_t now_bits = (uint_fast32_t)state & 0xFFFFu;
    const uint_fast32_t pressed  = now_bits & ~old;

    if(pressed != 0)
    {
        atomic_fetch_or_explicit(&s_latch, pressed, memory_order_relaxed);
    }

    atomic_store_explicit(&s_state, now_bits, memory_order_relaxed);
    atomic_store(&s_last_us, (int_fast64_t)esp_timer_get_time());
}

uint16_t service_gamepad_get(void)
{
    return (uint16_t)atomic_load(&s_state);
}

uint16_t service_gamepad_take_pressed(void)
{
    /* exchange 一步取走并清零：期间新写入的边沿会落到清空之后，下一轮仍能读到 */
    return (uint16_t)atomic_exchange_explicit(&s_latch, 0, memory_order_relaxed);
}

bool service_gamepad_is_live(uint32_t max_age_ms)
{
    int_fast64_t last = atomic_load(&s_last_us);
    if(last == 0) return false;
    return (esp_timer_get_time() - last) < ((int_fast64_t)max_age_ms * 1000);
}
