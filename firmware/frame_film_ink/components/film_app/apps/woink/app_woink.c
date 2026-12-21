/**
 * 喔Ink（仅 n16r8）：用设备自身的 NFC 给华为 3.98" 无源四色墨水屏刷图
 *
 * 分工：
 *   本 app（app_task）   —— BLE 0x70~0x74 收主机侧拼好的刷图数据、维护状态机
 *   woink_nfc（独立任务）—— 循环检测屏幕并调用 hal_nfc_epd 完成刷屏
 *   ui_task             —— 只渲染快照，不碰射频与服务层
 *
 * 为什么刷屏要独立任务：一次完整刷屏（预充 10s×2 + D3 若干 + 刷新等待 22s）
 * 接近一分钟，放在 app_task 里会把按键与所有 BLE 事件一起堵住。
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_heap_caps.h"

#include "sys_cfg.h"
#include "sys_log.h"

#include "hal_nfc.h"
#include "hal_nfc_epd.h"
#include "service_ble.h"

#include "ui_core.h"
#include "ui_ops.h"
#include "ui_fonts.h"
#include "ui_conf.h"

#include "app_shell.h"
#include "app_typography.h"
#include "app_language.h"
#include "app_manager.h"
#include "app_woink.h"
#include "woink_nfc_icon.h"   /* 96x96 1bpp NFC 图标（由 tools 从设计稿素材生成） */

#if (SYS_NFC_ENABLE == 1)

/*********************************************************************
 * MACROS
 */
#define WOINK_TAG                   "app_woink"

/* 屏取电很慢：实测纯载波 10s 才能把它充满，唤醒窗口 2s 才稳定 */
#define WOINK_PRECHARGE_MS          (10000)
#define WOINK_WAKE_WINDOW_MS        (2000)
/* 没检测到：先把场关掉歇一会儿再上电（无源屏需要一次完整的断电→上电才会重启） */
#define WOINK_SCAN_GAP_MS           (2000)
/* 检测到但还没开始传图：最多保持载波这么久，之后放开射频重新扫 */
#define WOINK_IDLE_HOLD_MS          (90000)
/* 接收会话无数据超过这个时间就作废（网页中途关掉时不能一直开着载波） */
#define WOINK_RX_TIMEOUT_MS         (120000)
/* 刷新完成后先不重新上电，让屏保持断电显示 */
#define WOINK_DONE_HOLD_MS          (6000)

#define WOINK_TASK_PRIO             (4)
#define WOINK_TASK_CORE             (1)
#define WOINK_TASK_STACK            (4096)
#define WOINK_LEAVE_WAIT_MS         (3000)

/* 状态（与 BLE 0x73 回包一致） */
#define WOINK_ST_SCAN               (0)  // 检测中
#define WOINK_ST_DETECTED           (1)  // 已检测到屏幕
#define WOINK_ST_RECEIVING          (2)  // 正在接收网页数据
#define WOINK_ST_FLASHING           (3)  // 正在刷新屏幕
#define WOINK_ST_DONE               (4)  // 刷新完成
#define WOINK_ST_ERROR              (5)  // 失败

/* 错误码（BLE 0x73 第三字节） */
#define WOINK_ERR_NONE              (0)
#define WOINK_ERR_NFC               (1)  // 屏不在线 / 握手失败
#define WOINK_ERR_DATA              (2)  // 数据格式或校验失败
#define WOINK_ERR_NOMEM             (3)
#define WOINK_ERR_ABORT             (4)
#define WOINK_ERR_TIMEOUT           (5)

/* BLE 回包状态码 */
#define WOINK_RSP_OK                (0)
#define WOINK_RSP_BUSY              (1)
#define WOINK_RSP_PARAM             (2)
#define WOINK_RSP_NOSESSION         (4)
#define WOINK_RSP_NOMEM             (5)

/* 版式与 tools/ui-mockup/woink.html 1:1（480x720 逻辑坐标）：
   标题行 22 + 间距 10 + 面板 564 + 间距 6 + 说明行 24 = 626，正好等于正文高度 */
#define WOINK_CONTENT_W             (UI_LOGICAL_W - 2 * SHELL_BODY_PAD_X)
#define WOINK_HEAD_H                (22)
#define WOINK_PANEL_W               (405)
#define WOINK_PANEL_H               (564)
#define WOINK_PANEL_R               (64)     /* 实物是大圆角：外框 64 / 内玻璃 56 */
#define WOINK_CORE_R                (56)
#define WOINK_PANEL_PAD             (5)      /* 外框与内玻璃之间的"白胶圈" */
#define WOINK_CAPTION_H             (24)
#define WOINK_SEG_NUM               (20)     /* 分段进度条格数 */
#define WOINK_SEG_H                 (8)
#define WOINK_STAMP_H               (56)

/*********************************************************************
* TYPEDEFS
*/
typedef struct {
    uint8_t state;
    uint8_t progress;
    char title[28];
    char note[64];     /* UTF-8 中文 3 字节/字，留足最长的说明行 */
} woink_snap_t;

/*********************************************************************
 * LOCAL VARIABLES
 */
/* 射频任务 */
static TaskHandle_t m_handle = NULL;
static atomic_bool m_running;
static atomic_bool m_exit;
static atomic_bool m_flash_req;
static atomic_bool m_discard;

/* 状态（两个任务都会写，单字节读写足够） */
static volatile uint8_t m_state = WOINK_ST_SCAN;
static volatile uint8_t m_progress;
static volatile uint8_t m_error;

/* 接收会话：只有 app_task 分配，刷屏任务用完后释放 */
static uint8_t *m_blob = NULL;
static uint32_t m_total;
static uint32_t m_received;
static uint32_t m_crc_expect;
static uint32_t m_crc;
static volatile TickType_t m_last_rx_tick;
/* 缓冲互斥：app_task 往 blob 里 memcpy，射频任务在超时/收尾时 free；
   两者必须串行，否则会踩坏堆。 */
