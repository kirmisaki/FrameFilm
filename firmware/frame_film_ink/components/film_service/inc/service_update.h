#ifndef __SERVICE_UPDATE_H__
#define __SERVICE_UPDATE_H__

/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>
#include <stdbool.h>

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
 * @brief 设备侧在线升级状态
 *
 * 数值同时透传给 app 层的 UI 消息（app_update_status_t），改动时两端一起改。
 */
typedef enum {
    SERVICE_UPDATE_IDLE = 0,
    SERVICE_UPDATE_CHECKING,      // 正在拉取 CI 清单
    SERVICE_UPDATE_UP_TO_DATE,    // 当前构建已是最新
    SERVICE_UPDATE_DOWNLOADING,   // 正在下载并写入 OTA 槽
    SERVICE_UPDATE_APPLYING,      // 已切启动分区，等待重启
    SERVICE_UPDATE_ERROR,
} service_update_state_t;

/* 错误码（app 层按同一套数值转成界面文案） */
#define SERVICE_UPDATE_ERR_NONE        (0)
#define SERVICE_UPDATE_ERR_WIFI_OFF    (1)   // WiFi 开关未打开
#define SERVICE_UPDATE_ERR_WIFI_CONN   (2)   // WiFi 未连接
#define SERVICE_UPDATE_ERR_NO_CRED     (3)   // 没有保存过的 SSID
#define SERVICE_UPDATE_ERR_NET         (4)   // 连接/下载网络失败
#define SERVICE_UPDATE_ERR_HTTP        (5)   // 服务器返回非 200
#define SERVICE_UPDATE_ERR_MANIFEST    (6)   // 清单格式无效
#define SERVICE_UPDATE_ERR_TARGET      (7)   // 清单里没有匹配本机硬件的固件
#define SERVICE_UPDATE_ERR_SIZE        (8)   // 固件超出 OTA 分区
#define SERVICE_UPDATE_ERR_OTA         (9)   // 写入/校验 OTA 失败
#define SERVICE_UPDATE_ERR_TIMEOUT     (10)  // 升级等待超时
#define SERVICE_UPDATE_ERR_CANCEL      (11)  // 被调用方取消
#define SERVICE_UPDATE_ERR_BUSY        (12)  // 已有传输在进行

typedef struct {
    uint8_t state;      // service_update_state_t
    uint8_t progress;   // 0~100（仅 DOWNLOADING 有意义）
    uint8_t error;      // SERVICE_UPDATE_ERR_*
    char version[24];   // 清单里的 displayVersion
} service_update_status_t;

/* 状态变化回调：在升级任务上下文调用，回调内不要做阻塞操作 */
typedef void (*service_update_notify_t)(const service_update_status_t *st);

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 检查 CI 最新固件并在有更新时自动下载、切换启动分区
 *
 * 需要 WiFi 已连接（调用方先判）；内部会临时复用给定凭据连接目标 AP，
 * 完成后由 service_wifi 的直连流程恢复原配置。
 *
 * @param ssid     已保存的 WiFi SSID（非空）
 * @param password 已保存的密码（开放网络传空串）
 * @param notify   状态回调，可为 NULL
 * @return 0 已启动；1 正忙；2 参数无效；3 资源不足
 */
int service_update_check_start(const char *ssid, const char *password, service_update_notify_t notify);

/**
 * @brief 取当前状态快照（任意上下文可调用）
 */
void service_update_get_status(service_update_status_t *out);

/**
 * @brief 取消检查/下载（不会撤销已经 apply 的启动分区）
 */
void service_update_cancel(void);

bool service_update_busy(void);

#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_UPDATE_H__ */
