#ifndef __APP_BOOT_H__
#define __APP_BOOT_H__

/*********************************************************************
 * INCLUDES
 */
#include "app_interface.h"

/*********************************************************************
 * CPPMIX
 */
#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
* TYPEDEFS
*/
/**
 * @brief 开机自检遥测项
 *
 * 只放**真实值**，不放假数据：面板/内存/存储都是固件确实知道的。
 */
typedef struct {
    const char *name;    // "PANEL" / "MEMORY" / "STORAGE" / "DISPLAY"
    const char *value;   // 已格式化的 ASCII
} app_boot_tele_t;

/*********************************************************************
 * MACROS
 */
/* 开机页的进度节奏与在屏时长。
 *
 * 进度条由**页面自己**推进（`lv_timer`），不靠外部投消息。
 *
 * 开机页是假彩底页（ui_bg_boot）：建页后首帧先 ColorFast 整屏（含清场约 3~4.6s），
 * 期间 ui_task 阻塞在 flush 里，进度条不会动；之后每格推进都只在黄卡活区内走
 * mono 差分（未开会话时单帧约 200ms）。因此每格节拍取 300ms，保证一次只点亮一格。
 * 10 格 × 300ms = 3s；加上首帧 ColorFast 约 4s，走满后再停 2 拍展示"开张啦"，
 * 合计约 8s 后上报切页（进主菜单还要一次主菜单彩底的 ColorFast）。 */
#define APP_BOOT_SEG_NUM        (10)    // 进度条格数
#define APP_BOOT_STEP_MS        (300)   // 每格节拍（≥ mono 单帧耗时，保证一格一格走）
#define APP_BOOT_DONE_HOLD_TICKS (2)    // 走满后停留的节拍数（让"开张啦 100%"被看清）

/* 兜底超时：正常路径由**页面**走完进度后上报（APP_UI_REQ_BOOT_DONE），
 * 这个定时器只在页面没能上报时（构建/渲染失败等）保证不把用户卡在开机页。
 * 取值要**明显大于**正常路径（≈8s），否则会在进度条快走完时抢先切页、
 * 把"加载完了再进菜单"变成"进度条没走完就跳走"。 */
#define APP_BOOT_FALLBACK_MS    (35000)

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 取得开机页的页面契约（由 app_manager_boot_show 展示）
 */
const app_ui_ops_t *app_boot_ops(void);

/**
 * @brief 登记遥测项（页面创建时读取）
 *
 * 由 app_init 在展示开机页之前填好，页面只渲染。
 */
void app_boot_set_telemetry(const app_boot_tele_t *items, uint8_t count);

#ifdef __cplusplus
}
#endif

#endif /* __APP_BOOT_H__ */