static SemaphoreHandle_t m_buf_lock;

/* 已下发给页面的快照（用于变更检测，避免无谓刷屏） */
static woink_snap_t m_last_snap;
static uint8_t m_snap_valid;

/* UI 控件（仅 ui_task 持有）：每个状态一页，切态只改显隐与文案 */
static app_shell_t m_shell;
static lv_obj_t *m_layer[6];            /* 下标 = WOINK_ST_* */
static lv_obj_t *m_title[6];            /* 每层主文案（24px；完成/失败是印章条里的字） */
static lv_obj_t *m_note[6];             /* 每层说明（14px） */
static lv_obj_t *m_pct[2];              /* 0=接收 1=刷新（36px 大号百分比） */
static lv_obj_t *m_seg[2][WOINK_SEG_NUM];
static uint8_t m_seg_pct[2] = {0xFF, 0xFF};
static lv_obj_t *m_chip_box;            /* 面板下方右侧的状态 chip */
static lv_obj_t *m_chip_label;
static uint8_t m_cur_layer = 0xFF;
/* 上次已落到控件上的快照（去重，避免无谓的整屏刷新） */
static woink_snap_t m_applied;
static uint8_t m_applied_valid;

/* NFC 图标：96x96 1bpp → L8（1:1 显示，不缩放），首次建页时展开一次 */
static uint8_t m_nfc_l8[WOINK_NFC_ICON_W * WOINK_NFC_ICON_H];
static lv_image_dsc_t m_nfc_dsc;
static uint8_t m_nfc_ready;

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static void woink_task(void *arg);
static void woink_post_snapshot(void);
static void woink_free_blob(void);

/** @brief 取缓冲锁；未创建（早期）时视为成功，交给调用点的时序保证 */
static bool woink_buf_lock(void)
{
    return (m_buf_lock == NULL) || (xSemaphoreTake(m_buf_lock, pdMS_TO_TICKS(200)) == pdTRUE);
}

static void woink_buf_unlock(void)
{
    if(m_buf_lock != NULL)
    {
        xSemaphoreGive(m_buf_lock);
    }
}

static uint32_t woink_crc32(uint32_t c, const uint8_t *p, uint32_t len)
{
    while(len--)
    {
        c ^= *p++;
        for(int i = 0; i < 8; i++)
        {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1u)));
        }
    }
    return c;
}

static void woink_free_blob(void)
{
    if(m_blob != NULL)
    {
        heap_caps_free(m_blob);
        m_blob = NULL;
    }
    m_total = 0;
    m_received = 0;
    m_crc = 0xFFFFFFFFu;
    m_crc_expect = 0;
}

/**
 * @brief 组装状态快照（文案随语言切换，全部为静态字符串）
 */
static void woink_build_snap(woink_snap_t *s)
{
    memset(s, 0, sizeof(*s));
    s->state = m_state;
    s->progress = m_progress;

    switch(m_state)
    {
    case WOINK_ST_DETECTED:
        snprintf(s->title, sizeof(s->title), "%s", app_text("墨水屏在线", "DISPLAY ONLINE"));
        snprintf(s->note, sizeof(s->note), "%s",
                 app_text("用 ForFilm 网页传图 · Frame → 喔INK",
                          "FORFILM WEB / FRAME > WOINK"));
        break;
    case WOINK_ST_RECEIVING:
        snprintf(s->title, sizeof(s->title), "%s", app_text("正在接收图片", "RECEIVING IMAGE"));
        snprintf(s->note, sizeof(s->note), "%s", app_text("请保持连接，勿移开屏幕", "KEEP CONNECTED / KEEP DISPLAY IN PLACE"));
        break;
    case WOINK_ST_FLASHING:
        snprintf(s->title, sizeof(s->title), "%s", app_text("正在刷新屏幕", "REFRESHING DISPLAY"));
        snprintf(s->note, sizeof(s->note), "%s", app_text("约需一分钟，请勿移开", "ABOUT ONE MINUTE, DO NOT MOVE"));
        break;
    case WOINK_ST_DONE:
        snprintf(s->title, sizeof(s->title), "%s", app_text("刷新完成", "REFRESH DONE"));
        snprintf(s->note, sizeof(s->note), "%s", app_text("可继续在网页更换图片", "SEND ANOTHER IMAGE ANYTIME"));
        break;
    case WOINK_ST_ERROR:
        snprintf(s->title, sizeof(s->title), "%s", app_text("刷新失败", "REFRESH FAILED"));
        switch(m_error)
        {
        case WOINK_ERR_NFC:
            snprintf(s->note, sizeof(s->note), "%s",
                     app_text("屏幕不在线，请重新贴屏", "DISPLAY LOST, PLACE IT AGAIN"));
            break;
        case WOINK_ERR_DATA:
            snprintf(s->note, sizeof(s->note), "%s",
                     app_text("图片数据无效，请重试", "IMAGE DATA INVALID, RETRY"));
            break;
        case WOINK_ERR_NOMEM:
            snprintf(s->note, sizeof(s->note), "%s",
                     app_text("内存不足，请重试", "OUT OF MEMORY, RETRY"));
            break;
        case WOINK_ERR_ABORT:
            snprintf(s->note, sizeof(s->note), "%s", app_text("已取消", "CANCELLED"));
            break;
        default:
            snprintf(s->note, sizeof(s->note), "%s",
                     app_text("屏幕未应答，请重新贴屏", "NO RESPONSE, PLACE IT AGAIN"));
            break;
        }
        break;
    case WOINK_ST_SCAN:
    default:
        snprintf(s->title, sizeof(s->title), "%s", app_text("正在检测墨水屏", "SCANNING FOR DISPLAY"));
        snprintf(s->note, sizeof(s->note), "%s",
                 app_text("把屏幕贴在设备 NFC 区域", "PLACE THE DISPLAY ON THE NFC AREA"));
        break;
    }
}

