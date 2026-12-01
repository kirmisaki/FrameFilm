/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FileName : bluink_hal.c
 * Description: blu-ink 板级 HAL：电池分压 / 单键 / LED 空实现 / 电源唤醒
 *
 * 说明：
 *  - 本板没有 WS2812（GPIO17 是 W25Q64 的 CS），LED 接口全部空实现；
 *  - 只有 GPIO0 一个按键，单击映射为“下一张”，长按只打日志
 *    （经典固件把 LONG 绑定到“清空图片列表”，单键上绝不能透传）；
 *  - 电池分压为 R15=100k / R17=200k，ADC 端 = VBAT * 2/3，故换算乘 1.5；
 *  - 没有外设供电管脚（经典固件的 GPIO21 在本板未连接），不做驱动。
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdbool.h>
#include <string.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "iot_button.h"

#include "hal_api.h"
#include "sys_log.h"
#include "bluink_board.h"

/*********************************************************************
 * MACROS
 */
#define BLUINK_TAG              "HAL_BLUINK"

/* ---------- 电源 / 唤醒 ---------- */
#define WAKEUP_GPIO_NUM         (GPIO_NUM_0)
#define WAKEUP_GPIO_LEVEL       (0)          // 按键按下为低

/* ---------- 电池 ---------- */
#define BAT_ADC_CHANNEL         (ADC_CHANNEL_3)   // GPIO4 = ADC1_CH3
#define BAT_ADC_GPIO            (GPIO_NUM_4)
#define BAT_SAMPLE_COUNT        (10)
#define BAT_SAMPLE_DELAY_MS     (2)
#define BAT_DIVIDER_NUM         (3)          // (100k + 200k) / 200k = 3/2
#define BAT_DIVIDER_DEN         (2)

#define BAT_VOL_MAX             (4140)
#define BAT_VOL_MIN             (3300)
#define VOLTAGE_LEVEL_COUNT     (11)
#define BAT_LEVEL_MAX           (100)
#define BAT_LEVEL_MIN           (0)

/* ---------- 按键 ---------- */
#define BUTTON_PIN              (GPIO_NUM_0)
#define BUTTON_ACTIVE_LEVEL     (0)
#define BUTTON_SHORT_PRESS_MS   (50)
#define BUTTON_LONG_PRESS_MS    (2000)
#define BUTTON_MAX_CALLBACKS    (5)

/*********************************************************************
 * TYPEDEFS
 */
typedef struct
{
    bool do_calibration;
    int voltage;
    int level;
    bool initialized;
} bat_t;

typedef struct
{
    button_handle_t handle;
    bool initialized;
    input_callback_t cbs[INPUT_PRESS_MAX][BUTTON_MAX_CALLBACKS];
    int cb_counts[INPUT_PRESS_MAX];
} input_t;

/*********************************************************************
 * CONSTANTS
 */
static const int voltage_levels[VOLTAGE_LEVEL_COUNT] = {3300, 3680, 3733, 3770, 3790, 3840, 3890, 3920, 3970, 4070, 4140};
static const int battery_levels[VOLTAGE_LEVEL_COUNT] = {0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};

/*********************************************************************
 * LOCAL VARIABLES
 */
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_adc_cali;
static bat_t m_bat;

static input_t m_input;
static uint32_t m_led_color;
static uint32_t m_led_brightness;

static uint64_t m_timer_wakeup_us;

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static bool adc_calibration_init(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten, adc_cali_handle_t *out_handle);
static int bat_voltage_to_level(int voltage);
static void input_trigger(input_press_type_t type);
static void input_single_click_cb(void *button_handle, void *usr_data);
static void input_long_press_cb(void *button_handle, void *usr_data);

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/* ------------------------------ 电源 ------------------------------ */

void hal_pwr_init(void)
{
    /* 本板无外设供电管脚，只需保证唤醒脚为输入。按键库会再配置一次。
       注意：GPIO0 是 ESP32-S3 的 strapping 脚，上电/复位时若正被按住会进入下载模式。
       这是板级设计留下的限制，只能在使用说明里提示，固件侧无法规避。 */
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << WAKEUP_GPIO_NUM),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);
    sys_logi(BLUINK_TAG, "pwr init (wake GPIO%d, no peri power pin)", WAKEUP_GPIO_NUM);
}

