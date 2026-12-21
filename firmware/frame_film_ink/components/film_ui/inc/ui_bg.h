#ifndef __UI_BG_H__
#define __UI_BG_H__

/*********************************************************************
 * frame_film_ink 彩底层（ColorFast 8bpp 整屏）程序化生成
 *
 * 主菜单 / 休眠卡两套纯色底图：只用 ui_theme.h 的语义索引，纯实色填充，
 * 无网点、无抖动。生成的帧直接交给 ui_display 作为 ColorFast 背景，
 * 黑墨（I1 墨迹层）由 ui_display 在推屏前按像素合成进去。
 *
 * 纯 C、不依赖 IDF / LVGL（主机单测可直接编译本文件做像素取样）。
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>

#include "ui_theme.h"

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */
/* 星期取值与 struct tm 的 tm_wday 一致：0 = 周日 ... 6 = 周六 */
#define UI_BG_WD_SUN        (0)
#define UI_BG_WD_MON        (1)
#define UI_BG_WD_TUE        (2)
#define UI_BG_WD_WED        (3)
#define UI_BG_WD_THU        (4)
#define UI_BG_WD_FRI        (5)
#define UI_BG_WD_SAT        (6)

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 主菜单彩底：纸板底 + 白卡套 + 黄卡活区 + 藕粉挂绳 + 四角小装饰
 *
 * @param frame 输出缓冲，UI_THEME_BYTES（480*720）字节，8bpp ColorFast 索引
 */
void ui_bg_menu(uint8_t *frame);

/**
 * @brief 休眠卡彩底：夜紫底 + 星月 + 旋转的黄卡（含静态墨迹：闭眼/zzz/打烊）+ 底部白字
 *
 * 休眠页无交互、画完即睡，所以全部静态内容（包括墨迹与底部"晚安 / 日期"白字）
 * 都在生成时烘进彩底，I1 墨迹层为空。
 *
 * @param frame   输出缓冲，UI_THEME_BYTES 字节
 * @param month   月 1..12（越界按 1 处理）
 * @param day     日 1..31（越界按 1 处理）
 * @param weekday UI_BG_WD_*（0..6）
 * @param english 非 0 时日期用英文格式（如 "DEC 20 SAT"）
 */
void ui_bg_sleep(uint8_t *frame, uint8_t month, uint8_t day, uint8_t weekday, uint8_t english);

/**
 * @brief 开机页彩底：灰绿底 + 白卡套 + 黄卡 + 藕粉挂绳 + 四角装饰
 *
 * 开机页动态内容（标题/进度/遥测）全部落在黄卡内，卡外不放 I1 墨迹；
 * 因此卡套、挂扣与黄卡的黑色描边直接烘进彩底（与主菜单/休眠卡同款版式）。
 *
 * @param frame 输出缓冲，UI_THEME_BYTES（480*720）字节，8bpp ColorFast 索引
 */
void ui_bg_boot(uint8_t *frame);

/**
 * @brief 把逻辑 I1 墨迹 + 逻辑彩底合成并转置成面板物理 8bpp（720×480）
 *
 * 与 ui_display 的 ui_i1_to_mono / ui_i1_to_color 使用同一坐标映射
 * （ui_conf.h：UI_ROTATE_90_CW = 1，UI_I1_BIT_BLACK = 0）：
 *   物理 (dx, dy) ← 逻辑 (sx = dy, sy = 719 - dx)
 * 驱动按物理横屏 720×480 行优先读取 ColorFast 8bpp；若直接送 480×720 逻辑帧，
 * 屏上会错位重复（实测故障）。
 *
 * @param i1     逻辑 I1 墨迹缓冲（480×720，1bpp，MSB 在前，位 0 = 黑）
 * @param bg_src 逻辑彩底（480×720，8bpp 索引）
 * @param out    物理 8bpp 输出（720×480，行优先）；黑墨处写 INK(0)
 */
void ui_bg_compose_native(const uint8_t *i1, const uint8_t *bg_src, uint8_t *out);

#ifdef __cplusplus
}
#endif

#endif /* __UI_BG_H__ */