/**
 * @brief 状态变化后推一帧快照给页面（去重；任何任务上下文可调）
 */
static void woink_post_snapshot(void)
{
    woink_snap_t s;

    woink_build_snap(&s);
    if(m_snap_valid && memcmp(&s, &m_last_snap, sizeof(s)) == 0)
    {
        return;
    }
    m_last_snap = s;
    m_snap_valid = 1;
    (void)ui_core_post(APP_UI_MSG_WOINK_SNAP, &s, (uint8_t)sizeof(s));
}

/** @brief 刷新进度回调节流：只有百分比变化才更新（面板每帧约 1s，更新太密只会排队） */
static void woink_progress_cb(uint8_t percent, void *ctx)
{
    (void)ctx;
    /* 面板一帧约 1s，进度按 2% 粒度更新就够，避免消息队列堆积 */
    if(percent < (uint8_t)(m_progress + 2u) && percent != 100)
    {
        return;
    }
    m_progress = percent;
    woink_post_snapshot();
}

/*********************************************************************
 * 射频任务
 */
static void woink_task(void *arg)
{
    uint32_t idle_ms = 0;

    (void)arg;

    while(!atomic_load(&m_exit))
    {
        /* 网页主动取消：只重置状态，**不释放缓冲** —— 缓冲的所有权在 BEGIN/leave
           一侧，跨任务同时 free 与 memcpy 会踩坏堆。残留缓冲由下一次 BEGIN 或
           离开 app 时统一回收（最多 200KB PSRAM，可接受）。 */
        if(atomic_exchange(&m_discard, false))
        {
            if(m_state == WOINK_ST_RECEIVING || m_state == WOINK_ST_FLASHING)
            {
                m_state = hal_nfc_epd_session() ? WOINK_ST_DETECTED : WOINK_ST_SCAN;
                m_progress = 0;
                woink_post_snapshot();
            }
        }

        /* 刚刷完：让屏保持断电显示，也别立刻重新上电。
           期间若网页又开了新会话（state 已变成接收中），立刻回到主循环。 */
        if(m_state == WOINK_ST_DONE || m_state == WOINK_ST_ERROR)
        {
            for(uint32_t t = 0; t < WOINK_DONE_HOLD_MS && !atomic_load(&m_exit); t += 100)
            {
                if(m_state != WOINK_ST_DONE && m_state != WOINK_ST_ERROR)
                {
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            if(atomic_load(&m_exit))
            {
                break;
            }
            if(m_state == WOINK_ST_DONE || m_state == WOINK_ST_ERROR)
            {
                /* 回到检测态，等用户重新贴屏 */
                m_state = WOINK_ST_SCAN;
                m_progress = 0;
                m_error = WOINK_ERR_NONE;
                woink_post_snapshot();
            }
            continue;
        }

        if(!hal_nfc_epd_session())
        {
            esp_err_t err = hal_nfc_epd_detect(WOINK_PRECHARGE_MS, WOINK_WAKE_WINDOW_MS);

            if(err != ESP_OK)
            {
                /* 接收/刷屏期间不外泄状态：那些阶段由 BLE 会话与上传流程自己维护 */
                if(m_state != WOINK_ST_RECEIVING && m_state != WOINK_ST_FLASHING)
                {
                    if(m_state != WOINK_ST_SCAN)
                    {
                        m_state = WOINK_ST_SCAN;
                        m_progress = 0;
                        woink_post_snapshot();
                    }
                }
                for(uint32_t t = 0; t < WOINK_SCAN_GAP_MS && !atomic_load(&m_exit); t += 100)
                {
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
                continue;
            }
            idle_ms = 0;
            if(m_state == WOINK_ST_SCAN)
            {
                m_state = WOINK_ST_DETECTED;
                m_progress = 0;
                woink_post_snapshot();
            }
        }

        if(atomic_exchange(&m_flash_req, false))
        {
            m_state = WOINK_ST_FLASHING;
            m_progress = 0;
            woink_post_snapshot();

            esp_err_t err = hal_nfc_epd_upload(m_blob, m_total, woink_progress_cb, NULL);

            if(woink_buf_lock())
            {
                woink_free_blob();
                woink_buf_unlock();
            }
            hal_nfc_epd_release();

            if(err == ESP_OK)
            {
                m_state = WOINK_ST_DONE;
                m_progress = 100;
                m_error = WOINK_ERR_NONE;
                sys_logi(WOINK_TAG, "刷屏完成");
            }
            else
            {
                m_state = WOINK_ST_ERROR;
                m_progress = 0;
                m_error = (err == ESP_ERR_INVALID_STATE) ? WOINK_ERR_ABORT :
                          (err == ESP_ERR_INVALID_SIZE)    ? WOINK_ERR_DATA :
                          (err == ESP_ERR_TIMEOUT)         ? WOINK_ERR_TIMEOUT : WOINK_ERR_NFC;
                sys_logw(WOINK_TAG, "刷屏失败：%s", esp_err_to_name(err));
            }
            woink_post_snapshot();
            continue;
        }

        /* 状态跟"有没有接收会话"保持一致：有 blob 就是接收中（保持载波），
           否则在已检测到的稳态下按空闲计时放开射频。 */
        if(m_blob != NULL)
        {
            idle_ms = 0;
            if((xTaskGetTickCount() - m_last_rx_tick) > pdMS_TO_TICKS(WOINK_RX_TIMEOUT_MS))
            {
                /* 网页中途退出：放开射频回到检测态。缓冲在锁内回收，
                   避免与并发的 DATA 拷贝撞上。 */
                sys_logw(WOINK_TAG, "接收会话超时，丢弃并放开射频");
                if(woink_buf_lock())
                {
                    woink_free_blob();
                    m_state = WOINK_ST_SCAN;
                    m_progress = 0;
                    m_error = WOINK_ERR_ABORT;
                    woink_buf_unlock();
                }
                woink_post_snapshot();
                hal_nfc_epd_release();
                continue;
            }
            if(m_state != WOINK_ST_FLASHING && m_state != WOINK_ST_RECEIVING)
            {
                m_state = WOINK_ST_RECEIVING;
                woink_post_snapshot();
            }
        }
        else if(m_state == WOINK_ST_DETECTED)
        {
            idle_ms += 200;
            if(idle_ms >= WOINK_IDLE_HOLD_MS)
            {
                idle_ms = 0;
                hal_nfc_epd_release();
                m_state = WOINK_ST_SCAN;
                woink_post_snapshot();
                continue;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    hal_nfc_epd_release();
    if(woink_buf_lock())
    {
        woink_free_blob();
        woink_buf_unlock();
    }
    m_handle = NULL;
    atomic_store(&m_running, false);
    sys_logi(WOINK_TAG, "射频任务退出");
    vTaskDelete(NULL);
}

/*********************************************************************
 * BLE 会话
 */
static void woink_sess_begin(const uint8_t *d, uint8_t n)
{
    uint8_t rsp = WOINK_RSP_PARAM;

    if(n < 8)
    {
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_BEGIN, &rsp, 1);
        return;
    }
    const uint32_t total = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) |
                           ((uint32_t)d[2] << 8) | (uint32_t)d[3];
    const uint32_t crc = ((uint32_t)d[4] << 24) | ((uint32_t)d[5] << 16) |
                         ((uint32_t)d[6] << 8) | (uint32_t)d[7];

    if(m_state == WOINK_ST_FLASHING || atomic_load(&m_flash_req))
    {
        rsp = WOINK_RSP_BUSY;
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_BEGIN, &rsp, 1);
        return;
    }
    if(total == 0 || total > HAL_NFC_EPD_BLOB_MAX)
    {
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_BEGIN, &rsp, 1);
        return;
    }

    /* 上一个会话的残留（网页中途退出）：直接作废，不折腾射频任务 */
    if(!woink_buf_lock())
    {
        rsp = WOINK_RSP_BUSY;
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_BEGIN, &rsp, 1);
        return;
    }
    woink_free_blob();
    m_blob = (uint8_t *)heap_caps_malloc(total, MALLOC_CAP_SPIRAM);
    if(m_blob == NULL)
    {
        woink_buf_unlock();
        rsp = WOINK_RSP_NOMEM;
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_BEGIN, &rsp, 1);
        return;
    }

    m_total = total;
    m_received = 0;
    m_crc = 0xFFFFFFFFu;
    m_crc_expect = crc;
    m_last_rx_tick = xTaskGetTickCount();
    m_state = WOINK_ST_RECEIVING;
    m_progress = 0;
    m_error = WOINK_ERR_NONE;
    woink_buf_unlock();

    woink_post_snapshot();
    rsp = WOINK_RSP_OK;
    service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_BEGIN, &rsp, 1);
}