void hal_pwr_enter_sleep(void)
{
    esp_err_t ret = esp_sleep_enable_ext0_wakeup(WAKEUP_GPIO_NUM, WAKEUP_GPIO_LEVEL);
    if (ret != ESP_OK)
    {
        sys_loge(BLUINK_TAG, "enable ext0 wakeup failed: %s", esp_err_to_name(ret));
        return;
    }

    if (m_timer_wakeup_us > 0)
    {
        if (esp_sleep_enable_timer_wakeup(m_timer_wakeup_us) != ESP_OK)
        {
            sys_loge(BLUINK_TAG, "enable timer wakeup failed");
        }
    }

    /* 不要把唤醒脚 rtc_gpio_isolate：isolate 后 ext0 可能收不到电平。 */
    sys_logi(BLUINK_TAG, "entering deep sleep, wake GPIO%d level %d", WAKEUP_GPIO_NUM, WAKEUP_GPIO_LEVEL);
    esp_deep_sleep_start();
}

void hal_pwr_set_timer_wakeup(uint32_t minutes)
{
    if (minutes > 0)
    {
        m_timer_wakeup_us = (uint64_t)minutes * 60 * 1000000ULL;
        sys_logi(BLUINK_TAG, "timer wakeup set: %u min", (unsigned)minutes);
    }
    else
    {
        m_timer_wakeup_us = 0;
        sys_logi(BLUINK_TAG, "timer wakeup disabled");
    }
}

bool hal_pwr_check_wakeup(void)
{
    esp_sleep_wakeup_cause_t reason = esp_sleep_get_wakeup_cause();

    if (reason == ESP_SLEEP_WAKEUP_GPIO || reason == ESP_SLEEP_WAKEUP_EXT0 ||
        reason == ESP_SLEEP_WAKEUP_TIMER)
    {
        sys_logi(BLUINK_TAG, "wakeup from deep sleep (%d)", (int)reason);
        return true;
    }

    return false;
}

/* ------------------------------ 电池 ------------------------------ */

void hal_bat_init(void)
{
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = ADC_UNIT_1,
    };
    if (adc_oneshot_new_unit(&init_config, &s_adc) != ESP_OK)
    {
        sys_loge(BLUINK_TAG, "adc unit init failed");
        return;
    }

    adc_oneshot_chan_cfg_t chan_config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_oneshot_config_channel(s_adc, BAT_ADC_CHANNEL, &chan_config) != ESP_OK)
    {
        sys_loge(BLUINK_TAG, "adc channel config failed");
        adc_oneshot_del_unit(s_adc);
        s_adc = NULL;
        return;
    }

    m_bat.do_calibration = adc_calibration_init(ADC_UNIT_1, BAT_ADC_CHANNEL, ADC_ATTEN_DB_12, &s_adc_cali);
    m_bat.initialized = true;

    (void)hal_bat_get_level();
}

int hal_bat_get_level(void)
{
    if (!m_bat.initialized)
    {
        return BAT_LEVEL_MAX;
    }

    int pin_mv = 0;

    if (m_bat.do_calibration)
    {
        int raw_samples[BAT_SAMPLE_COUNT];
        int mv_samples[BAT_SAMPLE_COUNT];
        int min_idx = 0;
        int max_idx = 0;
        int32_t sum = 0;

        for (int i = 0; i < BAT_SAMPLE_COUNT; i++)
        {
            if (adc_oneshot_read(s_adc, BAT_ADC_CHANNEL, &raw_samples[i]) != ESP_OK)
            {
                return m_bat.level;
            }
            if (adc_cali_raw_to_voltage(s_adc_cali, raw_samples[i], &mv_samples[i]) != ESP_OK)
            {
                return m_bat.level;
            }

            if (mv_samples[i] < mv_samples[min_idx]) min_idx = i;
            if (mv_samples[i] > mv_samples[max_idx]) max_idx = i;

            if (i < BAT_SAMPLE_COUNT - 1)
            {
                vTaskDelay(pdMS_TO_TICKS(BAT_SAMPLE_DELAY_MS));
            }
        }

        for (int i = 0; i < BAT_SAMPLE_COUNT; i++)
        {
            if (i != min_idx && i != max_idx)
            {
                sum += mv_samples[i];
            }
        }
        pin_mv = sum / (BAT_SAMPLE_COUNT - 2);
    }

    /* 100k/200k 分压：VBAT = Vpin * 3 / 2 */
    m_bat.voltage = pin_mv * BAT_DIVIDER_NUM / BAT_DIVIDER_DEN;
    m_bat.level = bat_voltage_to_level(m_bat.voltage);

    sys_logd(BLUINK_TAG, "adc pin %d mV, battery %d mV, level %d", pin_mv, m_bat.voltage, m_bat.level);
    return m_bat.level;
}

