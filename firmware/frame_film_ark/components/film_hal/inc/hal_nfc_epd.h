#ifndef __HAL_NFC_EPD_H__
#define __HAL_NFC_EPD_H__

/*********************************************************************
 * INCLUDES
 */
#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */
#define HAL_NFC_EPD_TAG                 "HAL_NFC_EPD"

/* 华为 3.98" 无源四色墨水屏（552x768）几何，仅用于界面显示 */
#define HAL_NFC_EPD_WIDTH               (552u)
#define HAL_NFC_EPD_HEIGHT              (768u)

/* 刷图数据上限：105984 字节 2bpp 原图经 LZO 压缩 + 每 250B 一个 7 字节包头后仍在 100KB 内 */
#define HAL_NFC_EPD_BLOB_MAX            (200u * 1024u)

/*********************************************************************
* TYPEDEFS
*/

/**
 * @brief 刷图进度回调（在会话任务上下文调用，必须短小）
 *
 * @param percent 0~100
 */
typedef void (*hal_nfc_epd_progress_t)(uint8_t percent, void *ctx);

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 检测并把无源屏选入选卡会话（ISO-DEP 已握好手、D1 已通过）
 *
 * 流程与 tools/nfc_epd_probe 实测一致：场上电 → 纯载波预充 → 0x7A 7 位短帧唤醒
 * → RATS → 再预充 → D1 读屏信息。成功返回后会话保持选中状态，可直接调
 * hal_nfc_epd_upload()；期间不能调 hal_nfc_emu_*（会把射频切走）。
 *
 * 失败时会自动结束读卡模式（场关闭），调用方可以间隔一段时间重试。
 *
 * @param precharge_ms   纯载波预充时长（实测需要 10s 才能充满）
 * @param wake_window_ms 唤醒帧应答窗口（实测 2000ms 足够稳定）
 * @return ESP_OK 成功；ESP_ERR_TIMEOUT 无应答；其它为链错误
 */
esp_err_t hal_nfc_epd_detect(uint32_t precharge_ms, uint32_t wake_window_ms);

/** @brief 会话是否处于"已选中并可刷图"状态 */
bool hal_nfc_epd_session(void);

/**
 * @brief 把整包刷图数据写入屏幕（D8 扩展信息 → PIN → D3 x N → D4 → DE）
 *
 * blob 是主机侧已经拼好的 D3 应用层包串联：每个包自描述长度
 * （包头 0xF0 0xD3 的 byte[4] = 载荷长度 + 2），因此无需额外的长度表。
 *
 * @param blob 数据起始
 * @param len  数据总长
 * @param cb   进度回调，可为 NULL
 * @param ctx  回调上下文
 * @return ESP_OK 屏幕已刷新完成；其它值为失败原因（会话随后已释放）
 */
esp_err_t hal_nfc_epd_upload(const uint8_t *blob, uint32_t len, hal_nfc_epd_progress_t cb,
                             void *ctx);

/**
 * @brief 请求中止正在进行的刷图（可从其它任务调用）
 *
 * 只置标志，真正的射频收尾由会话任务在下一个检查点完成，避免跨任务抢 SPI。
 */
void hal_nfc_epd_abort(void);

/** @brief 结束会话并关闭射频场（幂等；通常由会话任务在收尾时调用） */
void hal_nfc_epd_release(void);

#ifdef __cplusplus
}
#endif

#endif /* __HAL_NFC_EPD_H__ */
