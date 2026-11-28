#ifndef __HAL_EPD_H__
#define __HAL_EPD_H__

/*
 * blu-ink 电子纸接口：与经典固件的 hal_epd.h 同构，只换引脚并固定为
 * E6 3.70" 720x480 六色屏（驱动复用 frame_film 的 hal_epd_370.c）。
 */

#include "esp_system.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"

#define EPD_TAG                        "HAL_EPD_BLUINK"

#define EPD_SELECT_E6_3_68_792_528     0
#define EPD_SELECT_E6_3_70_720_480     1
#define EPD_SELECT_E6_3_64_760_568     0
#define EPD_SELECT_E6_3_60_600_400     0
#define EPD_SELECT_E6_1_54_240_240     0
#define EPD_SELECT_E6_7_09_1600_1200   0
#define EPD_SELECT_E6_3_98_768_552     0
#define EPD_SELECT_E4_3_98_768_552     0

#define EPD_WIDTH                      720
#define EPD_HEIGHT                     480
#define EPD_PANEL_ID                   0x02    // 3.70" 720x480

// blu-ink 接线（SPI2 四线，带 DC）
#define EPD_SCK_PIN   GPIO_NUM_12  // SCLK
#define EPD_SDIN_PIN  GPIO_NUM_13  // MOSI
#define EPD_CS_PIN    GPIO_NUM_11  // CS
#define EPD_DC_PIN    GPIO_NUM_10  // DC
#define EPD_RST_PIN   GPIO_NUM_9   // RST
#define EPD_BUSY_PIN  GPIO_NUM_8   // BUSY

#define EPD_SPI_HOST  SPI2_HOST

#define isEPD_W21_BUSY gpio_get_level(EPD_BUSY_PIN)
#define EPD_W21_RST_0  gpio_set_level(EPD_RST_PIN, 0)
#define EPD_W21_RST_1  gpio_set_level(EPD_RST_PIN, 1)
#define EPD_W21_DC_0   gpio_set_level(EPD_DC_PIN,  0)
#define EPD_W21_DC_1   gpio_set_level(EPD_DC_PIN,  1)
#define EPD_W21_CS_0   gpio_set_level(EPD_CS_PIN,  0)
#define EPD_W21_CS_1   gpio_set_level(EPD_CS_PIN,  1)

#define EPD_COLOR_BLACK   0x00
#define EPD_COLOR_WHITE   0x11
#define EPD_COLOR_GREEN   0x66
#define EPD_COLOR_BLUE    0x55
#define EPD_COLOR_RED     0x33
#define EPD_COLOR_YELLOW  0x22

void hal_epd_init(void);
void hal_epd_deinit(void);
void hal_epd_display_init(void);
void hal_epd_display_white(void);
void hal_epd_display_black(void);
void hal_epd_display_yellow(void);
void hal_epd_display_red(void);
void hal_epd_display_blue(void);
void hal_epd_display_green(void);
void hal_epd_display_pic(const unsigned char *picData);
void hal_epd_display_film(const unsigned char *filmData);
int32_t hal_epd_partial_update(uint8_t panel, uint16_t x_start, uint16_t y_start,
                               uint16_t width, uint16_t height,
                               const unsigned char *data, uint8_t display_enable);
void hal_epd_sleep(void);
void hal_epd_pwroff(void);

#endif /* __HAL_EPD_H__ */
