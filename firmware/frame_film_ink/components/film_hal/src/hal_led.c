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
 * FileName : /film_hal/src/hal_led.c
 * Author: Kiritro  Version: v0.1  Date: 2026/3/31
 * Description: Function introduction
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include "led_strip.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "hal_led.h"
#include "sys_log.h"


/*********************************************************************
 * MACROS
 */
#define LED_TAG                        "HAL_LED"

#define RGB_LED_WS2812_PIN             (GPIO_NUM_17)
#define RGB_LED_NUMBERS                (2)
#define RGB_LED_RMT_RES_HZ             (10 * 1000 * 1000)

#define LED_STRIP_USE_DMA              (0)
#if LED_STRIP_USE_DMA
#define LED_STRIP_MEMORY_BLOCK_WORDS   (1024)
#else
#define LED_STRIP_MEMORY_BLOCK_WORDS   (0)
#endif

/* 灯效节拍：呼吸抖动与渐变色相推进共用 5ms 定时器。
   呼吸的平滑度靠固定抖动节拍保证，周期只决定曲线推进的分频；
   渐变的 period_ms 只决定色相每拍前进多少。 */
#define LED_EFFECT_TICK_MS             (5)
#define LED_BREATH_STEPS               (64)
/* 分频=1 时的周期（最快档）：64 x 5ms = 320ms */
#define LED_BREATH_BASE_MS             (LED_BREATH_STEPS * LED_EFFECT_TICK_MS)
/* 渐变两颗灯错开 120° 色相，形成渐变；想要同步变色就改成 0 */
#define LED_RAINBOW_LED_OFFSET         (21845u)
#define LED_RAINBOW_PERIOD_MIN_MS      (300u)

/*********************************************************************
* TYPEDEFS
*/
typedef struct
{
    uint32_t brightness;  // LED亮度值，范围通常为0到255
    uint32_t color;       // LED颜色值，通常是一个32位的颜色编码
    bool initialized;     // LED初始化标志
} led_t;

/*********************************************************************
 * CONSTANTS
 */
/* 呼吸曲线：(1 - cos(2*pi*i/64)) / 2 放大到 0~100，i 为相位 */
static const uint8_t m_breath_curve[LED_BREATH_STEPS] =
{
      0,   0,   1,   2,   4,   6,   8,  11,
     15,  18,  22,  26,  31,  35,  40,  45,
     50,  55,  60,  65,  69,  74,  78,  82,
     85,  89,  92,  94,  96,  98,  99, 100,
    100, 100,  99,  98,  96,  94,  92,  89,
     85,  82,  78,  74,  69,  65,  60,  55,
     50,  45,  40,  35,  31,  26,  22,  18,
     15,  11,   8,   6,   4,   2,   1,   0
};


/*********************************************************************
 * LOCAL VARIABLES
 */
static led_strip_handle_t m_rgb;
static led_t m_led =
{
    .brightness = 10,
    .color = LED_COLOR_WHITE,
    .initialized = false
};

/* RMT 刷新不是线程安全的：灯效在 esp_timer 任务里 5ms 一次，而变色/熄灯/deinit
   来自 monitor 任务。两边同时走 enable->transmit->wait->disable 会把通道状态搞乱
   （表现为 "channel not in init state"，之后每次刷新都失败）。用互斥量串行化。 */
static SemaphoreHandle_t m_led_lock;

static esp_timer_handle_t m_effect_timer;   // 灯效节拍（惰性创建，只创建一次）
static hal_led_effect_t m_effect = HAL_LED_EFFECT_BREATH;

/* 呼吸：亮度两端是 8 位通道刻度 0~255，不是百分比（避免暗端跳档） */
static uint32_t m_breath_min_scale;
static uint32_t m_breath_max_scale;
static uint32_t m_breath_phase;
static uint32_t m_breath_div;               // 曲线推进分频（每 N 拍推进一档相位）
static uint32_t m_breath_tick;
static uint32_t m_breath_acc;               // 时间抖动累加器（8.8 定点，只存小数部分）