static void woink_sess_data(const uint8_t *d, uint8_t n)
{
    uint8_t rsp[5] = {WOINK_RSP_NOSESSION, 0, 0, 0, 0};
    uint8_t pct = 0;
    bool changed = false;

    /* 与射频任务（超时丢会话）串行：这里要往 blob 里写，不能和 free 撞上 */
    if(!woink_buf_lock())
    {
        rsp[0] = WOINK_RSP_BUSY;
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_DATA, rsp, 1);
        return;
    }

    /* 偏移必须是 32 位：整图刷屏数据常在 40~110KB，16 位在 64KB 处会回绕 */
    if(m_blob == NULL || m_state != WOINK_ST_RECEIVING || n < 5)
    {
        woink_buf_unlock();
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_DATA, rsp, 1);
        return;
    }

    const uint32_t off = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) |
                         ((uint32_t)d[2] << 8) | (uint32_t)d[3];
    const uint16_t len = (uint16_t)(n - 4);

    if(off != m_received || len > BLE_WOINK_CHUNK_MAX ||
       (uint64_t)off + (uint64_t)len > (uint64_t)m_total)
    {
        rsp[0] = WOINK_RSP_PARAM;
        rsp[1] = (uint8_t)(m_received >> 24);
        rsp[2] = (uint8_t)(m_received >> 16);
        rsp[3] = (uint8_t)(m_received >> 8);
        rsp[4] = (uint8_t)m_received;
        woink_buf_unlock();
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_DATA, rsp, 5);
        return;
    }

    memcpy(m_blob + off, &d[4], len);
    m_crc = woink_crc32(m_crc, &d[4], len);
    m_received = off + len;
    m_last_rx_tick = xTaskGetTickCount();

    /* 接收进度也回显给页面（每 2% 一次就够，面板刷新比 BLE 慢得多） */
    if(m_total > 0)
    {
        pct = (uint8_t)((uint64_t)m_received * 100u / m_total);
        if(pct >= (uint8_t)(m_progress + 2u))
        {
            m_progress = pct;
            changed = true;
        }
    }
    rsp[0] = WOINK_RSP_OK;
    rsp[1] = (uint8_t)(m_received >> 24);
    rsp[2] = (uint8_t)(m_received >> 16);
    rsp[3] = (uint8_t)(m_received >> 8);
    rsp[4] = (uint8_t)m_received;
    woink_buf_unlock();

    if(changed)
    {
        woink_post_snapshot();
    }
    service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_DATA, rsp, 5);
}

