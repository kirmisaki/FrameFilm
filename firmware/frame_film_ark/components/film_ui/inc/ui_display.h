#ifndef __UI_DISPLAY_H__
#define __UI_DISPLAY_H__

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
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 申请显示资源（延迟申请，须在 ui_task 上下文调用）
 *
 * 分配 I1 渲染缓冲与 mono 帧缓冲，创建 display 并注册 flush 回调。幂等。
 *
 * **按需申请、用完即还**：UI 层与 DIRECT 层互斥，两块缓冲（共 86KB）不应常驻——
 * 否则会与图片 app 需要的大块连续 PSRAM（8bpp film 需 345KB）抢内存。
 *
 * @return 0 成功；-1 失败（已在内部回收）
 */
int ui_display_acquire(void);

/**
 * @brief 归还显示资源（幂等）
 *
 * 删除 display 并释放两块缓冲，把 PSRAM/内部 RAM 还给其它子系统。
 */
void ui_display_release(void);

/**
 * @brief 打开/关闭"把帧推给面板"的闸门
 *
 * 关闭时 flush 仍然会被 LVGL 调用，但不推面板（仅 flush_ready），
 * 用于暂停期间避免 UI 覆盖直绘内容。
 *
 * @param enable 非 0 打开
 */
void ui_display_set_output(int enable);

/**
 * @brief 标记整屏为脏，触发下一次整屏重绘
 *
 * 用于 resume 后覆盖直绘内容。
 */
void ui_display_invalidate_all(void);

/**
 * @brief 最近一次真正推屏的时刻（esp_timer µs）；0 表示本页还没推过
 *
 * 供 ui_task 判断"UI 已经空闲多久"，据此关掉黑白快刷会话给面板断电
 * （会话期间帧间保持上电，见 hal_epd_mono_session_begin）。
 */
int64_t ui_display_last_flush_us(void);

/**
 * @brief 复制最近一次推屏的物理 mono 位图（截图用）
 *
 * 缓冲为 720x480、1bpp、MSB 在前、1=黑，与 .film Format 0x01 主体一致。
 * 可在 app 任务调用：内部用互斥锁与 ui_task 的帧转换互斥。
 *
 * @param dst 目标缓冲
 * @param len 目标缓冲长度（必须 ≥ UI_MONO_BYTES）
 * @return 0 成功；-1 UI 显示未申请/参数无效；-2 当前为彩色卡页面（mono 缓冲不是当前画面）
 */
int ui_display_snapshot_mono(uint8_t *dst, uint32_t len);

/* ui_task 专用。卡片像素由页面持有，remove 后方可释放。坐标为逻辑竖屏。 */
int ui_display_set_color_card(const uint8_t *pixels, int x, int y, int w, int h);
void ui_display_clear_color_card(void);

/* ui_task only. Borrow one validated native ABC9 body (no framebuffer copy).
 * First flush / successful reload / output resume replays it through the HAL;
 * ordinary LVGL invalidation and status updates never overwrite or replay it.
 * clear_color_card removes either card type before the page frees its pixels. */
int ui_display_set_abc9_card(const uint8_t *pixels, uint32_t size);
/* Validated physical ColorFast body, exclusive/fullscreen, borrowed as ABC9. */
int ui_display_set_fast_card(const uint8_t *pixels, uint32_t size);
/* FFUI v3 logical I1 + optional avatar. Keeps LVGL shell/layout; body borrowed.
 * abc9 selects I006 (otherwise ColorFast). No full ABC9 scratch is allocated. */
int ui_display_set_compact_card(const uint8_t *body, uint32_t size,
                                int x, int y, int abc9, int avatar);

/* ---- frame_film_ark 假彩色页背景（背景 + mono 墨迹叠层） ----
 *
 * 用法（ui_task 上下文，页面 create 里）：
 *   1. px = ui_display_bg_begin();  取整屏 8bpp 逻辑画布（480x720 竖屏，PSRAM）
 *   2. 用 ui_bg_menu(px) / ui_bg_boot(px) / ui_bg_sleep(px, ...) 画彩底
 *   3. ui_display_bg_commit();      下一帧 flush 先把 I1 墨迹合成进彩底并按面板
 *                                   物理 720x480 转置（ui_bg_compose_native，映射与
 *                                   mono 相同），再 ColorFast 刷彩底并重设 mono
 *                                   差分基线；之后页面内的变化只走 mono 差分
 *                                   （只允许落在黄卡活区）。
 * 内部另持一块 720x480 物理 ColorFast 输出帧；离开页面（release /
 * clear_color_card / bg_clear）时两块画布一起释放。 */
uint8_t *ui_display_bg_begin(void);
void ui_display_bg_commit(void);
void ui_display_bg_clear(void);
int ui_display_bg_active(void);

#ifdef __cplusplus
}
#endif

#endif /* __UI_DISPLAY_H__ */