/* 渐变：base_hue 为主色起点，phase 用 8.8 定点推进，避免整数色相跳档 */
static uint32_t m_rainbow_base_hue;
static uint32_t m_rainbow_phase_fx;
static uint32_t m_rainbow_step_fx;
static uint32_t m_rainbow_max_scale;
/* 两颗灯各通道的时间抖动累加器（8.8 定点），低亮度下补出更细的颜色过渡 */
static uint32_t m_rainbow_acc_r0, m_rainbow_acc_g0, m_rainbow_acc_b0;
static uint32_t m_rainbow_acc_r1, m_rainbow_acc_g1, m_rainbow_acc_b1;

/*********************************************************************
 * GLOBAL VARIABLES
 */


/*********************************************************************
 * LOCAL FUNCTIONS
 */
static led_strip_handle_t configure_led(void);
static void led_effect_timer_cb(void *arg);
static void led_apply_scale(uint32_t scale);
static void led_apply_rainbow(uint32_t hue);
static uint32_t led_dither_channel(uint32_t channel, uint32_t scale, uint32_t *acc);

/* 调用方必须已经持有 m_led_lock，且 m_rgb 有效 */
static void led_write(uint32_t r, uint32_t g, uint32_t b)
{
    for (int i = 0; i < RGB_LED_NUMBERS; i++)
    {
        led_strip_set_pixel(m_rgb, i, r, g, b);
    }
    led_strip_refresh(m_rgb);
}

static uint32_t led_rgb_to_hue(uint32_t color)
{
    int32_t r = (int32_t)((color >> 16) & 0xffu);
    int32_t g = (int32_t)((color >> 8) & 0xffu);
    int32_t b = (int32_t)(color & 0xffu);
    int32_t max = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int32_t min = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int32_t delta = max - min;
    int32_t hue;

    /* 白色/灰色没有有效色相：回落到青色，避免渐变变成纯白闪烁 */
    if (delta < 32)
    {
        return 32768u;
    }

    if (max == r)
    {
        hue = (g - b) * 10923 / delta;
        if (hue < 0)
        {
            hue += 65536;
        }
    }
    else if (max == g)
    {
        hue = 21846 + (b - r) * 10923 / delta;
    }
    else
    {
        hue = 43691 + (r - g) * 10923 / delta;
    }

    return (uint32_t)hue & 0xFFFFu;
}

