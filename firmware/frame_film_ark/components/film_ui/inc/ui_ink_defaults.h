#ifndef __UI_INK_DEFAULTS_H__
#define __UI_INK_DEFAULTS_H__

/* 由 tools/ui-assets/gen_ink_icons.py 生成，请勿手改。
 * Ink 皮肤专属内置图标：160x160 1bpp 原始位图（1=黑 0=白，MSB 在左），
 * SD 卡上没有可用 160x160 icon.bin 或校验失败时由 ui_assets 回退使用。
 * 仅 CONFIG_FILM_UI_INK 构建引用；Ark 皮肤用 ui_defaults.{h,c}（80x80）。 */

#include <stdint.h>

/* ui_ink_icon_image：图片 / 相册叠图 */
extern const uint8_t ui_ink_icon_image[3200];

/* ui_ink_icon_pass：通行证 / 工牌 */
extern const uint8_t ui_ink_icon_pass[3200];

/* ui_ink_icon_wallet：卡包 / 钱包 */
extern const uint8_t ui_ink_icon_wallet[3200];

/* ui_ink_icon_template：模板 / 排版格 */
extern const uint8_t ui_ink_icon_template[3200];

/* ui_ink_icon_clock：时钟 / 闹钟 */
extern const uint8_t ui_ink_icon_clock[3200];

/* ui_ink_icon_animation：动图 / 魔法棒 */
extern const uint8_t ui_ink_icon_animation[3200];

/* ui_ink_icon_settings：设置 / 齿轮 */
extern const uint8_t ui_ink_icon_settings[3200];

/* ui_ink_icon_tamago：宠物 / 小猫 */
extern const uint8_t ui_ink_icon_tamago[3200];

/* ui_ink_icon_woink：喔Ink / 相机闪光 */
extern const uint8_t ui_ink_icon_woink[3200];

/* ui_ink_icon_gb：游戏 / 掌机 */
extern const uint8_t ui_ink_icon_gb[3200];

#endif /* __UI_INK_DEFAULTS_H__ */
