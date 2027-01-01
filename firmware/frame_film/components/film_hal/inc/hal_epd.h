#ifndef __HAL_EPD_H__
#define __HAL_EPD_H__

/*********************************************************************
 * INCLUDES
 */
#include "esp_system.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "sys_log.h"

/*********************************************************************
 * CPPMIX
 */
#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */
#define EPD_TAG                        "HAL_EPD"

#if FRAMEFILM_STD == 1
#define EPD_SELECT_E6_3_68_792_528   0
#define EPD_SELECT_E6_3_70_720_480   0
#define EPD_SELECT_E6_3_64_760_568   0
#define EPD_SELECT_E6_3_60_600_400   1
#define EPD_SELECT_E6_1_54_240_240   0
#define EPD_SELECT_E6_7_09_1600_1200 0
#define EPD_SELECT_E6_3_98_768_552   0
#define EPD_SELECT_E4_3_98_768_552   0
#endif
#if FRAMEFILM_PRO == 1
#define EPD_SELECT_E6_3_68_792_528   1
#define EPD_SELECT_E6_3_70_720_480   0
#define EPD_SELECT_E6_3_64_760_568   0
#define EPD_SELECT_E6_3_60_600_400   0
#define EPD_SELECT_E6_1_54_240_240   0
#define EPD_SELECT_E6_7_09_1600_1200 0
#define EPD_SELECT_E6_3_98_768_552   0
#define EPD_SELECT_E4_3_98_768_552   0
#endif
#if FRAMEFILM_MAX == 1
#define EPD_SELECT_E6_3_68_792_528   0
#define EPD_SELECT_E6_3_70_720_480   0
#define EPD_SELECT_E6_3_64_760_568   0
#define EPD_SELECT_E6_3_60_600_400   0
#define EPD_SELECT_E6_1_54_240_240   0
#define EPD_SELECT_E6_7_09_1600_1200 1
#define EPD_SELECT_E6_3_98_768_552   0
// 3.98" 四色屏（JD79665AA）需要 DC 脚，Max 接线无 DC，不支持
#endif
#if FRAMEFILM_STILL == 1
// Still（FrameFilmCommon 主板 U8 10pin FPC）固定接 7.09" GDEB0709E01 双面板
#define EPD_SELECT_E6_3_68_792_528   0
#define EPD_SELECT_E6_3_70_720_480   0
#define EPD_SELECT_E6_3_64_760_568   0
#define EPD_SELECT_E6_3_60_600_400   0
#define EPD_SELECT_E6_1_54_240_240   0
#define EPD_SELECT_E6_7_09_1600_1200 1
#define EPD_SELECT_E6_3_98_768_552   0
#define EPD_SELECT_E4_3_98_768_552   0
#endif

#if EPD_SELECT_E6_3_68_792_528 == 1
#define EPD_WIDTH                      792
#define EPD_HEIGHT                     528
#define EPD_PANEL_ID                   0x01    // 3.68" 792×528
#elif EPD_SELECT_E6_3_70_720_480 == 1
#define EPD_WIDTH                      720
#define EPD_HEIGHT                     480
#define EPD_PANEL_ID                   0x02    // 3.70" 720×480
#elif EPD_SELECT_E6_3_60_600_400 == 1
#define EPD_WIDTH                      600
#define EPD_HEIGHT                     400
#define EPD_PANEL_ID                   0x03    // 3.60" 600×400
#elif EPD_SELECT_E6_1_54_240_240 == 1
#define EPD_WIDTH                      240
#define EPD_HEIGHT                     240
#define EPD_PANEL_ID                   0x04    // 1.54" 240×240
#elif EPD_SELECT_E6_7_09_1600_1200 == 1
#define EPD_WIDTH                      1200
#define EPD_HEIGHT                     1600
#define EPD_PANEL_ID                   0x05    // 7.09" 1600×1200 双面板
#elif EPD_SELECT_E6_3_64_760_568 == 1
#define EPD_WIDTH                      760
#define EPD_HEIGHT                     568
#define EPD_PANEL_ID                   0x06    // 3.64" 760×568
#elif EPD_SELECT_E6_3_98_768_552 == 1
#define EPD_WIDTH                      768
#define EPD_HEIGHT                     552
#define EPD_PANEL_ID                   0x07    // 3.98" 768×552 (SE0398, 六色)
#elif EPD_SELECT_E4_3_98_768_552 == 1
#define EPD_WIDTH                      768
#define EPD_HEIGHT                     552
#define EPD_PANEL_ID                   0x08    // 3.98" 768×552 (JD79665AA, 四色)
#endif