/* hue: 0~65535, val: 0~255，饱和度固定 255（渐变用高饱和色） */
static void led_hue_to_rgb(uint32_t hue, uint32_t val, uint32_t *r, uint32_t *g, uint32_t *b)
{
    uint32_t region;
    uint32_t rem;
    uint32_t q;
    uint32_t t;

    hue &= 0xFFFFu;
    region = hue / 10923u;          // 0..5
    rem = hue - region * 10923u;    // 0..10922
    q = val * (10923u - rem) / 10923u;
    t = val * rem / 10923u;

    switch (region)
    {
    case 0:  *r = val; *g = t;   *b = 0;   break;
    case 1:  *r = q;   *g = val; *b = 0;   break;
    case 2:  *r = 0;   *g = val; *b = t;   break;
    case 3:  *r = 0;   *g = q;   *b = val; break;
    case 4:  *r = t;   *g = 0;   *b = val; break;
    default: *r = val; *g = 0;   *b = q;   break;
    }
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */



/**
 * @brief 初始化LED硬件
 *
 * 此函数用于初始化LED硬件，使其处于可用状态。
 * 在使用其他LED相关函数之前，必须先调用此函数。
 */
void hal_led_init(void)
{
    if (m_led_lock == NULL)
    {
        m_led_lock = xSemaphoreCreateMutex();
    }

    m_rgb = configure_led();
    m_led.initialized = true;
    m_effect = HAL_LED_EFFECT_BREATH;

    hal_led_set_color(m_led.color);
    hal_led_set_brightness(m_led.brightness);
}

/**
 * @brief 获取LED的当前亮度
 *
 * 此函数用于获取LED的当前亮度值。
 *
 * @return 当前LED的亮度值，范围通常为0到255。
 */
uint32_t hal_led_get_brightness(void)
{
    if (!m_led.initialized)
    {
        return 0;
    }

    return m_led.brightness;
}

/**
 * @brief 设置LED的亮度
 *
 * 此函数用于设置LED的亮度。
 *
 * @param brightness 要设置的亮度值，范围通常为0到255。
 */
void hal_led_set_brightness(uint32_t brightness)
{
    if (!m_led.initialized)
    {
        return;
    }

    m_led.brightness = brightness;
    hal_led_set_color(m_led.color);
}

/**
 * @brief 设置LED的颜色
 *
 * 此函数用于设置LED的颜色。
 *
 * @param color 要设置的颜色值，通常是一个32位的颜色编码。
 */
void hal_led_set_color(uint32_t color)
{
    uint32_t r = 0, g = 0, b = 0;

    if (m_led_lock != NULL)
    {
        xSemaphoreTake(m_led_lock, portMAX_DELAY);
    }

    /* 锁内再判一次：deinit 可能刚在另一个任务里完成 */
    if (!m_led.initialized || m_rgb == NULL)
    {
        if (m_led_lock != NULL)
        {
            xSemaphoreGive(m_led_lock);
        }
        return;
    }

    m_led.color = color;
    if (m_led.brightness > 0 && m_led.brightness <= 100)
    {
        r = (((color >> 16) & 0xff) * m_led.brightness / 100);
        g = (((color >> 8) & 0xff) * m_led.brightness / 100);
        b = ((color & 0xff) * m_led.brightness / 100);
    }

    led_write(r, g, b);

    if (m_led_lock != NULL)
    {
        xSemaphoreGive(m_led_lock);
    }
}

/**
 * @brief 获取LED的当前颜色
 *
 * 此函数用于获取LED的当前颜色值。
 *
 * @return 当前LED的颜色值，通常是一个32位的颜色编码。
 */
uint32_t hal_led_get_color(void)
{
    if (!m_led.initialized)
    {
        return 0;
    }

    return m_led.color;
}

/**
 * @brief 按 8 位通道刻度（0~255）直接写像素
 *
 * 呼吸走这条，而不是 hal_led_set_brightness()：那条的入参是**整数百分比**，
 * 小范围呼吸（如 1%~10%）只剩十来个可分辨档位，暗端会一格一格跳。
 */
static void led_apply_scale(uint32_t scale)
{
    uint32_t r = 0, g = 0, b = 0;

    if (m_led_lock != NULL)
    {
        xSemaphoreTake(m_led_lock, portMAX_DELAY);
    }

    /* 定时器不跟随 deinit 一起消失，必须在这里挡住"已卸载"的句柄 */
    if (!m_led.initialized || m_rgb == NULL)
    {
        if (m_led_lock != NULL)
        {
            xSemaphoreGive(m_led_lock);
        }
        return;
    }

    if (scale > 255u)
    {
        scale = 255u;
    }

    if (scale > 0u)
    {
        r = (((m_led.color >> 16) & 0xffu) * scale) / 255u;
        g = (((m_led.color >> 8) & 0xffu) * scale) / 255u;
        b = ((m_led.color & 0xffu) * scale) / 255u;
    }

    led_write(r, g, b);

    /* 同步百分比字段（向上取整：scale>0 时不能记成 0，否则会被 set_color 判成熄灭） */
    m_led.brightness = (scale > 0u) ? ((scale * 100u + 254u) / 255u) : 0u;

    if (m_led_lock != NULL)
    {
        xSemaphoreGive(m_led_lock);
    }
}

/* 把 0~255 的通道按 scale(0~255) 缩放，并用 8.8 累加器在 200Hz 上做时间抖动 */
static uint32_t led_dither_channel(uint32_t channel, uint32_t scale, uint32_t *acc)
{
    uint32_t target_fx = (channel * scale * 256u + 127u) / 255u;
    uint32_t out;

    *acc += target_fx;
    out = *acc >> 8;
    *acc -= (out << 8);

    return (out > 255u) ? 255u : out;
}

/**
 * @brief 渐变：按当前色相写两颗灯（第二颗错开 120°）
 */
static void led_apply_rainbow(uint32_t hue)
{
    uint32_t r0, g0, b0;
    uint32_t r1, g1, b1;
    uint32_t r0f, g0f, b0f;
    uint32_t r1f, g1f, b1f;

    if (m_led_lock != NULL)
    {
        xSemaphoreTake(m_led_lock, portMAX_DELAY);
    }

    if (!m_led.initialized || m_rgb == NULL)
    {
        if (m_led_lock != NULL)
        {
            xSemaphoreGive(m_led_lock);
        }
        return;
    }

    /* 先按满刻度算色相，再做亮度缩放 + 每通道时间抖动，暗端过渡更细 */
    led_hue_to_rgb(hue, 255u, &r0f, &g0f, &b0f);
    led_hue_to_rgb(hue + LED_RAINBOW_LED_OFFSET, 255u, &r1f, &g1f, &b1f);

    r0 = led_dither_channel(r0f, m_rainbow_max_scale, &m_rainbow_acc_r0);
    g0 = led_dither_channel(g0f, m_rainbow_max_scale, &m_rainbow_acc_g0);
    b0 = led_dither_channel(b0f, m_rainbow_max_scale, &m_rainbow_acc_b0);
    r1 = led_dither_channel(r1f, m_rainbow_max_scale, &m_rainbow_acc_r1);
    g1 = led_dither_channel(g1f, m_rainbow_max_scale, &m_rainbow_acc_g1);
    b1 = led_dither_channel(b1f, m_rainbow_max_scale, &m_rainbow_acc_b1);

    led_strip_set_pixel(m_rgb, 0, r0, g0, b0);
    for (int i = 1; i < RGB_LED_NUMBERS; i++)
    {
        led_strip_set_pixel(m_rgb, i, r1, g1, b1);
    }
    led_strip_refresh(m_rgb);

    if (m_led_lock != NULL)
    {
        xSemaphoreGive(m_led_lock);
    }
}

/**
 * @brief 灯效节拍：呼吸按曲线取亮度；渐变按色相轮推进
 *
 * 呼吸每拍（5ms）做一次"时间上的四舍五入"：目标亮度按 8.8 定点累加，
 * 只输出整数部分、余数留到下一拍补，于是两相邻档位在 200Hz 上交替，
 * 时间平均恰好等于目标值 —— 等效精度远高于 8 位通道。
 * 渐变同样用累加器对亮度做时间抖动，避免低亮度下渐变出现色带。
 */
static void led_effect_timer_cb(void *arg)
{
    (void)arg;

    if (m_effect == HAL_LED_EFFECT_BREATH)
    {
        uint32_t span_fx;
        uint32_t target_fx;
        uint32_t scale;

        if (++m_breath_tick >= m_breath_div)
        {
            m_breath_tick  = 0;
            m_breath_phase = (m_breath_phase + 1u) % LED_BREATH_STEPS;
        }

        span_fx   = (m_breath_max_scale - m_breath_min_scale) << 8;
        target_fx = (m_breath_min_scale << 8)
                  + span_fx * m_breath_curve[m_breath_phase] / 100u;

        m_breath_acc += target_fx;
        scale = m_breath_acc >> 8;
        m_breath_acc -= (scale << 8);

        led_apply_scale(scale);
    }
    else if (m_effect == HAL_LED_EFFECT_RAINBOW)
    {
        uint32_t hue;

        m_rainbow_phase_fx += m_rainbow_step_fx;
        hue = (m_rainbow_base_hue + (m_rainbow_phase_fx >> 8)) & 0xFFFFu;

        led_apply_rainbow(hue);
    }
}

void hal_led_effect_start(hal_led_effect_t effect, uint32_t color, uint32_t min_brightness,
                          uint32_t max_brightness, uint32_t period_ms)
{
    if (!m_led.initialized || effect >= HAL_LED_EFFECT_NUM)
    {
        return;   // Max 版无 LED
    }

    if (min_brightness > 100u)
    {
        min_brightness = 100u;
    }
    if (max_brightness > 100u)
    {
        max_brightness = 100u;
    }
    if (min_brightness > max_brightness)
    {
        uint32_t tmp = min_brightness;

        min_brightness = max_brightness;
        max_brightness = tmp;
    }

    /* 先停旧节拍，避免配置改到一半被回调读到 */
    if (m_effect_timer != NULL)
    {
        (void)esp_timer_stop(m_effect_timer);
    }

    if (effect == HAL_LED_EFFECT_RAINBOW)
    {
        /* 渐变固定亮度，不参与呼吸明暗曲线 */
        hal_led_set_solid(color, max_brightness);
    }
    else
    {
        hal_led_set_color(color);
    }

    if (m_led_lock != NULL)
    {
        xSemaphoreTake(m_led_lock, portMAX_DELAY);
    }

    m_effect = effect;

    if (effect == HAL_LED_EFFECT_BREATH)
    {
        /* 周期 → 曲线推进分频（四舍五入到最接近的可达周期） */
        m_breath_div = (period_ms + (LED_BREATH_BASE_MS / 2u)) / LED_BREATH_BASE_MS;
        if (m_breath_div == 0u)
        {
            m_breath_div = 1u;
        }

        m_breath_min_scale = min_brightness * 255u / 100u;
        m_breath_max_scale = max_brightness * 255u / 100u;
        m_breath_phase     = 0;
        m_breath_tick      = 0;
        m_breath_acc       = 0;
    }
    else
    {
        if (period_ms < LED_RAINBOW_PERIOD_MIN_MS)
        {
            period_ms = LED_RAINBOW_PERIOD_MIN_MS;
        }

        m_rainbow_base_hue = led_rgb_to_hue(color);
        m_rainbow_phase_fx = 0;
        m_rainbow_step_fx  = (65536u * LED_EFFECT_TICK_MS * 256u) / period_ms;
        if (m_rainbow_step_fx == 0u)
        {
            m_rainbow_step_fx = 1u;
        }
        m_rainbow_max_scale = max_brightness * 255u / 100u;
        m_rainbow_acc_r0 = m_rainbow_acc_g0 = m_rainbow_acc_b0 = 0;
        m_rainbow_acc_r1 = m_rainbow_acc_g1 = m_rainbow_acc_b1 = 0;
    }

    if (m_led_lock != NULL)
    {
        xSemaphoreGive(m_led_lock);
    }

    if (m_effect_timer == NULL)
    {
        const esp_timer_create_args_t args =
        {
            .callback = led_effect_timer_cb,
            .name     = "led_effect",
        };

        if (esp_timer_create(&args, &m_effect_timer) != ESP_OK)
        {
            sys_loge(LED_TAG, "create effect timer failed");
            return;
        }
    }

    (void)esp_timer_start_periodic(m_effect_timer, (uint64_t)LED_EFFECT_TICK_MS * 1000u);
}

void hal_led_effect_stop(void)
{
    if (m_effect_timer != NULL)
    {
        (void)esp_timer_stop(m_effect_timer);
    }

    if (m_led_lock != NULL)
    {
        xSemaphoreTake(m_led_lock, portMAX_DELAY);
    }
    m_effect = HAL_LED_EFFECT_NUM;
    if (m_led_lock != NULL)
    {
        xSemaphoreGive(m_led_lock);
    }
}

void hal_led_set_solid(uint32_t color, uint32_t brightness)
{
    uint32_t r = 0, g = 0, b = 0;

    if (brightness > 100u)
    {
        brightness = 100u;
    }

    if (m_led_lock != NULL)
    {
        xSemaphoreTake(m_led_lock, portMAX_DELAY);
    }

    if (!m_led.initialized || m_rgb == NULL)
    {
        if (m_led_lock != NULL)
        {
            xSemaphoreGive(m_led_lock);
        }
        return;
    }

    m_led.color = color;
    m_led.brightness = brightness;

    if (brightness > 0u)
    {
        r = (((color >> 16) & 0xffu) * brightness) / 100u;
        g = (((color >> 8) & 0xffu) * brightness) / 100u;
        b = ((color & 0xffu) * brightness) / 100u;
    }

    led_write(r, g, b);

    if (m_led_lock != NULL)
    {
        xSemaphoreGive(m_led_lock);
    }
}

/* 兼容旧接口：呼吸只是灯效的一种 */
void hal_led_breath_start(uint32_t color, uint32_t min_brightness, uint32_t max_brightness,
                          uint32_t period_ms)
{
    hal_led_effect_start(HAL_LED_EFFECT_BREATH, color, min_brightness, max_brightness, period_ms);
}

void hal_led_breath_stop(void)
{
    hal_led_effect_stop();
}

void hal_led_deinit(void)
{
    if (!m_led.initialized)
    {
        return;
    }

    /* 先停灯效：定时器不在对象树里，不停的话它会继续往已经删掉的 strip 写 */
    hal_led_effect_stop();

    /* esp_timer_stop 不等待正在执行的回调，卸载必须放在锁里，与回调互斥 */
    if (m_led_lock != NULL)
    {
        xSemaphoreTake(m_led_lock, portMAX_DELAY);
    }

    if (m_rgb != NULL)
    {
        led_write(0, 0, 0);
        led_strip_del(m_rgb);
        m_rgb = NULL;
    }

    m_led.initialized = false;

    if (m_led_lock != NULL)
    {
        xSemaphoreGive(m_led_lock);
    }

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << RGB_LED_WS2812_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    sys_logi(LED_TAG, "LED deinitialized");
}

led_strip_handle_t configure_led(void)
{
    // LED strip general initialization, according to your led board design
    led_strip_config_t strip_config =
    {
        .strip_gpio_num = RGB_LED_WS2812_PIN, // The GPIO that connected to the LED strip's data line
        .max_leds = RGB_LED_NUMBERS,      // The number of LEDs in the strip,
        .led_model = LED_MODEL_WS2812,        // LED strip model
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB, // The color order of the strip: GRB
        .flags = {
            .invert_out = false, // don't invert the output signal
        }
    };

    // LED strip backend configuration: RMT
    led_strip_rmt_config_t rmt_config =
    {
        .clk_src = RMT_CLK_SRC_DEFAULT,        // different clock source can lead to different power consumption
        .resolution_hz = RGB_LED_RMT_RES_HZ, // RMT counter clock frequency
        .mem_block_symbols = LED_STRIP_MEMORY_BLOCK_WORDS, // the memory block size used by the RMT channel
        .flags = {
            .with_dma = LED_STRIP_USE_DMA,     // Using DMA can improve performance when driving more LEDs
        }
    };

    // LED Strip object handle
    led_strip_handle_t led_strip;
    SYS_ERROR_CHECK(led_strip_new_rmt_device(&strip_config, &rmt_config, &led_strip));
    sys_logi(LED_TAG, "Created LED strip object with RMT backend");
    return led_strip;
}