int hal_bat_get_percent(void)
{
    if (!m_bat.initialized)
    {
        return BAT_LEVEL_MAX;
    }
    return m_bat.level;
}

void hal_bat_deinit(void)
{
    if (!m_bat.initialized)
    {
        return;
    }

    if (m_bat.do_calibration && s_adc_cali != NULL)
    {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_delete_scheme_curve_fitting(s_adc_cali);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
        adc_cali_delete_scheme_line_fitting(s_adc_cali);
#endif
        s_adc_cali = NULL;
    }

    if (s_adc != NULL)
    {
        adc_oneshot_del_unit(s_adc);
        s_adc = NULL;
    }

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BAT_ADC_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    m_bat.initialized = false;
    sys_logi(BLUINK_TAG, "bat deinitialized");
}

/* ------------------------------ LED（本板无） ------------------------------ */

void hal_led_init(void)
{
    m_led_color = LED_COLOR_BLACK;
    m_led_brightness = 0;
    sys_logi(BLUINK_TAG, "no RGB LED on this board");
}

uint32_t hal_led_get_brightness(void)
{
    return m_led_brightness;
}

void hal_led_set_brightness(uint32_t brightness)
{
    m_led_brightness = brightness;
}

void hal_led_set_color(uint32_t color)
{
    m_led_color = color;
}

uint32_t hal_led_get_color(void)
{
    return m_led_color;
}

void hal_led_deinit(void)
{
    m_led_color = LED_COLOR_BLACK;
    m_led_brightness = 0;
}

/* 本板无 LED：呼吸效果空实现，只保留接口语义 */
void hal_led_breath_start(uint32_t color, uint32_t min_brightness,
                          uint32_t max_brightness, uint32_t period_ms)
{
    (void)min_brightness;
    (void)period_ms;
    m_led_color = color;
    m_led_brightness = max_brightness;
}

void hal_led_breath_stop(void)
{
}

/* ------------------------------ 单键 ------------------------------ */

void hal_input_init(void)
{
    if (m_input.initialized)
    {
        return;
    }

    memset(&m_input, 0, sizeof(m_input));

    button_config_t cfg = {
        .type = BUTTON_TYPE_GPIO,
        .long_press_time = BUTTON_LONG_PRESS_MS,
        .short_press_time = BUTTON_SHORT_PRESS_MS,
        .gpio_button_config = {
            .gpio_num = BUTTON_PIN,
            .active_level = BUTTON_ACTIVE_LEVEL,
        },
    };

    m_input.handle = iot_button_create(&cfg);
    if (m_input.handle == NULL)
    {
        sys_loge(BLUINK_TAG, "create button failed");
        return;
    }

    iot_button_register_cb(m_input.handle, BUTTON_SINGLE_CLICK, input_single_click_cb, NULL);
    iot_button_register_cb(m_input.handle, BUTTON_LONG_PRESS_START, input_long_press_cb, NULL);

    m_input.initialized = true;
    sys_logi(BLUINK_TAG, "single key initialized (GPIO%d, click=next)", BUTTON_PIN);
}