//IO settings
//SCK--GPIO12(SCLK)
//SDIN---GPIO11(MOSI)
#if EPD_SELECT_E6_7_09_1600_1200 == 1
#if FRAMEFILM_STILL == 1
// Still：FrameFilmCommon 主板 U8（10pin FPC）经双头同向排线接 7.09" 双面板（屏端 pin1↔主板 pin10 反向对插）：
//   RST_N=48 / BUSY_N=47（低=忙）/ CSB_M=14（主面板）/ CSB_S=10（从面板）
//   SCL=13 / MOSI=12 / MISO=11；屏端 DC/X 接主板 EPD_CS2(21) 未使用，不驱动
// 4线SPI 8-bit command 相位（与 Max 相同，不用 D/C），双CS（CS0=CSB_M，CS1=CSB_S）；
// 面板电源走 3V3_C 受控电源（GPIO9，hal_pwr 上电），无独立 LOAD_SW
#define EPD_SCK_PIN     GPIO_NUM_13  //SCL
#define EPD_SDIN_PIN    GPIO_NUM_12  //MOSI
#define EPD_SDIO_PIN    GPIO_NUM_11  //MISO
#define EPD_BUSY_PIN    GPIO_NUM_47  //BUSY_N（低=忙）
#define EPD_RST_PIN     GPIO_NUM_48  //RST_N
#define EPD_CS0_PIN     GPIO_NUM_14  //CSB_M（主面板）
#define EPD_CS1_PIN     GPIO_NUM_10  //CSB_S（从面板）
#else
// 709 (GDEB0709E01) 双面板屏：4线SPI(command_bits)，双CS，无DC
#define EPD_SCK_PIN     GPIO_NUM_9   //SCK
#define EPD_SDIN_PIN    GPIO_NUM_41  //MOSI
#define EPD_SDIO_PIN    GPIO_NUM_40  //MISO(读取用)
#define EPD_BUSY_PIN    GPIO_NUM_7   //BUSY
#define EPD_RST_PIN     GPIO_NUM_6   //RES
#define EPD_CS0_PIN     GPIO_NUM_18  //CS0(左面板)
#define EPD_CS1_PIN     GPIO_NUM_17  //CS1(右面板)
#define EPD_LOAD_SW_PIN GPIO_NUM_45 //面板电源负载开关
#endif
#else
#define EPD_SCK_PIN  GPIO_NUM_48  //SCK
#define EPD_SDIN_PIN GPIO_NUM_47  //SDIN
#define EPD_BUSY_PIN GPIO_NUM_11  //BUSY
#define EPD_RST_PIN  GPIO_NUM_12  //RES
#define EPD_DC_PIN   GPIO_NUM_13  //DC
#define EPD_CS_PIN   GPIO_NUM_14  //CS
#endif

#define EPD_SPI_HOST SPI2_HOST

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

/*********************************************************************
* TYPEDEFS
*/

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

/**
 * @brief 初始化电子纸硬件
 *
 * 此函数用于初始化电子纸硬件，包括GPIO和SPI配置，使其处于可用状态。
 * 在使用其他电子纸相关函数之前，必须先调用此函数。
 */
void hal_epd_init(void);

/**
 * @brief 释放电子纸硬件资源
 *
 * 此函数用于释放电子纸硬件资源，包括GPIO和SPI配置，使电子纸无法再使用。
 */