static void woink_sess_commit(void)
{
    uint8_t rsp = WOINK_RSP_PARAM;

    if(!woink_buf_lock())
    {
        rsp = WOINK_RSP_BUSY;
        service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_COMMIT, &rsp, 1);
        return;
    }
    if(m_blob == NULL || m_state == WOINK_ST_FLASHING)
    {
        rsp = WOINK_RSP_BUSY;
    }
    else if(m_received != m_total || m_crc_expect != (m_crc ^ 0xFFFFFFFFu))
    {
        sys_logw(WOINK_TAG, "刷图数据校验不符（got=%u/%u crc=%08X/%08X）",
                 (unsigned)m_received, (unsigned)m_total, (unsigned)(m_crc ^ 0xFFFFFFFFu),
                 (unsigned)m_crc_expect);
        rsp = WOINK_RSP_PARAM;
    }
    else
    {
        m_state = WOINK_ST_FLASHING;
        m_progress = 0;
        m_last_rx_tick = xTaskGetTickCount();
        atomic_store(&m_flash_req, true);
        rsp = WOINK_RSP_OK;
    }
    woink_buf_unlock();

    if(rsp == WOINK_RSP_OK)
    {
        woink_post_snapshot();
    }
    service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_COMMIT, &rsp, 1);
}

static void woink_sess_status(void)
{
    uint8_t out[3] = {m_state, m_progress, m_error};

    service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_STATUS, out, sizeof(out));
}

static void woink_sess_abort(void)
{
    uint8_t rsp = WOINK_RSP_OK;

    atomic_store(&m_flash_req, false);
    atomic_store(&m_discard, true);
    hal_nfc_epd_abort();
    service_ble_send_resp(BLE_FILM_TRANS_CH_WOINK_ABORT, &rsp, 1);
}

void app_woink_on_ble_cmd(uint8_t ch, const uint8_t *data, uint8_t len)
{
    switch(ch)
    {
    case BLE_FILM_TRANS_CH_WOINK_BEGIN:  woink_sess_begin(data, len); break;
    case BLE_FILM_TRANS_CH_WOINK_DATA:   woink_sess_data(data, len); break;
    case BLE_FILM_TRANS_CH_WOINK_COMMIT: woink_sess_commit(); break;
    case BLE_FILM_TRANS_CH_WOINK_STATUS: woink_sess_status(); break;
    case BLE_FILM_TRANS_CH_WOINK_ABORT:  woink_sess_abort(); break;
    default: break;
    }
}

/*********************************************************************
 * 生命周期
 */
static const char *woink_enter_block_reason(void)
{
    if(!hal_nfc_ready())
    {
        return "NFC NOT READY";
    }
    if(atomic_load(&m_running))
    {
        return NULL;   // 已在运行（切页回来）
    }

    m_state = WOINK_ST_SCAN;
    m_progress = 0;
    m_error = WOINK_ERR_NONE;
    m_snap_valid = 0;
    atomic_store(&m_exit, false);
    atomic_store(&m_flash_req, false);
    atomic_store(&m_discard, false);
    if(m_buf_lock == NULL)
    {
        m_buf_lock = xSemaphoreCreateMutex();
    }
    if(woink_buf_lock())
    {
        woink_free_blob();
        woink_buf_unlock();
    }

    m_handle = NULL;
    atomic_store(&m_running, true);
    if(xTaskCreatePinnedToCore(woink_task, "woink_nfc", WOINK_TASK_STACK, NULL, WOINK_TASK_PRIO,
                               &m_handle, WOINK_TASK_CORE) != pdPASS)
    {
        atomic_store(&m_running, false);
        m_handle = NULL;
        return "NFC TASK FAIL";
    }
    sys_logi(WOINK_TAG, "进入：开始循环检测墨水屏");
    return NULL;
}

void app_woink_leave(void)
{
    if(atomic_load(&m_running))
    {
        atomic_store(&m_exit, true);
        hal_nfc_epd_abort();
        for(uint32_t waited = 0; waited < WOINK_LEAVE_WAIT_MS && atomic_load(&m_running); waited += 20)
        {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if(atomic_load(&m_running))
        {
            /* 任务还在收尾（例如 D4 的 19s 超时里）：射频由它自己释放，
               这里不能再调 hal_nfc_epd_release 抢 SPI。 */
            sys_logw(WOINK_TAG, "射频任务未在等待窗口内退出，交给它自行收尾");
        }
    }
    else
    {
        hal_nfc_epd_release();
    }
    /* 任务还在跑时不要动缓冲：它会在退出前自己回收（否则会与 DATA 拷贝踩堆） */
    if(!atomic_load(&m_running) && woink_buf_lock())
    {
        woink_free_blob();
        woink_buf_unlock();
    }
    m_state = WOINK_ST_SCAN;
    m_progress = 0;
    m_snap_valid = 0;
}

void app_woink_stop(void)
{
    app_woink_leave();
}

/*********************************************************************
 * UI
 */
static lv_obj_t *woink_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color,
                             const char *text)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
    lv_label_set_text(l, text);
    return l;
}

/** @brief 无样式容器（1-bit 下一切都靠显式样式） */
static lv_obj_t *woink_plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);

    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    return o;
}

/** @brief 弹性空白：把后面的元素推到另一端 */
static void woink_spacer(lv_obj_t *parent)
{
    lv_obj_t *sp = woink_plain(parent);

    lv_obj_set_size(sp, 0, 1);
    lv_obj_set_flex_grow(sp, 1);
}