void hal_input_deinit(void)
{
    if (!m_input.initialized)
    {
        return;
    }

    if (m_input.handle != NULL)
    {
        iot_button_delete(m_input.handle);
        m_input.handle = NULL;
    }

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BUTTON_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    m_input.initialized = false;
    sys_logi(BLUINK_TAG, "single key deinitialized");
}

int hal_input_register_cb(input_press_type_t type, input_callback_t cb)
{
    if (cb == NULL) return -1;
    if (type < 0 || type >= INPUT_PRESS_MAX) return -4;
    if (m_input.cb_counts[type] >= BUTTON_MAX_CALLBACKS) return -2;

    m_input.cbs[type][m_input.cb_counts[type]++] = cb;
    return 0;
}

int hal_input_unregister_cb(input_press_type_t type, input_callback_t cb)
{
    if (cb == NULL) return -1;
    if (type < 0 || type >= INPUT_PRESS_MAX) return -4;

    for (int i = 0; i < m_input.cb_counts[type]; i++)
    {
        if (m_input.cbs[type][i] == cb)
        {
            for (int j = i; j < m_input.cb_counts[type] - 1; j++)
            {
                m_input.cbs[type][j] = m_input.cbs[type][j + 1];
            }
            m_input.cb_counts[type]--;
            return 0;
        }
    }
    return -3;
}

/* ------------------------------ 内部实现 ------------------------------ */

static void input_single_click_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;

    /* 单击 = 下一张（经典固件 service_film 把 DOWN 绑到 next） */
    sys_logi(BLUINK_TAG, "KEY CLICK -> next");
    input_trigger(INPUT_PRESS_DOWN);
}

static void input_long_press_cb(void *button_handle, void *usr_data)
{
    (void)button_handle;
    (void)usr_data;

    /* 注意：经典固件把 INPUT_PRESS_LONG 绑到 service_film_clear（清空列表），
       单键长按绝不能透传，否则用户按住 2 秒就把图片列表清了。 */
    sys_logi(BLUINK_TAG, "KEY LONG (ignored)");
}

static void input_trigger(input_press_type_t type)
{
    if (type < 0 || type >= INPUT_PRESS_MAX)
    {
        return;
    }

    for (int i = 0; i < m_input.cb_counts[type]; i++)
    {
        if (m_input.cbs[type][i] != NULL)
        {
            m_input.cbs[type][i]();
        }
    }
}

static int bat_voltage_to_level(int voltage)
{
    if (voltage >= BAT_VOL_MAX)
    {
        return BAT_LEVEL_MAX;
    }
    if (voltage <= BAT_VOL_MIN)
    {
        return BAT_LEVEL_MIN;
    }

    for (int i = 0; i < VOLTAGE_LEVEL_COUNT - 1; i++)
    {
        if (voltage >= voltage_levels[i] && voltage < voltage_levels[i + 1])
        {
            return battery_levels[i] +
                   (voltage - voltage_levels[i]) * (battery_levels[i + 1] - battery_levels[i]) /
                   (voltage_levels[i + 1] - voltage_levels[i]);
        }
    }
    return BAT_LEVEL_MIN;
}

static bool adc_calibration_init(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten, adc_cali_handle_t *out_handle)
{
    adc_cali_handle_t handle = NULL;
    esp_err_t ret = ESP_FAIL;
    bool calibrated = false;

    *out_handle = NULL;

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_config = {
        .unit_id = unit,
        .chan = channel,
        .atten = atten,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ret = adc_cali_create_scheme_curve_fitting(&cali_config, &handle);
    if (ret == ESP_OK)
    {
        calibrated = true;
    }
#endif

#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    if (!calibrated)
    {
        adc_cali_line_fitting_config_t cali_config = {
            .unit_id = unit,
            .atten = atten,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        ret = adc_cali_create_scheme_line_fitting(&cali_config, &handle);
        if (ret == ESP_OK)
        {
            calibrated = true;
        }
    }
#endif

    if (calibrated)
    {
        *out_handle = handle;
        sys_logi(BLUINK_TAG, "adc calibration ok");
    }
    else
    {
        sys_logw(BLUINK_TAG, "adc calibration unavailable: %s", esp_err_to_name(ret));
    }

    return calibrated;
}