void hal_epd_deinit(void);

/**
 * @brief 初始化电子纸显示
 *
 * 此函数用于初始化电子纸显示参数，准备显示内容。
 */
void hal_epd_display_init(void);

/**
 * @brief 显示白色屏幕
 *
 * 此函数用于将电子纸显示为全白色。
 */
void hal_epd_display_white(void);

/**
 * @brief 显示黑色屏幕
 *
 * 此函数用于将电子纸显示为全黑色。
 */
void hal_epd_display_black(void);

/**
 * @brief 显示黄色屏幕
 *
 * 此函数用于将电子纸显示为全黄色。
 */
void hal_epd_display_yellow(void);

/**
 * @brief 显示红色屏幕
 *
 * 此函数用于将电子纸显示为全红色。
 */
void hal_epd_display_red(void);

/**
 * @brief 显示蓝色屏幕
 *
 * 此函数用于将电子纸显示为全蓝色。
 */
void hal_epd_display_blue(void);

/**
 * @brief 显示绿色屏幕
 *
 * 此函数用于将电子纸显示为全绿色。
 */
void hal_epd_display_green(void);

/**
 * @brief 显示图片数据
 *
 * 此函数用于在电子纸上显示图片数据。
 *
 * @param picData 图片数据指针
 */
void hal_epd_display_pic(const unsigned char* picData);

/**
 * @brief 显示 .film 文件数据
 *
 * 此函数用于在电子纸上显示 .film 格式的文件数据。
 * 根据 film.md 规范解析文件头和像素数据，支持 4bit 颜色编码。
 *
 * @param filmData .film 文件数据指针（包含 32 字节文件头）
 */
void hal_epd_display_film(const unsigned char* filmData);

/**
 * @brief 设置 .film 显示是否旋转 180°（Still 相框正放/反放）
 *
 * @param enable 1=旋转 180°，0=正常方向
 */
void hal_epd_set_rotate180(uint8_t enable);

/**
 * @brief 局部窗口刷新（单面板）
 *
 * 仅对指定面板的局部窗口更新图像，可用于时钟等小区域动态刷新。
 * 窗口坐标以单面板为参考：整屏 1200 宽由 CS0(左)/CS1(右) 两块各 600 宽的面板拼接，
 * 左半屏局部窗口用 panel=0，右半屏用 panel=1（x_start 相对该面板）。
 * 约束（与官方驱动一致）：x_start 为 4 的倍数，x_start+width <= 600，
 * y_start 为 2 的倍数，y_start+height <= 1600 且为 2 的倍数。
 *
 * @param panel 面板编号：0=CS0(左面板)，1=CS1(右面板)
 * @param x_start 窗口起始 X（像素，相对该面板，需为 4 的倍数）
 * @param y_start 窗口起始 Y（像素，需为 2 的倍数）
 * @param width 窗口宽度（像素，需满足 x_start+width <= 600）
 * @param height 窗口高度（像素，需满足 y_start+height <= 1600）
 * @param data 窗口图像数据（4bpp，字节数 = width*height/2）
 * @param display_enable 非 0 时立即执行刷新（PON/DRF/POF），否则只写入窗口数据
 * @return 0 成功；负数参数错误（-1~-8 与官方驱动一致，-9 data 为空）
 */
int32_t hal_epd_partial_update(uint8_t panel, uint16_t x_start, uint16_t y_start,
                               uint16_t width, uint16_t height,
                               const unsigned char* data, uint8_t display_enable);

/**
 * @brief 电子纸进入睡眠模式
 *
 * 此函数用于将电子纸进入睡眠模式，以节省电量。
 */
void hal_epd_sleep(void);

/**
 * @brief 电子纸关闭电源
 *
 * 此函数用于将电子纸电源关闭，以节省电量。
 */
void hal_epd_pwroff(void);

#ifdef __cplusplus
}
#endif

#endif /* __HAL_EPD_H__ */