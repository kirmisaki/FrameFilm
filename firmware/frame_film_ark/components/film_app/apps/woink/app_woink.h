#ifndef __APP_WOINK_H__
#define __APP_WOINK_H__

/*********************************************************************
 * INCLUDES
 */
#include "app_interface.h"

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */
/* 界面消息（与其它 app 的编号错开：菜单 0x11/0x15、设置 0x13/0x16~0x18、
   卡包 0x21~0x23、通行证 0x30/0x31） */
#define APP_UI_REQ_WOINK_SYNC        (0x40)   // 上行：无负载，请求下发快照
#define APP_UI_MSG_WOINK_SNAP        (0x41)   // 下行：payload = woink_snap_t

/*********************************************************************
 * GLOBAL VARIABLES
 */

/**
 * @brief 喔Ink app 接口实例（UI 层，仅 n16r8）
 *
 * 用设备自身的 ST25R3916 给华为 3.98" 无源四色墨水屏供电并刷图：
 * 进入后循环检测屏幕，检测到即保持载波，等待 ForFilm 网页经 BLE 0x70~0x74
 * 把整块刷图数据送过来。
 */
extern const app_entry_t g_app_woink_entry;

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief BLE 喔Ink 通道入口（app_task 上下文，由 app_manager 路由）
 *
 * 通道语义见 service_ble.h 的 0x70~0x74 注释。
 */
void app_woink_on_ble_cmd(uint8_t ch, const uint8_t *data, uint8_t len);

/**
 * @brief 离开喔Ink：停止检测/刷屏任务并交还射频
 *
 * 会等待后台任务收尾（上限约 2s），之后卡包/模拟可以安全接管射频。
 * app_task 上下文。
 */
void app_woink_leave(void);

/**
 * @brief 入睡前停止全部射频活动（app_task 上下文）
 */
void app_woink_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_WOINK_H__ */