/** @brief 小徽标（chip / tag）：1px 描边，solid=true 时反白 */
static lv_obj_t *woink_tag(lv_obj_t *parent, const char *text, bool solid, const lv_font_t *font)
{
    lv_obj_t *box = woink_plain(parent);
    lv_obj_t *l;

    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(box, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(box, 3, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_black(), LV_PART_MAIN);
    if(solid)
    {
        lv_obj_set_style_bg_color(box, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    }

    l = woink_label(box, font, solid ? lv_color_white() : lv_color_black(), text);
    lv_obj_center(l);
    return box;
}

/** @brief 说明文字：整行宽 + 居中换行 */
static lv_obj_t *woink_note_label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = woink_label(parent, app_font_small(), lv_color_black(), text);

    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/** @brief 分段进度条：20 格，实心 = 已完成 */
static void woink_build_segments(lv_obj_t *parent, uint8_t which)
{
    lv_obj_t *row = woink_plain(parent);

    lv_obj_set_size(row, LV_PCT(100), WOINK_SEG_H);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 2, LV_PART_MAIN);

    for(int i = 0; i < WOINK_SEG_NUM; i++)
    {
        lv_obj_t *seg = woink_plain(row);

        lv_obj_set_height(seg, WOINK_SEG_H);
        lv_obj_set_flex_grow(seg, 1);
        lv_obj_set_style_border_width(seg, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(seg, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_color(seg, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(seg, LV_OPA_TRANSP, LV_PART_MAIN);
        m_seg[which][i] = seg;
    }
}

/** @brief 进度落到分段条（每格 5%，按整数百分比点亮） */
static void woink_apply_segments(uint8_t which, uint8_t percent)
{
    if(percent > 100)
    {
        percent = 100;
    }
    if(m_seg_pct[which] == percent)
    {
        return;   /* 没变就不碰控件，避免多余刷新 */
    }
    m_seg_pct[which] = percent;

    for(int i = 0; i < WOINK_SEG_NUM; i++)
    {
        const bool on = ((i + 1) * 100 / WOINK_SEG_NUM) <= (int)percent;

        lv_obj_set_style_bg_opa(m_seg[which][i], on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }
}

/** @brief 状态 chip 的短文案 */
static const char *woink_state_name(uint8_t st)
{
    switch(st)
    {
    case WOINK_ST_DETECTED:  return app_text("已检测到", "DETECTED");
    case WOINK_ST_RECEIVING: return app_text("接收中", "RECEIVING");
    case WOINK_ST_FLASHING:  return app_text("刷新中", "REFRESHING");
    case WOINK_ST_DONE:      return app_text("完成", "DONE");
    case WOINK_ST_ERROR:     return app_text("失败", "FAILED");
    default:                 return app_text("检测中", "SCANNING");
    }
}

/** @brief NFC 图标图像源：1bpp 展开成 L8（规避 I1 调色板语义），首次使用展开一次 */
static const void *woink_nfc_image(void)
{
    if(!m_nfc_ready)
    {
        const uint32_t total = WOINK_NFC_ICON_W * WOINK_NFC_ICON_H;

        for(uint32_t i = 0; i < total; i++)
        {
            const uint8_t bit = (uint8_t)((k_woink_nfc_1bpp[i >> 3] >> (7u - (i & 7u))) & 1u);

            m_nfc_l8[i] = bit ? 0x00 : 0xFF;
        }
        m_nfc_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        m_nfc_dsc.header.cf = LV_COLOR_FORMAT_L8;
        m_nfc_dsc.header.w = WOINK_NFC_ICON_W;
        m_nfc_dsc.header.h = WOINK_NFC_ICON_H;
        m_nfc_dsc.header.stride = WOINK_NFC_ICON_W;
        m_nfc_dsc.data_size = total;
        m_nfc_dsc.data = m_nfc_l8;
        m_nfc_ready = 1;
    }
    return &m_nfc_dsc;
}

/** @brief 建一个状态页：铺满内玻璃、纵向居中 */
static lv_obj_t *woink_layer(lv_obj_t *core, uint8_t st)
{
    lv_obj_t *o = woink_plain(core);

    lv_obj_set_size(o, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(o, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(o, 16, LV_PART_MAIN);
    lv_obj_set_hidden(o, st != WOINK_ST_SCAN);
    m_layer[st] = o;
    return o;
}

/** @brief 印章条：完成=实心反白；失败=描边 + 左侧 10px 实心色标 */
static void woink_stamp(lv_obj_t *parent, uint8_t st, bool solid)
{
    lv_obj_t *box = woink_plain(parent);

    lv_obj_set_size(box, LV_PCT(100), WOINK_STAMP_H);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if(solid)
    {
        lv_obj_set_style_bg_color(box, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    }
    else
    {
        lv_obj_t *mark;

        lv_obj_set_style_border_width(box, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(box, lv_color_black(), LV_PART_MAIN);

        mark = woink_plain(box);
        lv_obj_set_size(mark, 10, LV_PCT(100));
        lv_obj_set_style_bg_color(mark, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, LV_PART_MAIN);
    }

    m_title[st] = woink_label(box, app_font_title(), solid ? lv_color_white() : lv_color_black(), "");
}

static void woink_ui_apply(const woink_snap_t *s)
{
    const uint8_t st = (s->state < 6) ? s->state : WOINK_ST_SCAN;

    /* 内容没变就什么都不碰：电子纸一次整屏刷新约 1s */
    if(m_applied_valid && memcmp(&m_applied, s, sizeof(*s)) == 0)
    {
        return;
    }
    m_applied = *s;
    m_applied_valid = 1;

    if(st != m_cur_layer)
    {
        for(uint8_t i = 0; i < 6; i++)
        {
            if(m_layer[i] != NULL)
            {
                lv_obj_set_hidden(m_layer[i], i != st);
            }
        }
        m_cur_layer = st;
        m_seg_pct[0] = 0xFF;
        m_seg_pct[1] = 0xFF;

        if(m_chip_label != NULL)
        {
            const bool solid = (st == WOINK_ST_DETECTED || st == WOINK_ST_DONE);

            lv_label_set_text(m_chip_label, woink_state_name(st));
            lv_obj_set_style_text_color(m_chip_label,
                                        solid ? lv_color_white() : lv_color_black(), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(m_chip_box, solid ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        }
    }

    if(m_title[st] != NULL && strcmp(lv_label_get_text(m_title[st]), s->title) != 0)
    {
        lv_label_set_text(m_title[st], s->title);
    }
    if(m_note[st] != NULL && strcmp(lv_label_get_text(m_note[st]), s->note) != 0)
    {
        lv_label_set_text(m_note[st], s->note);
    }

    if(st == WOINK_ST_RECEIVING)
    {
        if(m_pct[0] != NULL)
        {
            lv_label_set_text_fmt(m_pct[0], "%u%%", (unsigned)s->progress);
        }
        woink_apply_segments(0, s->progress);
    }
    else if(st == WOINK_ST_FLASHING)
    {
        if(m_pct[1] != NULL)
        {
            lv_label_set_text_fmt(m_pct[1], "%u%%", (unsigned)s->progress);
        }
        woink_apply_segments(1, s->progress);
    }
}

static void woink_ui_create(lv_obj_t *root)
{
    lv_obj_t *body;
    lv_obj_t *head;
    lv_obj_t *panel;
    lv_obj_t *core;
    lv_obj_t *cap;
    lv_obj_t *lay;

    sys_logi(WOINK_TAG, "create woink page");

    app_shell_build(root, app_text("贴屏  网页传图  长按休眠",
                                   "PLACE DISPLAY  WEB SEND  HOLD SLEEP"),
                    app_text("喔Ink", "WOINK"), &m_shell);
    app_shell_request_status();

    /* 正文：440 宽，626 高（= 20px 左右边距；高度 720-30-28-36） */
    body = woink_plain(root);
    lv_obj_set_size(body, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_top(body, SHELL_BODY_TOP, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, SHELL_BODY_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(body, SHELL_BODY_PAD_X, LV_PART_MAIN);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(body, 5, LV_PART_MAIN);

    /* ---- 标题行：喔Ink [EPD] ............ HUAWEI 3.98" · 4C ---- */
    head = woink_plain(body);
    lv_obj_set_size(head, WOINK_CONTENT_W, WOINK_HEAD_H);
    lv_obj_set_style_margin_bottom(head, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 8, LV_PART_MAIN);

    woink_label(head, app_font_body(), lv_color_black(), app_text("喔Ink", "WOINK"));
    woink_tag(head, "EPD", false, &lv_font_unscii_8);
    woink_spacer(head);
    woink_label(head, app_font_small(), lv_color_black(), "HUAWEI 3.98\" · 4C");

    /* ---- 面板：按实物比例的竖屏 + 大圆角（3px 外框 + 5px 白胶圈 + 1px 内框 ----
       注意：**不要开 clip_corner**。它会把圆角裁切做成遮罩图层，按 405x64 / 389x56 的
       ARGB8888 去申请（约 103KB / 87KB）内部 RAM，本板申请不到，随后每个绘制任务都失败，
       整页画不出来。内容都离四角很远，圆角只用 border-radius 画外观就够。 */
    panel = woink_plain(body);
    lv_obj_set_size(panel, WOINK_PANEL_W, WOINK_PANEL_H);
    lv_obj_set_style_bg_color(panel, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 3, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_radius(panel, WOINK_PANEL_R, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, WOINK_PANEL_PAD, LV_PART_MAIN);

    core = woink_plain(panel);
    lv_obj_set_size(core, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(core, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(core, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(core, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_radius(core, WOINK_CORE_R, LV_PART_MAIN);

    /* ① 检测中：NFC 图标（96×96，1:1）+ 主文案 + 说明 + 英文小字 */
    lay = woink_layer(core, WOINK_ST_SCAN);
    {
        lv_obj_t *img = lv_image_create(lay);

        lv_image_set_src(img, woink_nfc_image());
    }
    m_title[WOINK_ST_SCAN] = woink_label(lay, app_font_title(), lv_color_black(), "");
    m_note[WOINK_ST_SCAN] = woink_note_label(lay, "");
    woink_label(lay, &lv_font_unscii_8, lv_color_black(), "SCANNING / FIELD ON 10S");

    /* ② 已检测到：反白标签 + 主文案 + 说明 + 规格 chips */
    lay = woink_layer(core, WOINK_ST_DETECTED);
    woink_tag(lay, app_text("已检测到", "DETECTED"), true, app_font_small());
    m_title[WOINK_ST_DETECTED] = woink_label(lay, app_font_title(), lv_color_black(), "");
    m_note[WOINK_ST_DETECTED] = woink_note_label(lay, "");
    {
        lv_obj_t *row = woink_plain(lay);

        lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 6, LV_PART_MAIN);
        woink_tag(row, "552 × 768", false, app_font_small());
        woink_tag(row, app_text("四色", "4 COLORS"), false, app_font_small());
        woink_tag(row, app_text("无源", "PASSIVE"), false, app_font_small());
    }

    /* ③ 接收中 / ④ 刷新中：大号百分比 + 20 段进度条 + 主文案 + 说明 */
    for(uint8_t i = 0; i < 2; i++)
    {
        const uint8_t st = (i == 0) ? WOINK_ST_RECEIVING : WOINK_ST_FLASHING;

        lay = woink_layer(core, st);
        m_pct[i] = woink_label(lay, app_font_hero(), lv_color_black(), "0%");
        woink_build_segments(lay, i);
        m_title[st] = woink_label(lay, app_font_title(), lv_color_black(), "");
        m_note[st] = woink_note_label(lay, "");
    }

    /* ⑤ 完成：实心黑印章条 + 规格 chips + 说明 */
    lay = woink_layer(core, WOINK_ST_DONE);
    woink_stamp(lay, WOINK_ST_DONE, true);
    {
        lv_obj_t *row = woink_plain(lay);

        lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 6, LV_PART_MAIN);
        woink_tag(row, "552 × 768", false, app_font_small());
        woink_tag(row, app_text("黑 / 白 / 黄 / 红", "BLK / WHT / YEL / RED"), false, app_font_small());
    }
    m_note[WOINK_ST_DONE] = woink_note_label(lay, "");
    woink_label(lay, &lv_font_unscii_8, lv_color_black(), "REFRESH DONE");

    /* ⑥ 失败：描边印章条 + 左侧色标 + 说明 */
    lay = woink_layer(core, WOINK_ST_ERROR);
    woink_stamp(lay, WOINK_ST_ERROR, false);
    m_note[WOINK_ST_ERROR] = woink_note_label(lay, "");
    woink_label(lay, &lv_font_unscii_8, lv_color_black(), "ERR / NO RESPONSE");

    /* ---- 说明行：左=屏幕规格，右=状态 chip ---- */
    cap = woink_plain(body);
    lv_obj_set_size(cap, WOINK_CONTENT_W, WOINK_CAPTION_H);
    lv_obj_set_flex_flow(cap, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    woink_label(cap, app_font_small(), lv_color_black(),
                app_text("华为 3.98\" · 无源四色 · 552×768",
                         "HUAWEI 3.98\" / 4-COLOR / 552x768"));
    woink_spacer(cap);

    m_chip_box = woink_plain(cap);
    lv_obj_set_size(m_chip_box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(m_chip_box, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(m_chip_box, 3, LV_PART_MAIN);
    lv_obj_set_style_border_width(m_chip_box, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(m_chip_box, lv_color_black(), LV_PART_MAIN);
    m_chip_label = woink_label(m_chip_box, app_font_small(), lv_color_black(),
                               woink_state_name(WOINK_ST_SCAN));
    lv_obj_center(m_chip_label);

    app_shell_start_tick(&m_shell, NULL);

    /* 页面重建后立刻要一帧当前状态（快照可能是在页面存在之前生成的） */
    m_applied_valid = 0;
    (void)app_manager_post_ui_msg(APP_UI_REQ_WOINK_SYNC, NULL, 0);
}

static void woink_ui_destroy(void)
{
    sys_logi(WOINK_TAG, "destroy woink page");

    app_shell_release(&m_shell);
    memset(m_layer, 0, sizeof(m_layer));
    memset(m_title, 0, sizeof(m_title));
    memset(m_note, 0, sizeof(m_note));
    memset(m_pct, 0, sizeof(m_pct));
    memset(m_seg, 0, sizeof(m_seg));
    m_seg_pct[0] = 0xFF;
    m_seg_pct[1] = 0xFF;
    m_chip_box = NULL;
    m_chip_label = NULL;
    m_cur_layer = 0xFF;
    m_applied_valid = 0;
    /* m_nfc_l8 / m_nfc_dsc 是静态缓冲：展开一次即可复用，不再释放 */
}

static void woink_ui_on_msg(uint32_t cmd, const void *data, uint8_t len)
{
    if(cmd == APP_UI_MSG_WOINK_SNAP && data != NULL && len >= sizeof(woink_snap_t))
    {
        woink_snap_t s;

        memcpy(&s, data, sizeof(s));
        woink_ui_apply(&s);
        return;
    }
    (void)app_shell_handle_msg(&m_shell, cmd, data, len);
}

static void woink_on_event(const app_event_t *e)
{
    app_shell_on_event(e);

    if(e->type == APP_EVT_UI_MSG && e->cmd == APP_UI_REQ_WOINK_SYNC)
    {
        m_snap_valid = 0;      // 页面是新建的：强制下发一次当前状态
        woink_post_snapshot();
        return;
    }
}

/*********************************************************************
 * GLOBAL VARIABLES
 */
static const app_ui_ops_t g_woink_ui_ops = {
    .create  = woink_ui_create,
    .destroy = woink_ui_destroy,
    .on_msg  = woink_ui_on_msg,
    .on_key  = NULL,
};

/**
 * @brief 返回键：传输/刷屏中按一下 = 取消本次会话，回到"等待贴屏"；其余状态不消费
 *
 * 取消只重置状态机与射频，缓冲由 BEGIN/leave 一侧回收（与 0x74 同一套路径）。
 */
static bool woink_on_back(void)
{
    if(m_state != WOINK_ST_RECEIVING && m_state != WOINK_ST_FLASHING)
    {
        return false;   // 空闲态：让返回键照常退回主菜单
    }

    atomic_store(&m_flash_req, false);
    atomic_store(&m_discard, true);
    hal_nfc_epd_abort();
    m_error = WOINK_ERR_NONE;
    sys_logw(WOINK_TAG, "按键取消：退出传输/刷屏，回到等待贴屏");
    woink_post_snapshot();
    return true;
}

const app_entry_t g_app_woink_entry = {
    .id = APP_ID_WOINK,
    .name = "woink",
    .data_dir = NULL,
    .keys = APP_KEY_NONE,
    .tick_ms = 0,
    .events = NULL,
    .enter_block_reason = woink_enter_block_reason,
    .layer = APP_LAYER_UI,
    .ui_ops = &g_woink_ui_ops,
    .on_event = woink_on_event,
    .on_back = woink_on_back,
};

#endif /* SYS_NFC_ENABLE */
