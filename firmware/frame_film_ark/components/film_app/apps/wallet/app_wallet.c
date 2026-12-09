/**
 * 卡包 app（仅 n16r8）：模拟 / 读卡复制 / 封面 / BLE 管理
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_heap_caps.h"

#include "sys_cfg.h"
#include "sys_log.h"

#include "hal_nfc.h"
#include "service_ble.h"
#include "service_param.h"

#include "ui_core.h"
#include "ui_conf.h"
#include "ui_ops.h"
#include "ui_fonts.h"

#include "app_shell.h"
#include "app_typography.h"
#include "app_language.h"
#include "app_manager.h"
#include "app_wallet.h"
#include "app_wallet_store.h"
#include "wallet_ndef.h"
#include "wallet_ntag_writer.h"

#if (SYS_NFC_ENABLE == 1)

#define WALLET_TAG                  "app_wallet"

#define WALLET_MODE_EMU             0
#define WALLET_MODE_COPY            1

#define WALLET_SCAN_SCANNING        0
#define WALLET_SCAN_DONE            1
#define WALLET_SCAN_FAIL            2
#define WALLET_SCAN_UNSUPPORTED     3
#define WALLET_SCAN_WRITE_CONFIRM   4
#define WALLET_SCAN_WRITING         5
#define WALLET_SCAN_WRITE_OK        6
#define WALLET_SCAN_WRITE_FAIL      7

#define WALLET_CMD_NEXT             1
#define WALLET_CMD_PREV             2
#define WALLET_CMD_ACTION           3
#define WALLET_CMD_SYNC             4
#define WALLET_CMD_WRITE_MODE       5
#define WALLET_CMD_ARM_TAG_WRITE    6

#define WALLET_TAG_WRITE_CHANGED    0x80
#define WALLET_TAG_WRITE_NO_TAG     0x81

#define WST_OK          0
#define WST_BUSY        1
#define WST_PARAM       2
#define WST_NOSD        3
#define WST_NOTFOUND    4
#define WST_NOMEM       5
#define WST_SAVE        6
#define WST_EMU_FAIL    7
#define WST_NO_NDEF     8
#define WST_BAD_NDEF    9

#define WALLET_CONTENT_NDEF_BACKUP 4
#define WALLET_CONTENT_NDEF_EDIT   5
#define WST_NO_SESSION  10
#define WST_NO_SPACE    11

#define WALLET_NDEF_CHUNK 176

#define APP_UI_REQ_WALLET_CMD       0x21
#define APP_UI_MSG_WALLET_SNAP      0x22
#define APP_UI_MSG_WALLET_COVER     0x23
#define APP_UI_MSG_WALLET_STATUS    0x24

#define WALLET_UI_MAX_ROWS          8
#define WALLET_UI_ROW_H             38
#define WALLET_COVER_PIXELS         (WALLET_COVER_W * WALLET_COVER_H)

typedef struct {
    uint8_t mode;
    uint8_t scan;
    uint8_t count;
    uint8_t current;
    uint8_t kind;
    uint8_t uid_len;
    uint8_t uid[10];
    uint8_t has_cover;
    uint8_t card_id;
    bool can_set_write_mode;
    uint8_t write_mode;
    char name[24];
    char type[16];
    char status[40];
    uint8_t copy_kind;
    uint8_t copy_format;
    uint8_t copy_uid_len;
    uint8_t copy_uid[10];
    uint16_t copy_mem_len;
    uint16_t write_ndef_len;
    bool can_write_tag;
    uint8_t tag_write_result;
    uint8_t ndef_result;
    uint8_t ndef_preview_kind;
    char ndef_preview[38];
} wallet_snapshot_t;

_Static_assert(sizeof(wallet_snapshot_t) <= UI_CMD_DATA_MAX, "wallet snapshot exceeds the UI queue payload");

typedef struct {
    lv_image_dsc_t dsc;
    uint8_t pixels[WALLET_COVER_PIXELS];
} wallet_cover_t;

typedef enum {
    WSCAN_OK = 0,
    WSCAN_TIMEOUT,
    WSCAN_UNSUPPORTED,
    WSCAN_CANCELLED,
    WSCAN_ERROR,
} wallet_scan_status_t;

static uint8_t m_mode = WALLET_MODE_EMU;
static uint8_t m_scan_state = WALLET_SCAN_FAIL;
static uint8_t m_tag_write_result;

typedef struct {
    uint8_t uid[7];
    uint8_t kind;
    uint16_t ndef_len;
    char source_name[24];
    uint8_t ndef[];
} wallet_tag_write_t;

/* app_task owns the confirmation until the RF task takes the job. */
static wallet_tag_write_t *m_tag_write;

static atomic_bool m_scan_cancel;
static atomic_bool m_emu_resync;    // 读卡期间离开了卡包：等 reader_end 完成后再恢复模拟
static _Atomic(wallet_card_t *) m_scan_result = NULL;
static atomic_bool m_scan_running;
/* Single reader job. Its result remains available until app_task takes it. */
static atomic_int m_reader_task_result = -1;

static app_shell_t m_shell;
static wallet_snapshot_t m_snap;    /* ui_task snapshot */
static bool m_snapshot_pending;    /* Retry the latest snapshot when the UI queue is full. */
static uint8_t m_command_status;   /* last wallet setting/selection result, app_task */
static wallet_cover_t *m_cover = NULL;

static lv_obj_t *m_emu_page;
static lv_obj_t *m_copy_page;
static lv_obj_t *m_cover_img;
static lv_obj_t *m_default_panel;
static lv_obj_t *m_default_type;
static lv_obj_t *m_idx_label;
static lv_obj_t *m_name_label;
static lv_obj_t *m_type_label;
static lv_obj_t *m_count_label;
static lv_obj_t *m_hint_label;
static lv_obj_t *m_status_label;
static char m_status_text[72];
static lv_obj_t *m_row_obj[WALLET_UI_MAX_ROWS];
static lv_obj_t *m_row_idx[WALLET_UI_MAX_ROWS];
static lv_obj_t *m_row_name[WALLET_UI_MAX_ROWS];
static lv_obj_t *m_row_type[WALLET_UI_MAX_ROWS];
static lv_obj_t *m_copy_title;
static lv_obj_t *m_copy_sub;
static lv_obj_t *m_copy_action;
static lv_obj_t *m_copy_meta[4];
static lv_obj_t *m_copy_cta;
static lv_obj_t *m_copy_cta_label;

/* BLE 会话 */
typedef struct {
    bool active;
    bool cover;
    uint8_t card_id;
    uint8_t kind;
    uint8_t content_mode;
    uint8_t uid_len;
    uint8_t sak;
    uint8_t atqa[2];
    uint8_t uid[10];
    uint8_t name_len;
    char name[24];
    uint16_t total;
    uint16_t received;
    uint32_t crc_expected;
    uint32_t crc;
    uint8_t *buf;
    TickType_t last_tick;
} wallet_ble_sess_t;

static wallet_ble_sess_t m_sess;

/* NFC 总开关：持久化在 service_param 的 app8 槽位（默认开）。
   不放进 ServiceParam_Def_t —— 改结构体布局会触发整体重置。 */
#define WALLET_CFG_VER              (1)
typedef struct {
    uint8_t nfc_enable;
} wallet_cfg_t;
static wallet_cfg_t m_cfg;
static uint8_t m_cfg_loaded = 0;
static int m_emu_id = -1;
static hal_nfc_write_mode_t m_emu_write_mode;
static bool m_store_dirty;          /* 已从 RF 捕获，但还没成功写入 SD */
static bool m_selection_pending;    /* 按键切卡已生效，待保存当前卡位置 */
static bool m_save_failed;
static bool m_sleep_prepared;
static TickType_t m_dirty_since;
static TickType_t m_last_write;
static TickType_t m_last_save_attempt;

static int wallet_index_for_id(uint8_t id)
{
    for(int i = 0; i < wallet_store_count(); ++i)
        if(wallet_store_get(i)->id == id) return i;
    return -1;
}

/**************************** helpers ****************************/
static void wallet_cfg_load(void)
{
    if(m_cfg_loaded) return;
    m_cfg_loaded = 1;
    m_cfg.nfc_enable = 1;
    if(service_param_app_load(SERVICE_PARAM_APP_ID_NFC_CFG, &m_cfg,
                              (uint16_t)sizeof(m_cfg), WALLET_CFG_VER) != 0 || m_cfg.nfc_enable > 1)
    {
        m_cfg.nfc_enable = 1;   // 无数据/损坏：默认开启，保持升级前"进卡包即模拟"的行为
    }
}

uint8_t app_wallet_nfc_enabled(void)
{
    wallet_cfg_load();
    return m_cfg.nfc_enable;
}

/* app_task owns the wallet image and SD. The RF task only owns its working copy. */
static void wallet_schedule_save(void)
{
    m_last_write = xTaskGetTickCount();
    if(!m_store_dirty && !m_selection_pending) m_dirty_since = m_last_write;
}

static bool wallet_capture(bool freeze)
{
    if(m_emu_id < 0 || m_emu_write_mode != HAL_NFC_WRITE_PERSISTENT) return true;
    wallet_card_t *c = wallet_store_get(wallet_index_for_id((uint8_t)m_emu_id));
    bool changed = false;
    if(!c || hal_nfc_ntag_capture(c->mem, c->mem_len, freeze, &changed) != ESP_OK)
    {
        sys_logw(WALLET_TAG, "cannot capture active NTAG %d", m_emu_id);
        return false;
    }
    if(changed)
    {
        wallet_schedule_save();
        m_store_dirty = true;
    }
    return true;
}

static void wallet_save_completed(void)
{
    m_store_dirty = false;
    m_selection_pending = false;
    m_save_failed = false;
}

static bool wallet_flush(void)
{
    if(!m_store_dirty && !m_selection_pending) return true;
    m_last_save_attempt = xTaskGetTickCount();
    if(wallet_store_save() != 0)
    {
        if(!m_save_failed) sys_logw(WALLET_TAG, "wallet save pending on SD");
        m_save_failed = true;
        return false;
    }
    wallet_save_completed();
    return true;
}

static bool wallet_end_emu(void)
{
    if(!wallet_capture(true)) return false;
    if(m_emu_id >= 0)
    {
        if(hal_nfc_emu_stop() != ESP_OK) return false;
        m_emu_id = -1;
    }
    return true;
}

static bool wallet_stop_emu(void)
{
    return wallet_end_emu() && wallet_flush();
}

static uint8_t wallet_backup_temporary(const wallet_card_t *card, uint8_t **image)
{
    *image = NULL;
    if(!card || card->id != m_emu_id || m_emu_write_mode != HAL_NFC_WRITE_TEMPORARY) return WST_OK;
    uint8_t *backup = malloc(card->mem_len);
    if(!backup) return WST_NOMEM;
    memcpy(backup, card->mem, card->mem_len);
    if(hal_nfc_ntag_capture(backup, card->mem_len, true, NULL) != ESP_OK)
    {
        free(backup);
        return WST_BUSY;
    }
    *image = backup;
    return WST_OK;
}

static uint32_t crc32_begin(void) { return 0xFFFFFFFFu; }

static uint32_t crc32_feed(uint32_t c, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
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

static uint32_t crc32_end(uint32_t c) { return c ^ 0xFFFFFFFFu; }

static uint16_t get16be(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t get32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static const char *wallet_type_name(uint8_t kind, uint8_t format)
{
    switch(kind)
    {
    case HAL_NFC_KIND_M1_UID:  return "M1 / UID";
    case HAL_NFC_KIND_NTAG213: return "NTAG213";
    case HAL_NFC_KIND_NTAG215: return "NTAG215";
    case HAL_NFC_KIND_NTAG216: return "NTAG216";
    case HAL_NFC_KIND_M1_1K:   return format == HAL_NFC_DATA_M1_BLOCKS ? "M1 1K" : "M1 / UID";
    case HAL_NFC_KIND_M1_2K:   return format == HAL_NFC_DATA_M1_BLOCKS ? "M1 2K" : "M1 / UID";
    case HAL_NFC_KIND_M1_4K:   return format == HAL_NFC_DATA_M1_BLOCKS ? "M1 4K" : "M1 / UID";
    default:                   return "CARD";
    }
}

static void wallet_free_card(wallet_card_t *c)
{
    if(c == NULL) return;
    if(c->mem != NULL) heap_caps_free(c->mem);
    heap_caps_free(c);
}

static void wallet_card_to_hal(const wallet_card_t *c, hal_nfc_card_t *h)
{
    memset(h, 0, sizeof(*h));
    h->kind = (hal_nfc_kind_t)c->kind;
    h->data_format = (hal_nfc_data_format_t)c->data_format;
    h->atqa[0] = c->atqa[0];
    h->atqa[1] = c->atqa[1];
    h->sak = c->sak;
    h->uid_len = c->uid_len;
    memcpy(h->uid, c->uid, sizeof(h->uid));
    h->mem = c->mem;
    h->mem_len = c->mem_len;
    h->write_mode = wallet_card_write_mode(c);
}

static void wallet_start_emu(int idx, const uint8_t *session_image)
{
    wallet_card_t *c = wallet_store_get(idx);
    if(c == NULL)
    {
        wallet_stop_emu();
        return;
    }
    /* 已在模拟同一张卡：不重启，避免切 app / 刷快照时把射频打断 */
    if(c->id == m_emu_id && hal_nfc_emu_running())
    {
        return;
    }
    if(m_emu_id >= 0 && !wallet_stop_emu()) return;
    hal_nfc_card_t h;
    wallet_card_to_hal(c, &h);
    if(session_image) h.mem = session_image;
    if(m_sleep_prepared) h.write_mode = HAL_NFC_WRITE_READ_ONLY;
    esp_err_t err = hal_nfc_emu_start(&h);
    m_emu_id = (err == ESP_OK) ? c->id : -1;
    m_emu_write_mode = h.write_mode;
    if(err != ESP_OK)
    {
        sys_logw(WALLET_TAG, "emu start failed: %s", esp_err_to_name(err));
    }
    else
    {
        sys_logi(WALLET_TAG, "emu start idx=%d kind=%u uid_len=%u", idx,
                 (unsigned)c->kind, (unsigned)c->uid_len);
    }
}


static bool wallet_mode_allows_emu(void)
{
    return m_mode == WALLET_MODE_EMU || m_scan_state == WALLET_SCAN_WRITE_OK ||
           m_scan_state == WALLET_SCAN_WRITE_FAIL;
}

static bool wallet_can_start_emu(void)
{
    return app_wallet_nfc_enabled() && hal_nfc_ready() &&
           !atomic_load(&m_scan_running) && wallet_mode_allows_emu();
}

void app_wallet_emu_sync(void)
{
    /* 读卡任务占用射频时不能启模拟：emu_start 会先 reader_end 把读卡场关掉，
       扫描会静默失败。等任务收尾后由 m_emu_resync 恢复。 */
    if(atomic_load(&m_scan_running))
    {
        atomic_store(&m_emu_resync, true);
        return;
    }
    if(!wallet_mode_allows_emu()) return;
    if(!app_wallet_nfc_enabled() || !hal_nfc_ready())
    {
        wallet_stop_emu();
        return;
    }
    if(!wallet_store_loaded())
    {
        (void)wallet_store_load();
    }
    if(wallet_store_count() <= 0)
    {
        wallet_stop_emu();
        return;
    }
    int cur = wallet_store_current();
    if(cur < 0 || cur >= wallet_store_count())
    {
        cur = 0;
    }
    wallet_start_emu(cur, NULL);
}

uint8_t app_wallet_emu_active(void)
{
    return (m_emu_id >= 0 && hal_nfc_emu_running()) ? 1 : 0;
}

void app_wallet_set_nfc_enabled(uint8_t enable)
{
    wallet_cfg_load();
    enable = enable ? 1 : 0;
    if(m_cfg.nfc_enable == enable)
    {
        app_wallet_emu_sync();
        return;
    }
    m_cfg.nfc_enable = enable;
    if(!enable && m_scan_state == WALLET_SCAN_WRITING)
    {
        atomic_store(&m_scan_cancel, true);
        m_scan_state = WALLET_SCAN_WRITE_FAIL;
        m_tag_write_result = WALLET_NTAG_WRITE_CANCELLED;
    }
    (void)service_param_app_save(SERVICE_PARAM_APP_ID_NFC_CFG, &m_cfg,
                                 (uint16_t)sizeof(m_cfg), WALLET_CFG_VER);
    app_wallet_emu_sync();
    sys_logi(WALLET_TAG, "nfc %s", enable ? "on" : "off");
}

static const uint8_t *wallet_card_ndef_area(const wallet_card_t *card, size_t *len)
{
    if(card->data_format != HAL_NFC_DATA_NTAG_PAGES || !card->mem || card->mem_len < 16) return NULL;
    const uint8_t *cc = card->mem + 12;
    size_t declared = (size_t)cc[2] * 8;
    if(cc[0] != 0xE1 || (cc[1] >> 4) != 1 || (cc[3] >> 4) != 0 ||
       !declared || declared > wallet_ndef_area_size(card->kind) || 16 + declared > card->mem_len)
        return NULL;
    *len = declared;
    return card->mem + 16;
}

static void wallet_preview_ndef(wallet_snapshot_t *snap, const wallet_card_t *card)
{
    size_t area_len = 0;
    const uint8_t *area = wallet_card_ndef_area(card, &area_len);
    const uint8_t *message;
    size_t message_len;
    snap->ndef_result = wallet_ndef_find(area, area_len, &message, &message_len);
    if(snap->ndef_result == WALLET_NDEF_OK)
    {
        snap->ndef_preview_kind = wallet_ndef_preview(message, message_len, snap->ndef_preview,
                                                     sizeof(snap->ndef_preview));
    }
}

static bool wallet_saved_ndef(const wallet_card_t *card, const uint8_t **message, size_t *len)
{
    if(!card) return false;
    size_t area_len = 0;
    const uint8_t *area = wallet_card_ndef_area(card, &area_len);
    return wallet_ndef_find(area, area_len, message, len) == WALLET_NDEF_OK;
}

static void wallet_build_snapshot(wallet_snapshot_t *snap)
{
    memset(snap, 0, sizeof(*snap));
    snap->mode = m_mode;
    snap->scan = m_scan_state;
    snap->tag_write_result = m_tag_write_result;
    snap->count = (uint8_t)wallet_store_count();
    snap->current = (uint8_t)(snap->count ? wallet_store_current() : 0);

    wallet_card_t *c = wallet_store_get(wallet_store_current());
    if(c != NULL)
    {
        snap->kind = c->kind;
        snap->card_id = c->id;
        snap->can_set_write_mode = wallet_card_supports_write_mode(c);
        snap->write_mode = wallet_card_write_mode(c);
        snap->uid_len = c->uid_len;
        memcpy(snap->uid, c->uid, sizeof(snap->uid));
        snap->has_cover = (c->flags & WALLET_FLAG_COVER) ? 1 : 0;
        snprintf(snap->name, sizeof(snap->name), "%s", c->name);
        snprintf(snap->type, sizeof(snap->type), "%s",
                 wallet_type_name(c->kind, c->data_format));
        if(m_mode == WALLET_MODE_EMU && snap->can_set_write_mode && !m_store_dirty)
            wallet_preview_ndef(snap, c);
    }

    if(m_mode == WALLET_MODE_COPY &&
       (m_scan_state == WALLET_SCAN_DONE || m_scan_state == WALLET_SCAN_WRITE_CONFIRM))
    {
        const wallet_card_t *p = atomic_load(&m_scan_result);
        if(p != NULL)
        {
            snap->copy_kind = p->kind;
            snap->copy_format = p->data_format;
            snap->copy_uid_len = p->uid_len;
            memcpy(snap->copy_uid, p->uid, sizeof(snap->copy_uid));
            snap->copy_mem_len = p->mem_len;
            if(p->data_format == HAL_NFC_DATA_NTAG_PAGES)
            {
                wallet_preview_ndef(snap, p);
                const uint8_t *message;
                size_t len;
                snap->can_write_tag = p->uid_len == 7 && snap->ndef_result == WALLET_NDEF_EMPTY &&
                                     p->mem[15] == 0 && wallet_saved_ndef(c, &message, &len);
            }
        }
    }
    if(m_tag_write && m_scan_state == WALLET_SCAN_WRITE_CONFIRM)
    {
        snap->write_ndef_len = m_tag_write->ndef_len;
        memcpy(snap->name, m_tag_write->source_name, sizeof(snap->name));
    }

    if(m_save_failed || m_command_status == WST_SAVE)
    {
        snprintf(snap->status, sizeof(snap->status), "%s", app_text("SD 保存失败", "SD SAVE FAILED"));
    }
    else if(m_command_status == WST_EMU_FAIL)
    {
        snprintf(snap->status, sizeof(snap->status), "%s", app_text("模拟启动失败", "EMULATION FAILED"));
    }
    else if(!hal_nfc_ready())
    {
        snprintf(snap->status, sizeof(snap->status), "%s", app_text("NFC 硬件未就绪", "NFC NOT READY"));
    }
    else if(!app_wallet_nfc_enabled())
    {
        snprintf(snap->status, sizeof(snap->status), "%s", app_text("NFC 已关闭", "NFC OFF"));
    }
    else if(m_mode == WALLET_MODE_COPY)
    {
        switch(m_scan_state)
        {
        case WALLET_SCAN_SCANNING: snprintf(snap->status, sizeof(snap->status), "%s",
                                           app_text("正在读卡…", "READING...")); break;
        case WALLET_SCAN_DONE:     snprintf(snap->status, sizeof(snap->status), "%s",
                                           app_text("读取成功", "READ OK")); break;
        case WALLET_SCAN_UNSUPPORTED: snprintf(snap->status, sizeof(snap->status), "%s",
                                              app_text("暂不支持", "UNSUPPORTED CARD")); break;
        default:                   snprintf(snap->status, sizeof(snap->status), "%s",
                                           app_text("读取失败", "READ FAILED")); break;
        }
    }
    else if(snap->ndef_preview_kind == WALLET_NDEF_PREVIEW_OTHER)
    {
        snprintf(snap->status, sizeof(snap->status), "%s",
                 c ? app_text("模拟中 · 等待读卡器", "EMULATING / TAP READER")
                   : app_text("未选择卡片", "NO CARD SELECTED"));
    }
}

static wallet_cover_t *wallet_load_cover(int idx)
{
    uint8_t *payload = NULL;
    uint32_t crc = 0;
    if(wallet_store_cover_load(idx, &payload, &crc) != 0)
    {
        return NULL;
    }

    wallet_cover_t *c = (wallet_cover_t *)heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
    if(c == NULL) c = (wallet_cover_t *)malloc(sizeof(*c));
    if(c == NULL)
    {
        heap_caps_free(payload);
        return NULL;
    }

    memset(c, 0, sizeof(*c));
    for(int i = 0; i < WALLET_COVER_PIXELS; i++)
    {
        uint8_t bit = (payload[i >> 3] >> (7 - (i & 7))) & 1;
        c->pixels[i] = bit ? 0x00 : 0xFF;
    }
    heap_caps_free(payload);

    c->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    c->dsc.header.cf = LV_COLOR_FORMAT_L8;
    c->dsc.header.w = WALLET_COVER_W;
    c->dsc.header.h = WALLET_COVER_H;
    c->dsc.header.stride = WALLET_COVER_W;
    c->dsc.data_size = WALLET_COVER_PIXELS;
    c->dsc.data = c->pixels;
    return c;
}

static void wallet_post_snapshot(void)
{
    wallet_snapshot_t snap;
    wallet_build_snapshot(&snap);
    m_snapshot_pending = ui_core_post(APP_UI_MSG_WALLET_SNAP, &snap, sizeof(snap)) != 0;
    if(m_snapshot_pending) return;

    if(snap.has_cover)
    {
        wallet_cover_t *c = wallet_load_cover(wallet_store_current());
        if(ui_core_post(APP_UI_MSG_WALLET_COVER, &c, sizeof(c)) != 0 && c != NULL)
        {
            heap_caps_free(c);
        }
    }
}

static void wallet_post_emu_status(void)
{
    wallet_snapshot_t snap;
    wallet_build_snapshot(&snap);
    if(ui_core_post(APP_UI_MSG_WALLET_STATUS, &snap, sizeof(snap)) != 0)
        m_snapshot_pending = true;
}

static void wallet_cancel_scan(void)
{
    atomic_store(&m_scan_cancel, true);
}

static void wallet_take_pending(void)
{
    wallet_card_t *p = atomic_exchange(&m_scan_result, NULL);
    if(p != NULL) wallet_free_card(p);
    free(m_tag_write);
    m_tag_write = NULL;
}

/**************************** 读卡任务 ****************************/
static int wallet_ntag_pages(uint8_t version)
{
    switch(version)
    {
    case 0x0F: return 45;
    case 0x11: return 135;
    case 0x13: return 231;
    default:   return 0;
    }
}

/* 读 M1 时依次尝试的密钥（公版常见默认密钥，不做爆破；每个再按 Key A/B 各试一次）。
   命中后会把该密钥回填进扇区 trailer，镜像保留实际生效的密钥。 */
static const uint8_t k_m1_keys[][6] = {
    {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
    {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5},
    {0xD3, 0xF7, 0xD3, 0xF7, 0xD3, 0xF7},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x01, 0x02, 0x03, 0x04, 0x05, 0x06},
    {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5},
    {0x4D, 0x3A, 0x99, 0xC3, 0x51, 0xDD},
    {0x1A, 0x98, 0x2C, 0x7E, 0x45, 0x9A},
    {0x5C, 0x8F, 0xF9, 0x99, 0x0D, 0xA2},
};
#define M1_KEY_COUNT ((uint8_t)(sizeof(k_m1_keys) / sizeof(k_m1_keys[0])))

static wallet_card_t *wallet_read_ntag(const hal_nfc_card_t *id, wallet_scan_status_t *status,
                                      bool full_image);

static wallet_card_t *wallet_read_card(hal_nfc_card_t *id, wallet_scan_status_t *status)
{
    *status = WSCAN_UNSUPPORTED;

    if(id->sak & 0x20)
    {
        return NULL;
    }

    if(id->sak == 0x08 || id->sak == 0x18 || id->sak == 0x38 ||
       id->sak == 0x88 || id->sak == 0x98)
    {
        /* 先尝试用候选密钥整卡导出；没有命中再退回只存 UID（原来的行为）。 */
        uint16_t blocks = (id->sak == 0x08 || id->sak == 0x88) ? 64 :
                          (id->sak == 0x18) ? 128 : 256;
        uint8_t kind = (blocks == 64) ? HAL_NFC_KIND_M1_1K :
                       (blocks == 128) ? HAL_NFC_KIND_M1_2K : HAL_NFC_KIND_M1_4K;
        uint8_t *mem = (uint8_t *)heap_caps_malloc((size_t)blocks * 16u, MALLOC_CAP_SPIRAM);
        if(mem == NULL) mem = (uint8_t *)malloc((size_t)blocks * 16u);
        if(mem != NULL)
        {
            uint16_t read = 0;
            uint8_t sectors = 0;
            esp_err_t err = hal_nfc_m1_read(id, mem, blocks, (const uint8_t *)k_m1_keys,
                                            M1_KEY_COUNT, true, &read, &sectors);
            if(err == ESP_OK && read > 0)
            {
                wallet_card_t *c = (wallet_card_t *)heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
                if(c == NULL) c = (wallet_card_t *)malloc(sizeof(*c));
                if(c == NULL)
                {
                    heap_caps_free(mem);
                    *status = WSCAN_ERROR;
                    return NULL;
                }
                memset(c, 0, sizeof(*c));
                c->kind = kind;
                c->data_format = HAL_NFC_DATA_M1_BLOCKS;
                c->data_ver = WALLET_DATA_VER;
                c->uid_len = id->uid_len;
                c->sak = id->sak;
                c->atqa[0] = id->atqa[0];
                c->atqa[1] = id->atqa[1];
                memcpy(c->uid, id->uid, sizeof(c->uid));
                c->mem = mem;
                c->mem_len = (uint16_t)(blocks * 16u);
                c->name_len = 0;
                *status = WSCAN_OK;
                sys_logi(WALLET_TAG, "m1 dump: %u blocks (%u bytes), %u sectors",
                         (unsigned)read, (unsigned)(read * 16u), (unsigned)sectors);
                return c;
            }
            sys_logw(WALLET_TAG, "m1 dump failed (%s, %u blocks read), fallback to UID",
                     esp_err_to_name(err), (unsigned)read);
            heap_caps_free(mem);
        }

        wallet_card_t *c = (wallet_card_t *)heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
        if(c == NULL) c = (wallet_card_t *)malloc(sizeof(*c));
        if(c == NULL) { *status = WSCAN_ERROR; return NULL; }
        memset(c, 0, sizeof(*c));
        c->kind = HAL_NFC_KIND_M1_UID;
        c->data_format = HAL_NFC_DATA_NONE;
        c->uid_len = id->uid_len;
        c->sak = id->sak;
        c->atqa[0] = id->atqa[0];
        c->atqa[1] = id->atqa[1];
        memcpy(c->uid, id->uid, sizeof(c->uid));
        c->name_len = 0;
        *status = WSCAN_OK;
        return c;
    }

    return wallet_read_ntag(id, status, true);
}

static wallet_card_t *wallet_read_ntag(const hal_nfc_card_t *id, wallet_scan_status_t *status,
                                      bool full_image)
{
    *status = WSCAN_UNSUPPORTED;
    if(id->sak != 0x00) return NULL;

    uint8_t tx[2] = {0x60, 0x00};
    uint8_t rx[16] = {0};
    uint16_t rx_len = sizeof(rx);
    if(hal_nfc_reader_transceive(tx, 1, rx, &rx_len, 50) != ESP_OK || rx_len < 8 || rx[2] != 0x04)
    {
        return NULL;
    }

    uint8_t version = rx[6];
    int pages = wallet_ntag_pages(version);
    if(pages == 0)
    {
        return NULL;
    }
    if(!full_image)
    {
        /* Check AUTH0 before reading the user area. READ may wrap to page 0
           at a protection boundary, which is not a usable tag image. */
        pages -= 3;
        tx[0] = 0x30;
        tx[1] = (uint8_t)(pages - 4);
        rx_len = sizeof(rx);
        if(hal_nfc_reader_transceive(tx, sizeof(tx), rx, &rx_len, 50) != ESP_OK ||
           rx_len != sizeof(rx) || rx[15] <= pages + 2)
            return NULL;
    }

    uint16_t mem_len = (uint16_t)(pages * 4);
    uint8_t *mem = (uint8_t *)heap_caps_malloc(mem_len, MALLOC_CAP_SPIRAM);
    if(mem == NULL) mem = (uint8_t *)malloc(mem_len);
    if(mem == NULL) { *status = WSCAN_ERROR; return NULL; }

    for(int page = 0; page < pages; )
    {
        int start = page;
        if(start + 3 > pages - 1) start = pages - 4;
        tx[0] = 0x30;
        tx[1] = (uint8_t)start;
        rx_len = 16;
        if(hal_nfc_reader_transceive(tx, 2, rx, &rx_len, 50) != ESP_OK || rx_len < 16)
        {
            heap_caps_free(mem);
            return NULL;
        }
        int copy_pages = pages - start;
        if(copy_pages > 4) copy_pages = 4;
        memcpy(&mem[start * 4], rx, (size_t)copy_pages * 4);
        page = start + 4;
    }

    /* 页 0/2/3 基本校验（7 字节 UID：BCC0 = 0x88 ^ UID0..2，BCC1 = UID3..6） */
    uint8_t bcc0 = (uint8_t)(0x88 ^ mem[0] ^ mem[1] ^ mem[2]);
    uint8_t bcc1 = (uint8_t)(mem[4] ^ mem[5] ^ mem[6] ^ mem[7]);
    if(mem[3] != bcc0 || mem[8] != bcc1 || mem[12] != 0xE1)
    {
        heap_caps_free(mem);
        return NULL;
    }

    wallet_card_t *c = (wallet_card_t *)heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
    if(c == NULL) c = (wallet_card_t *)malloc(sizeof(*c));
    if(c == NULL)
    {
        heap_caps_free(mem);
        *status = WSCAN_ERROR;
        return NULL;
    }
    memset(c, 0, sizeof(*c));
    c->kind = version == 0x0F ? HAL_NFC_KIND_NTAG213 :
              version == 0x11 ? HAL_NFC_KIND_NTAG215 : HAL_NFC_KIND_NTAG216;
    c->data_format = HAL_NFC_DATA_NTAG_PAGES;
    c->data_ver = WALLET_DATA_VER;
    c->uid_len = 7;
    c->sak = 0;
    c->atqa[0] = 0x44;
    c->atqa[1] = 0x00;
    memcpy(c->uid, mem, 3);
    memcpy(&c->uid[3], &mem[4], 4);
    c->mem_len = mem_len;
    c->mem = mem;
    c->name_len = 0;
    *status = WSCAN_OK;
    return c;
}

static void wallet_scan_task(void *arg)
{
    (void)arg;
    wallet_scan_status_t status = WSCAN_TIMEOUT;
    wallet_card_t *result = NULL;

    TickType_t start = xTaskGetTickCount();
    while(!atomic_load(&m_scan_cancel) &&
          (xTaskGetTickCount() - start) < pdMS_TO_TICKS(HAL_NFC_SCAN_TIMEOUT_MS))
    {
        hal_nfc_card_t id;
        esp_err_t err = hal_nfc_reader_poll(&id, 250);
        if(err == ESP_OK)
        {
            result = wallet_read_card(&id, &status);
            (void)hal_nfc_reader_halt();
            break;
        }
        if(err != ESP_ERR_NOT_FOUND)
        {
            status = WSCAN_ERROR;
            break;
        }
    }

    if(atomic_load(&m_scan_cancel)) status = WSCAN_CANCELLED;
    (void)hal_nfc_reader_end();
    sys_logi(WALLET_TAG, "scan end status=%u", (unsigned)status);

    if(!atomic_load(&m_scan_cancel))
    {
        atomic_store(&m_scan_result, result);
        atomic_store(&m_reader_task_result, status);
    }
    else if(result != NULL)
    {
        wallet_free_card(result);
    }

    atomic_store(&m_scan_running, false);
    vTaskDelete(NULL);
}

static void wallet_start_read(void)
{
    if(!app_wallet_nfc_enabled() || atomic_load(&m_scan_running)) return;
    wallet_take_pending();
    if(!wallet_stop_emu())
    {
        app_wallet_emu_sync();
        wallet_post_snapshot();
        return;
    }

    m_mode = WALLET_MODE_COPY;
    m_scan_state = WALLET_SCAN_SCANNING;
    atomic_store(&m_reader_task_result, -1);
    atomic_store(&m_scan_cancel, false);

    esp_err_t err = hal_nfc_reader_begin();
    if(err != ESP_OK)
    {
        sys_logw(WALLET_TAG, "reader begin failed: %s", esp_err_to_name(err));
        m_scan_state = WALLET_SCAN_FAIL;
        wallet_post_snapshot();
        return;
    }

    atomic_store(&m_scan_running, true);
    if(xTaskCreatePinnedToCore(wallet_scan_task, "wallet_scan", 4096, NULL, 4, NULL, 1) != pdPASS)
    {
        atomic_store(&m_scan_running, false);
        (void)hal_nfc_reader_end();
        m_scan_state = WALLET_SCAN_FAIL;
        sys_logw(WALLET_TAG, "scan task create failed");
    }
    else
    {
        sys_logi(WALLET_TAG, "reader begin ok");
    }
    wallet_post_snapshot();
}

static void wallet_back_to_emu(void)
{
    wallet_cancel_scan();
    wallet_take_pending();
    m_mode = WALLET_MODE_EMU;
    app_wallet_emu_sync();
}

static void wallet_tag_write_finished(uint8_t result)
{
    m_tag_write_result = result;
    m_scan_state = result == WALLET_NTAG_WRITE_OK ? WALLET_SCAN_WRITE_OK : WALLET_SCAN_WRITE_FAIL;
    app_wallet_emu_sync();
    wallet_post_snapshot();
}

static void wallet_arm_tag_write(void)
{
    if(m_scan_state != WALLET_SCAN_DONE || !app_wallet_nfc_enabled() || atomic_load(&m_scan_running)) return;
    const wallet_card_t *src = wallet_store_get(wallet_store_current());
    const wallet_card_t *tag = atomic_load(&m_scan_result);
    if(!tag || tag->uid_len != 7 || tag->data_format != HAL_NFC_DATA_NTAG_PAGES) return;
    const uint8_t *message;
    size_t len;
    if(!wallet_saved_ndef(src, &message, &len)) return;

    wallet_ntag_write_result_t status = wallet_ntag_check_blank(tag, message, len);
    if(status != WALLET_NTAG_WRITE_OK)
    {
        wallet_take_pending();
        wallet_tag_write_finished(status);
        return;
    }
    m_tag_write = malloc(sizeof(*m_tag_write) + len);
    if(!m_tag_write)
    {
        wallet_take_pending();
        wallet_tag_write_finished(WALLET_NTAG_WRITE_IO_ERROR);
        return;
    }
    memcpy(m_tag_write->uid, tag->uid, sizeof(m_tag_write->uid));
    m_tag_write->kind = tag->kind;
    m_tag_write->ndef_len = (uint16_t)len;
    memcpy(m_tag_write->ndef, message, len);
    memcpy(m_tag_write->source_name, src->name, sizeof(m_tag_write->source_name));
    m_scan_state = WALLET_SCAN_WRITE_CONFIRM;
    wallet_post_snapshot();
}

static void wallet_tag_write_task(void *arg)
{
    wallet_tag_write_t *job = arg;
    uint8_t result = WALLET_TAG_WRITE_NO_TAG;
    TickType_t started = xTaskGetTickCount();
    while(!atomic_load(&m_scan_cancel) && xTaskGetTickCount() - started < pdMS_TO_TICKS(5000))
    {
        hal_nfc_card_t id;
        esp_err_t err = hal_nfc_reader_poll(&id, 250);
        if(err == ESP_ERR_NOT_FOUND) continue;
        if(err != ESP_OK)
        {
            result = WALLET_NTAG_WRITE_IO_ERROR;
            break;
        }
        if(id.sak != 0 || id.uid_len != sizeof(job->uid) || memcmp(id.uid, job->uid, sizeof(job->uid)))
        {
            result = WALLET_TAG_WRITE_CHANGED;
            break;
        }
        wallet_scan_status_t read_status;
        wallet_card_t *target = wallet_read_ntag(&id, &read_status, false);
        if(!target) result = WALLET_NTAG_WRITE_IO_ERROR;
        else if(target->kind != job->kind || memcmp(target->uid, job->uid, sizeof(job->uid)))
            result = WALLET_TAG_WRITE_CHANGED;
        else result = wallet_ntag_write_blank(target, job->ndef, job->ndef_len, &m_scan_cancel);
        wallet_free_card(target);
        break;
    }
    (void)hal_nfc_reader_end();
    free(job);

    if(!atomic_load(&m_scan_cancel)) atomic_store(&m_reader_task_result, result);
    atomic_store(&m_scan_running, false);
    vTaskDelete(NULL);
}

static void wallet_start_tag_write(void)
{
    if(!m_tag_write || atomic_load(&m_scan_running) || !app_wallet_nfc_enabled()) return;
    wallet_tag_write_t *job = m_tag_write;
    m_tag_write = NULL;
    wallet_take_pending();
    if(hal_nfc_reader_begin() != ESP_OK)
    {
        free(job);
        wallet_tag_write_finished(WALLET_NTAG_WRITE_IO_ERROR);
        return;
    }
    m_scan_state = WALLET_SCAN_WRITING;
    atomic_store(&m_reader_task_result, -1);
    atomic_store(&m_scan_cancel, false);
    atomic_store(&m_scan_running, true);
    if(xTaskCreatePinnedToCore(wallet_tag_write_task, "wallet_write", 4096, job, 4, NULL, 1) != pdPASS)
    {
        atomic_store(&m_scan_running, false);
        (void)hal_nfc_reader_end();
        free(job);
        wallet_tag_write_finished(WALLET_NTAG_WRITE_IO_ERROR);
        return;
    }
    wallet_post_snapshot();
}

/**************************** app 接口 ****************************/
static const char *wallet_enter_block_reason(void)
{
    if(!hal_nfc_ready())
    {
        return "NFC NOT READY";
    }

    if(m_emu_id < 0 && !m_store_dirty) (void)wallet_store_load();
    m_mode = WALLET_MODE_EMU;
    m_scan_state = WALLET_SCAN_FAIL;
    wallet_take_pending();

    /* 常驻模拟：开关开且有卡就以当前选中的卡模拟（无卡/关闭则停） */
    app_wallet_emu_sync();
    return NULL;
}

static void wallet_on_scan_done(uint8_t status)
{
    wallet_card_t *p = atomic_exchange(&m_scan_result, NULL);
    if(status == WSCAN_OK && p != NULL)
    {
        atomic_store(&m_scan_result, p);
        m_scan_state = WALLET_SCAN_DONE;
    }
    else
    {
        if(p != NULL) wallet_free_card(p);
        m_scan_state = (status == WSCAN_UNSUPPORTED) ? WALLET_SCAN_UNSUPPORTED : WALLET_SCAN_FAIL;
    }
    wallet_post_snapshot();
}

static void wallet_commit_pending(void)
{
    wallet_card_t *p = atomic_exchange(&m_scan_result, NULL);
    if(p == NULL) return;

    int idx = -1;
    if(wallet_stop_emu() && wallet_store_upsert(p, &idx) == 0 && idx >= 0)
    {
        wallet_store_select(idx);
        m_store_dirty = true;
        m_command_status = wallet_flush() ? WST_OK : WST_SAVE;
    }
    else m_command_status = WST_SAVE;
    wallet_free_card(p);
    m_mode = WALLET_MODE_EMU;
    app_wallet_emu_sync();
    wallet_post_snapshot();
}

static uint8_t wallet_select(int idx, bool save_now)
{
    int previous = wallet_store_current();
    bool expect_emu = wallet_can_start_emu();
    if(idx == previous)
    {
        if(save_now && !wallet_flush()) return WST_SAVE;
        app_wallet_emu_sync();
        return expect_emu && !app_wallet_emu_active() ? WST_EMU_FAIL : WST_OK;
    }
    TickType_t started = xTaskGetTickCount();
    uint8_t *session_image;
    uint8_t status = wallet_backup_temporary(wallet_store_get(previous), &session_image);
    if(status != WST_OK) return status;

    status = WST_SAVE;
    bool selection_saved = false;
    if(wallet_end_emu() && (!m_store_dirty || wallet_flush()))
    {
        wallet_store_select(idx);
        if(save_now)
        {
            bool was_pending = m_selection_pending;
            m_selection_pending = true;
            selection_saved = wallet_flush();
            if(!selection_saved)
            {
                m_selection_pending = was_pending;
                m_save_failed = was_pending;
            }
        }
        if(!save_now || selection_saved)
        {
            app_wallet_emu_sync();
            status = expect_emu && !app_wallet_emu_active() ? WST_EMU_FAIL : WST_OK;
        }
    }

    if(status != WST_OK)
    {
        wallet_store_select(previous);
        if(session_image && expect_emu) wallet_start_emu(previous, session_image);
        else app_wallet_emu_sync();
        if(selection_saved)
        {
            /* Revert the saved card index. The normal save loop handles SD retries. */
            wallet_schedule_save();
            m_selection_pending = true;
            (void)wallet_flush();
        }
    }
    else if(!save_now)
    {
        wallet_schedule_save();
        m_selection_pending = true;
        if(app_wallet_emu_active())
        {
            sys_logi(WALLET_TAG, "key switch ready idx=%d ticks=%u", idx,
                     (unsigned)(xTaskGetTickCount() - started));
        }
    }
    free(session_image);
    return status;
}

static uint8_t wallet_set_write_mode(int idx, uint8_t mode)
{
    wallet_card_t *c = wallet_store_get(idx);
    if(!c) return WST_NOTFOUND;
    if(!wallet_card_supports_write_mode(c) || mode > HAL_NFC_WRITE_PERSISTENT) return WST_PARAM;
    bool active = c->id == m_emu_id;
    if(wallet_card_write_mode(c) != mode)
    {
        uint8_t *session_image;
        uint8_t status = wallet_backup_temporary(c, &session_image);
        if(status != WST_OK) return status;

        if((active && !wallet_stop_emu()) || wallet_store_set_write_mode(idx, mode) != 0)
        {
            if(session_image && wallet_can_start_emu()) wallet_start_emu(idx, session_image);
            else if(active) app_wallet_emu_sync();
            free(session_image);
            return WST_SAVE;
        }
        free(session_image);
    }
    if(idx == wallet_store_current() && app_wallet_nfc_enabled() && m_mode == WALLET_MODE_EMU)
    {
        app_wallet_emu_sync();
        if(!atomic_load(&m_scan_running) && !app_wallet_emu_active()) return WST_EMU_FAIL;
    }
    return WST_OK;
}

static void wallet_next_prev(int delta)
{
    int n = wallet_store_count();
    if(n <= 0) return;
    m_command_status = wallet_select((wallet_store_current() + delta + n) % n, false);
    wallet_post_snapshot();
}

void app_wallet_tick(void)
{
    if(m_sleep_prepared) return;
    if(m_snapshot_pending && app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
    if(!atomic_load(&m_scan_running))
    {
        if(atomic_exchange(&m_emu_resync, false)) app_wallet_emu_sync();
        int result = atomic_exchange(&m_reader_task_result, -1);
        if(result >= 0)
        {
            if(m_mode != WALLET_MODE_COPY || atomic_load(&m_scan_cancel))
                wallet_take_pending();
            else if(m_scan_state == WALLET_SCAN_SCANNING)
                wallet_on_scan_done((uint8_t)result);
            else if(m_scan_state == WALLET_SCAN_WRITING)
                wallet_tag_write_finished((uint8_t)result);
        }
    }
    if(!wallet_capture(false) || (!m_store_dirty && !m_selection_pending)) return;
    TickType_t now = xTaskGetTickCount();
    if(m_save_failed && now - m_last_save_attempt < pdMS_TO_TICKS(1000)) return;
    if(now - m_last_write < pdMS_TO_TICKS(300) && now - m_dirty_since < pdMS_TO_TICKS(2000)) return;
    bool previous_failure = m_save_failed;
    bool content_changed = m_store_dirty;
    bool saved = wallet_flush();
    if(app_manager_get_current() != APP_ID_WALLET) return;
    if(m_mode == WALLET_MODE_EMU)
    {
        if(previous_failure != m_save_failed || (saved && content_changed)) wallet_post_emu_status();
    }
    else if(previous_failure != m_save_failed) wallet_post_snapshot();
}

static void wallet_on_event(const app_event_t *e)
{
    /* 状态栏（电量/WiFi/蓝牙/时间）与提示行复用 app_shell 的采集/回投逻辑 */
    app_shell_on_event(e);

    if(e->type == APP_EVT_UI_MSG && e->cmd == APP_UI_REQ_WALLET_CMD && e->len >= 1)
    {
        switch(e->payload[0])
        {
        case WALLET_CMD_NEXT: if(m_mode == WALLET_MODE_EMU) wallet_next_prev(1); break;
        case WALLET_CMD_PREV: if(m_mode == WALLET_MODE_EMU) wallet_next_prev(-1); break;
        case WALLET_CMD_SYNC: wallet_post_snapshot(); break;
        case WALLET_CMD_WRITE_MODE:
        {
            int idx = wallet_store_current();
            wallet_card_t *c = wallet_store_get(idx);
            if(m_mode == WALLET_MODE_EMU && e->len == 2 && c && c->id == e->payload[1] && wallet_card_supports_write_mode(c))
                m_command_status = wallet_set_write_mode(idx, (wallet_card_write_mode(c) + 1) % 3);
            wallet_post_snapshot();
            break;
        }
        case WALLET_CMD_ACTION:
            if(m_mode != WALLET_MODE_COPY) break;
            if(m_scan_state == WALLET_SCAN_WRITE_CONFIRM)
            {
                wallet_start_tag_write();
            }
            else if(m_scan_state == WALLET_SCAN_WRITING || m_scan_state == WALLET_SCAN_WRITE_OK ||
                    m_scan_state == WALLET_SCAN_SCANNING)
            {
                wallet_back_to_emu();
                wallet_post_snapshot();
            }
            else if(m_scan_state == WALLET_SCAN_DONE)
            {
                wallet_commit_pending();
            }
            else
            {
                wallet_start_read();
            }
            break;
        case WALLET_CMD_ARM_TAG_WRITE:
            if(m_mode == WALLET_MODE_COPY) wallet_arm_tag_write();
            break;
        default: break;
        }
    }
}

static bool wallet_on_double(void)
{
    if(m_mode != WALLET_MODE_EMU) return false;
    if(!app_wallet_nfc_enabled()) return false;   // NFC 关闭时双击交回框架（退回主菜单）
    wallet_start_read();
    return true;
}

static bool wallet_on_back(void)
{
    if(m_mode != WALLET_MODE_COPY) return false;
    if(m_scan_state == WALLET_SCAN_WRITE_CONFIRM)
    {
        free(m_tag_write);
        m_tag_write = NULL;
        m_scan_state = WALLET_SCAN_DONE;
        wallet_post_snapshot();
        return true;
    }
    if(m_scan_state == WALLET_SCAN_DONE && app_wallet_nfc_enabled())
    {
        /* 已读到卡但暂不复制：丢弃这次结果，回到读卡页继续读下一张 */
        wallet_take_pending();
        wallet_start_read();
        return true;
    }
    wallet_back_to_emu();
    wallet_post_snapshot();
    return true;
}

void app_wallet_leave(void)
{
    wallet_cancel_scan();
    wallet_take_pending();
    m_mode = WALLET_MODE_EMU;
    if(atomic_load(&m_scan_running))
    {
        /* 读卡任务还在跑：先别动射频，等它 reader_end 完成后自行恢复模拟 */
        atomic_store(&m_emu_resync, true);
        return;
    }
    app_wallet_emu_sync();   // 离开卡包不停模拟：开关开且有卡就继续模拟当前卡
}

bool app_wallet_sleep_prepare(void)
{
    if(m_sleep_prepared) return true;
    wallet_cancel_scan();
    if(atomic_load(&m_scan_running)) return false;
    wallet_take_pending();
    atomic_store(&m_emu_resync, false);
    /* A failed selection save may restore the previous card after waking. Keep
       waiting only when the old card still has persistent NFC data to save. */
    if(!wallet_end_emu() || (!wallet_flush() && m_store_dirty))
    {
        app_wallet_emu_sync();
        return false;
    }
    m_mode = WALLET_MODE_EMU;
    m_sleep_prepared = true;
    /* A late reader can still wake Ark, but cannot dirty the just-saved image. */
    app_wallet_emu_sync();
    return true;
}

void app_wallet_deactivate(void)
{
    wallet_cancel_scan();
    wallet_take_pending();
    atomic_store(&m_emu_resync, false);
    wallet_stop_emu();
    m_mode = WALLET_MODE_EMU;
}

/**************************** UI ****************************/
static lv_obj_t *wallet_label(lv_obj_t *parent, const lv_font_t *font,
                              lv_color_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
    lv_label_set_text(l, text);
    return l;
}

static lv_obj_t *wallet_black_box(lv_obj_t *parent, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    return o;
}

static void wallet_show_copy_content(void)
{
    char summary[72];
    const char *content;
    if(m_snap.copy_format == HAL_NFC_DATA_NONE) content = app_text("内容   仅卡号", "DATA   UID ONLY");
    else if(m_snap.copy_format != HAL_NFC_DATA_NTAG_PAGES) content = app_text("内容   已读镜像", "DATA   IMAGE READ");
    else if(m_snap.ndef_result == WALLET_NDEF_EMPTY) content = app_text("未写入 NDEF", "NO NDEF CONTENT");
    else if(m_snap.ndef_result != WALLET_NDEF_OK) content = app_text("无法预览 NDEF", "NDEF PREVIEW UNAVAILABLE");
    else if(m_snap.ndef_preview_kind == WALLET_NDEF_PREVIEW_TEXT)
    {
        const char *text = m_snap.ndef_preview[0] ? m_snap.ndef_preview : app_text("空文本", "EMPTY TEXT");
        snprintf(summary, sizeof(summary), app_text("文本   %s", "TEXT   %s"), text);
        content = summary;
    }
    else if(m_snap.ndef_preview_kind == WALLET_NDEF_PREVIEW_URI)
    {
        snprintf(summary, sizeof(summary), app_text("网址   %s", "URL   %s"), m_snap.ndef_preview);
        content = summary;
    }
    else content = app_text("含 NDEF 记录", "NDEF PRESENT");
    lv_label_set_text(m_copy_meta[3], content);
}

static void wallet_show_emu_status(void)
{
    char text[sizeof(m_status_text)];
    const lv_font_t *font = app_font_small();
    const char *label = m_snap.status;
    if(!label[0] && m_snap.ndef_preview_kind != WALLET_NDEF_PREVIEW_OTHER)
    {
        font = &ui_font_wallet_name;
        const char *prefix = m_snap.ndef_preview_kind == WALLET_NDEF_PREVIEW_URI
                           ? app_text("存档网址", "SAVED URL") : app_text("存档文本", "SAVED TEXT");
        const char *value = m_snap.ndef_preview[0] ? m_snap.ndef_preview : app_text("空文本", "EMPTY TEXT");
        snprintf(text, sizeof(text), "%s   %s", prefix, value);
        label = text;
    }
    /* LVGL may shorten its own text buffer in LV_LABEL_LONG_DOT mode. */
    if(strcmp(m_status_text, label) == 0 &&
       lv_obj_get_style_text_font(m_status_label, LV_PART_MAIN) == font) return;
    snprintf(m_status_text, sizeof(m_status_text), "%s", label);
    lv_obj_set_style_text_font(m_status_label, font, LV_PART_MAIN);
    lv_label_set_text(m_status_label, label);
}

static const char *wallet_write_failure(uint8_t result)
{
    switch(result)
    {
    case WALLET_TAG_WRITE_CHANGED: return app_text("目标标签已换", "TARGET CHANGED");
    case WALLET_TAG_WRITE_NO_TAG: return app_text("未检测到标签", "TAG NOT DETECTED");
    case WALLET_NTAG_WRITE_READ_ONLY: return app_text("标签不可写", "TAG IS READ ONLY");
    case WALLET_NTAG_WRITE_OCCUPIED: return app_text("标签已有数据", "TAG IS NOT EMPTY");
    case WALLET_NTAG_WRITE_NO_SPACE: return app_text("标签容量不足", "TAG IS TOO SMALL");
    case WALLET_NTAG_WRITE_UNSUPPORTED: return app_text("标签布局暂不支持", "UNSUPPORTED TAG LAYOUT");
    case WALLET_NTAG_WRITE_CANCELLED: return app_text("写入已取消", "WRITE CANCELLED");
    default: return app_text("请重新贴卡检查内容", "TAP TAG AGAIN TO CHECK CONTENT");
    }
}

static void wallet_show_tag_write(void)
{
    bool confirm = m_snap.scan == WALLET_SCAN_WRITE_CONFIRM;
    const char *title;
    const char *sub;
    const char *hint;
    switch(m_snap.scan)
    {
    case WALLET_SCAN_WRITE_CONFIRM:
        title = app_text("写入空白标签", "WRITE TO BLANK TAG");
        sub = app_text("保持同一张标签贴近设备", "KEEP THE SAME TAG ON THE DEVICE");
        hint = app_text("确认写入  返回取消", "ENTER WRITE  BACK CANCEL");
        break;
    case WALLET_SCAN_WRITING:
        title = app_text("正在写入标签", "WRITING TAG");
        sub = app_text("请保持标签贴近设备", "KEEP TAG ON THE DEVICE");
        hint = app_text("返回取消", "BACK CANCEL");
        break;
    case WALLET_SCAN_WRITE_OK:
        title = app_text("写入成功", "WRITE COMPLETE");
        sub = app_text("已回读核对内容", "CONTENT READ BACK AND VERIFIED");
        hint = app_text("确认返回卡包", "ENTER RETURN TO WALLET");
        break;
    default:
        title = app_text("写入未完成", "WRITE NOT COMPLETE");
        sub = wallet_write_failure(m_snap.tag_write_result);
        hint = app_text("确认重新读卡  返回卡包", "ENTER SCAN AGAIN  BACK WALLET");
        break;
    }

    lv_label_set_text(m_copy_title, title);
    lv_label_set_text(m_copy_sub, sub);
    lv_obj_set_hidden(m_copy_action, true);
    lv_obj_set_hidden(m_copy_cta, !confirm);
    app_shell_set_text(&m_shell, hint, app_text("卡包", "WALLET"));
    for(int i = 0; i < 4; ++i) lv_label_set_text(m_copy_meta[i], "");
    if(confirm)
    {
        lv_label_set_text_fmt(m_copy_meta[0], app_text("目标   %s · %02X%02X", "TAG   %s / %02X%02X"),
                              wallet_type_name(m_snap.copy_kind, m_snap.copy_format),
                              m_snap.copy_uid[5], m_snap.copy_uid[6]);
        lv_label_set_text_fmt(m_copy_meta[2], app_text("NDEF   %u 字节", "NDEF   %u BYTES"),
                              (unsigned)m_snap.write_ndef_len);
        lv_label_set_text_fmt(m_copy_meta[3], app_text("来源   %s", "SOURCE   %s"), m_snap.name);
        lv_label_set_text(m_copy_cta_label, app_text("确认写入     ENTER", "WRITE TAG  ENTER"));
    }
}

static void wallet_ui_apply_snapshot(void)
{
    if(m_snap.mode == WALLET_MODE_EMU)
    {
        lv_obj_set_hidden(m_emu_page, false);
        lv_obj_set_hidden(m_copy_page, true);

        if(m_snap.count > 0)
        {
            lv_label_set_text_fmt(m_idx_label, "%02u", (unsigned)(m_snap.current + 1));
            lv_label_set_text(m_name_label, m_snap.name);
            lv_label_set_text(m_type_label, m_snap.type);
            lv_label_set_text_fmt(m_count_label, app_text("%u 张卡片", "%u CARDS"), (unsigned)m_snap.count);

            /* 卡片多于可视行数时，让列表窗口跟随当前选中卡滚动，
               而不是永远从第 1 张开始显示。 */
            int first = 0;
            if((int)m_snap.count > WALLET_UI_MAX_ROWS)
            {
                first = (int)m_snap.current - WALLET_UI_MAX_ROWS / 2;
                if(first < 0) first = 0;
                const int last_first = (int)m_snap.count - WALLET_UI_MAX_ROWS;
                if(first > last_first) first = last_first;
            }

            for(int i = 0; i < WALLET_UI_MAX_ROWS; i++)
            {
                int idx = first + i;
                if(idx >= m_snap.count)
                {
                    lv_obj_set_hidden(m_row_obj[i], true);
                    continue;
                }
                lv_obj_set_hidden(m_row_obj[i], false);
                wallet_card_t *c = wallet_store_get(idx);
                if(c == NULL) continue;
                lv_label_set_text_fmt(m_row_idx[i], "%02u", (unsigned)(idx + 1));
                lv_label_set_text(m_row_name[i], c->name);
                lv_label_set_text(m_row_type[i], wallet_type_name(c->kind, c->data_format));
                if(idx == m_snap.current)
                {
                    lv_obj_set_style_bg_color(m_row_obj[i], lv_color_black(), LV_PART_MAIN);
                    lv_obj_set_style_bg_opa(m_row_obj[i], LV_OPA_COVER, LV_PART_MAIN);
                    lv_obj_set_style_text_color(m_row_idx[i], lv_color_white(), LV_PART_MAIN);
                    lv_obj_set_style_text_color(m_row_name[i], lv_color_white(), LV_PART_MAIN);
                    lv_obj_set_style_text_color(m_row_type[i], lv_color_white(), LV_PART_MAIN);
                }
                else
                {
                    lv_obj_set_style_bg_opa(m_row_obj[i], LV_OPA_TRANSP, LV_PART_MAIN);
                    lv_obj_set_style_text_color(m_row_idx[i], lv_color_black(), LV_PART_MAIN);
                    lv_obj_set_style_text_color(m_row_name[i], lv_color_black(), LV_PART_MAIN);
                    lv_obj_set_style_text_color(m_row_type[i], lv_color_black(), LV_PART_MAIN);
                }
            }
            if(m_snap.has_cover)
            {
                lv_obj_set_hidden(m_default_panel, true);
            }
            else
            {
                lv_obj_set_hidden(m_cover_img, true);
                lv_obj_set_hidden(m_default_panel, false);
                lv_label_set_text(m_default_type, m_snap.type);
            }
        }
        else
        {
            lv_obj_set_hidden(m_cover_img, true);
            lv_obj_set_hidden(m_default_panel, false);
            lv_label_set_text(m_default_type, app_text("无卡片", "NO CARD"));
            lv_label_set_text(m_idx_label, "--");
            lv_label_set_text(m_name_label, app_text("卡包", "WALLET"));
            lv_label_set_text(m_type_label, "");
            lv_label_set_text(m_count_label, app_text("0 张卡片", "0 CARDS"));
            for(int i = 0; i < WALLET_UI_MAX_ROWS; i++)
            {
                lv_obj_set_hidden(m_row_obj[i], true);
            }
        }
        wallet_show_emu_status();
        if(m_snap.can_set_write_mode)
        {
            const char *mode = app_text("只读", "READ ONLY");
            if(m_snap.write_mode == HAL_NFC_WRITE_TEMPORARY) mode = app_text("临时可写", "TEMPORARY WRITE");
            if(m_snap.write_mode == HAL_NFC_WRITE_PERSISTENT) mode = app_text("持久可写", "PERSISTENT WRITE");
            lv_label_set_text_fmt(m_hint_label, app_text("%s · 短按确认切换", "%s - ENTER TO CHANGE"), mode);
        }
        else lv_label_set_text(m_hint_label, app_text("双击确认键 · 进入读卡", "DOUBLE ENTER - READ"));
        app_shell_set_text(&m_shell,
                           app_text("上下切卡  双击读卡  返回退出  长按休眠",
                                    "UP/DOWN CARD  DOUBLE READ  BACK EXIT  HOLD SLEEP"),
                           app_text("卡包", "WALLET"));
        return;
    }

    /* COPY */
    lv_obj_set_hidden(m_emu_page, true);
    lv_obj_set_hidden(m_copy_page, false);
    if(m_snap.scan >= WALLET_SCAN_WRITE_CONFIRM)
    {
        wallet_show_tag_write();
        return;
    }
    const char *hint = app_text("单击取消  返回退出  长按休眠",
                                "ENTER CANCEL  BACK EXIT  HOLD SLEEP");
    if(m_snap.scan == WALLET_SCAN_DONE)
    {
        hint = m_snap.can_write_tag ? app_text("下键写卡  确认复制  返回重读",
                                               "DOWN WRITE TAG  ENTER COPY  BACK RESCAN") :
               app_text("单击复制  返回继续读卡  长按休眠", "ENTER COPY  BACK READ AGAIN  HOLD SLEEP");
    }
    else if(m_snap.scan == WALLET_SCAN_FAIL || m_snap.scan == WALLET_SCAN_UNSUPPORTED)
    {
        hint = app_text("单击重试  返回退出  长按休眠",
                        "ENTER RETRY  BACK EXIT  HOLD SLEEP");
    }
    app_shell_set_text(&m_shell, hint, app_text("卡包 读卡", "WALLET COPY"));

    const char *title = app_text("正在读卡…", "READING...");
    const char *sub = app_text("将卡片贴在设备 NFC 区域", "PLACE CARD ON NFC AREA");
    const char *action = app_text("单击取消", "ENTER CANCEL");
    if(m_snap.scan == WALLET_SCAN_DONE)
    {
        title = app_text("读取成功", "READ OK");
        sub = app_text("按确认键复制到卡包", "PRESS ENTER TO COPY");
        action = app_text("复制卡", "COPY CARD");
    }
    else if(m_snap.scan == WALLET_SCAN_UNSUPPORTED)
    {
        title = app_text("暂不支持", "UNSUPPORTED");
        sub = app_text("ISO14443-4 / 加密卡", "ISO14443-4 / SECURE CARD");
        action = app_text("单击重试", "ENTER RETRY");
    }
    else if(m_snap.scan == WALLET_SCAN_FAIL)
    {
        title = app_text("读取失败", "READ FAILED");
        sub = app_text("超时 / 无卡片", "TIMEOUT / NO CARD");
        action = app_text("单击重试", "ENTER RETRY");
    }
    lv_label_set_text(m_copy_title, title);
    lv_label_set_text(m_copy_sub, sub);
    lv_label_set_text(m_copy_action, action);

    if(m_snap.scan == WALLET_SCAN_DONE)
    {
        lv_label_set_text_fmt(m_copy_meta[0], app_text("类型   %s", "TYPE   %s"),
                              wallet_type_name(m_snap.copy_kind, m_snap.copy_format));
        char uid[64] = {0};
        for(int i = 0; i < m_snap.copy_uid_len; i++)
        {
            char t[4];
            snprintf(t, sizeof(t), "%02X ", m_snap.copy_uid[i]);
            strncat(uid, t, sizeof(uid) - strlen(uid) - 1);
        }
        lv_label_set_text_fmt(m_copy_meta[1], app_text("UID    %s", "UID    %s"), uid);
        lv_label_set_text_fmt(m_copy_meta[2], app_text("容量   %u 字节", "SIZE   %u BYTES"),
                              (unsigned)m_snap.copy_mem_len);
        wallet_show_copy_content();
        lv_label_set_text(m_copy_cta_label, app_text("复制卡         ENTER", "COPY CARD  ENTER"));
        lv_obj_set_hidden(m_copy_cta, false);
        lv_obj_set_hidden(m_copy_action, true);
    }
    else
    {
        lv_obj_set_hidden(m_copy_cta, true);
        lv_obj_set_hidden(m_copy_action, false);
        for(int i = 0; i < 4; i++) lv_label_set_text(m_copy_meta[i], "");
    }
}

static void wallet_ui_clear_cover(void)
{
    if(m_cover_img != NULL) lv_image_set_src(m_cover_img, NULL);
    if(m_cover != NULL)
    {
#if LV_CACHE_DEF_SIZE > 0
        lv_image_cache_drop(&m_cover->dsc);
#endif
        heap_caps_free(m_cover);
        m_cover = NULL;
    }
    if(m_cover_img != NULL) lv_obj_set_hidden(m_cover_img, true);
}

static void wallet_ui_on_msg(uint32_t cmd, const void *data, uint8_t len)
{
    if(cmd == APP_UI_MSG_WALLET_SNAP && data != NULL && len >= sizeof(wallet_snapshot_t))
    {
        memcpy(&m_snap, data, sizeof(m_snap));
        if(!m_snap.has_cover) wallet_ui_clear_cover();
        wallet_ui_apply_snapshot();
        return;
    }
    if(cmd == APP_UI_MSG_WALLET_STATUS && data != NULL && len == sizeof(wallet_snapshot_t))
    {
        wallet_snapshot_t snap;
        memcpy(&snap, data, sizeof(snap));
        if(m_snap.mode == WALLET_MODE_EMU && snap.card_id == m_snap.card_id)
        {
            memcpy(m_snap.status, snap.status, sizeof(m_snap.status));
            m_snap.ndef_preview_kind = snap.ndef_preview_kind;
            memcpy(m_snap.ndef_preview, snap.ndef_preview, sizeof(m_snap.ndef_preview));
            wallet_show_emu_status();
        }
        return;
    }
    if(cmd == APP_UI_MSG_WALLET_COVER && data != NULL && len == sizeof(wallet_cover_t *))
    {
        wallet_cover_t *next = *(wallet_cover_t *const *)data;
        if(m_cover_img != NULL)
        {
#if LV_CACHE_DEF_SIZE > 0
            if(m_cover != NULL) lv_image_cache_drop(&m_cover->dsc);
#endif
            lv_image_set_src(m_cover_img, NULL);
        }
        if(m_cover != NULL) heap_caps_free(m_cover);
        m_cover = next;
        if(m_cover != NULL)
        {
            lv_image_set_src(m_cover_img, &m_cover->dsc);
            lv_obj_set_hidden(m_cover_img, false);
            lv_obj_set_hidden(m_default_panel, true);
        }
        else
        {
            lv_obj_set_hidden(m_cover_img, true);
            lv_obj_set_hidden(m_default_panel, false);
        }
        return;
    }
    (void)app_shell_handle_msg(&m_shell, cmd, data, len);
}

static void wallet_ui_on_key(input_press_type_t key)
{
    if(m_snap.mode == WALLET_MODE_EMU)
    {
        if(key == INPUT_PRESS_UP) (void)app_manager_post_ui_msg(APP_UI_REQ_WALLET_CMD, &(uint8_t){WALLET_CMD_NEXT}, 1);
        else if(key == INPUT_PRESS_DOWN) (void)app_manager_post_ui_msg(APP_UI_REQ_WALLET_CMD, &(uint8_t){WALLET_CMD_PREV}, 1);
        else if(key == INPUT_PRESS_SHORT && m_snap.can_set_write_mode)
        {
            const uint8_t args[] = {WALLET_CMD_WRITE_MODE, m_snap.card_id};
            (void)app_manager_post_ui_msg(APP_UI_REQ_WALLET_CMD, args, sizeof(args));
        }
        return;
    }
    if(key == INPUT_PRESS_DOWN && m_snap.scan == WALLET_SCAN_DONE && m_snap.can_write_tag)
    {
        uint8_t cmd = WALLET_CMD_ARM_TAG_WRITE;
        (void)app_manager_post_ui_msg(APP_UI_REQ_WALLET_CMD, &cmd, 1);
    }
    else if(key == INPUT_PRESS_SHORT)
    {
        uint8_t cmd = WALLET_CMD_ACTION;
        (void)app_manager_post_ui_msg(APP_UI_REQ_WALLET_CMD, &cmd, 1);
    }
}

static void wallet_ui_create(lv_obj_t *root)
{
    app_shell_build(root,
                    app_text("上下切卡  双击读卡  返回退出  长按休眠",
                             "UP/DOWN CARD  DOUBLE READ  BACK EXIT  HOLD SLEEP"),
                    app_text("卡包", "WALLET"), &m_shell);
    app_shell_request_status();

    lv_obj_t *body = lv_obj_create(root);
    lv_obj_remove_style_all(body);
    lv_obj_set_scrollable(body, false);
    lv_obj_set_size(body, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_top(body, SHELL_BODY_TOP, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, SHELL_BODY_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(body, SHELL_BODY_PAD_X, LV_PART_MAIN);

    /* ---- EMU ---- */
    m_emu_page = lv_obj_create(body);
    lv_obj_remove_style_all(m_emu_page);
    lv_obj_set_scrollable(m_emu_page, false);
    lv_obj_set_size(m_emu_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(m_emu_page, LV_FLEX_FLOW_COLUMN);

    m_cover_img = lv_image_create(m_emu_page);
    lv_obj_set_size(m_cover_img, WALLET_COVER_W, WALLET_COVER_H);
    lv_obj_set_hidden(m_cover_img, true);

    m_default_panel = wallet_black_box(m_emu_page, WALLET_COVER_W, WALLET_COVER_H);
    lv_obj_set_flex_flow(m_default_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(m_default_panel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wallet_label(m_default_panel, &lv_font_unscii_16, lv_color_white(), "NFC");
    m_default_type = wallet_label(m_default_panel, app_font_small(), lv_color_white(),
                                  app_text("无封面", "NO COVER"));

    lv_obj_t *bar = wallet_black_box(m_emu_page, WALLET_COVER_W, 48);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 10, LV_PART_MAIN);
    m_idx_label = wallet_label(bar, app_font_small(), lv_color_white(), "01");
    /* 卡名是用户输入（UTF-8，可能含中文），用带常用汉字子集的字体 */
    m_name_label = wallet_label(bar, &ui_font_wallet_name, lv_color_white(), app_text("卡包", "WALLET"));
    lv_obj_set_flex_grow(m_name_label, 1);
    m_type_label = wallet_label(bar, app_font_small(), lv_color_white(), "NTAG215");

    lv_obj_t *hint = lv_obj_create(m_emu_page);
    lv_obj_remove_style_all(hint);
    lv_obj_set_scrollable(hint, false);
    lv_obj_set_size(hint, WALLET_COVER_W, 36);
    lv_obj_set_style_border_side(hint, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(hint, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(hint, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_flex_flow(hint, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hint, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(hint, 4, LV_PART_MAIN);
    m_hint_label = wallet_label(hint, app_font_small(), lv_color_black(),
                 app_text("双击确认键 · 进入读卡", "DOUBLE ENTER - READ"));
    m_count_label = wallet_label(hint, app_font_small(), lv_color_black(), app_text("0 张卡片", "0 CARDS"));

    lv_obj_t *list = lv_obj_create(m_emu_page);
    lv_obj_remove_style_all(list);
    lv_obj_set_scrollable(list, false);
    lv_obj_set_size(list, WALLET_COVER_W, WALLET_UI_MAX_ROWS * WALLET_UI_ROW_H);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);

    for(int i = 0; i < WALLET_UI_MAX_ROWS; i++)
    {
        m_row_obj[i] = lv_obj_create(list);
        lv_obj_remove_style_all(m_row_obj[i]);
        lv_obj_set_scrollable(m_row_obj[i], false);
        lv_obj_set_size(m_row_obj[i], WALLET_COVER_W, WALLET_UI_ROW_H);
        lv_obj_set_style_border_side(m_row_obj[i], LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(m_row_obj[i], 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(m_row_obj[i], lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_pad_hor(m_row_obj[i], 10, LV_PART_MAIN);
        lv_obj_set_flex_flow(m_row_obj[i], LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(m_row_obj[i], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(m_row_obj[i], 10, LV_PART_MAIN);
        m_row_idx[i] = wallet_label(m_row_obj[i], app_font_small(), lv_color_black(), "01");
        m_row_name[i] = wallet_label(m_row_obj[i], &ui_font_wallet_name, lv_color_black(), "CARD");
        lv_obj_set_flex_grow(m_row_name[i], 1);
        m_row_type[i] = wallet_label(m_row_obj[i], app_font_small(), lv_color_black(), "NTAG215");
    }

    m_status_label = wallet_label(m_emu_page, app_font_small(), lv_color_black(), "");
    m_status_text[0] = '\0';
    lv_obj_set_size(m_status_label, WALLET_COVER_W, ui_font_wallet_name.line_height);
    lv_label_set_long_mode(m_status_label, LV_LABEL_LONG_DOT);

    /* ---- COPY ---- */
    m_copy_page = lv_obj_create(body);
    lv_obj_remove_style_all(m_copy_page);
    lv_obj_set_scrollable(m_copy_page, false);
    lv_obj_set_size(m_copy_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(m_copy_page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_hidden(m_copy_page, true);

    lv_obj_t *panel = lv_obj_create(m_copy_page);
    lv_obj_remove_style_all(panel);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_size(panel, WALLET_COVER_W, 300);
    lv_obj_set_style_border_width(panel, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(panel, 10, LV_PART_MAIN);
    wallet_label(panel, &lv_font_unscii_16, lv_color_black(), "NFC");
    m_copy_title = wallet_label(panel, &ui_font_wallet_name, lv_color_black(),
                                app_text("正在读卡…", "READING..."));
    m_copy_sub = wallet_label(panel, &ui_font_wallet_name, lv_color_black(),
                              app_text("将卡片贴在设备 NFC 区域", "PLACE CARD ON NFC AREA"));
    m_copy_action = wallet_label(panel, app_font_small(), lv_color_black(),
                                 app_text("单击取消", "ENTER CANCEL"));

    for(int i = 0; i < 4; i++)
    {
        m_copy_meta[i] = wallet_label(m_copy_page, app_font_small(), lv_color_black(), "");
    }
    lv_obj_set_style_text_font(m_copy_meta[0], &ui_font_wallet_name, LV_PART_MAIN);
    lv_obj_set_style_text_font(m_copy_meta[3], &ui_font_wallet_name, LV_PART_MAIN);
    lv_obj_set_size(m_copy_meta[3], WALLET_COVER_W, ui_font_wallet_name.line_height);
    lv_label_set_long_mode(m_copy_meta[3], LV_LABEL_LONG_DOT);

    m_copy_cta = wallet_black_box(m_copy_page, WALLET_COVER_W, 44);
    lv_obj_set_flex_flow(m_copy_cta, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(m_copy_cta, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(m_copy_cta, 18, LV_PART_MAIN);
    m_copy_cta_label = wallet_label(m_copy_cta, &ui_font_wallet_name, lv_color_white(),
                                     app_text("复制卡         ENTER", "COPY CARD  ENTER"));
    lv_obj_set_hidden(m_copy_cta, true);

    wallet_ui_apply_snapshot();
    app_shell_start_tick(&m_shell, NULL);
    (void)app_manager_post_ui_msg(APP_UI_REQ_WALLET_CMD, &(uint8_t){WALLET_CMD_SYNC}, 1);
}

static void wallet_ui_destroy(void)
{
    app_shell_release(&m_shell);
    if(m_cover_img != NULL) lv_image_set_src(m_cover_img, NULL);
    if(m_cover != NULL)
    {
#if LV_CACHE_DEF_SIZE > 0
        lv_image_cache_drop(&m_cover->dsc);
#endif
        heap_caps_free(m_cover);
        m_cover = NULL;
    }
    m_cover_img = NULL;
    m_default_panel = NULL;
    m_emu_page = NULL;
    m_copy_page = NULL;
    m_copy_cta = NULL;
}

static const app_ui_ops_t g_wallet_ui_ops = {
    .create = wallet_ui_create,
    .destroy = wallet_ui_destroy,
    .on_msg = wallet_ui_on_msg,
    .on_key = wallet_ui_on_key,
};

const app_entry_t g_app_wallet_entry = {
    .id = APP_ID_WALLET,
    .name = "wallet",
    .data_dir = NULL,
    .keys = APP_KEY_UP | APP_KEY_DOWN | APP_KEY_SHORT,
    .tick_ms = 0,
    .enter_block_reason = wallet_enter_block_reason,
    .layer = APP_LAYER_UI,
    .ui_ops = &g_wallet_ui_ops,
    .on_event = wallet_on_event,
    .on_back = wallet_on_back,
    .on_double = wallet_on_double,
};

/**************************** BLE ****************************/
/* 状态码与设计一致 */

static void sess_free(void)
{
    if(m_sess.buf != NULL)
    {
        heap_caps_free(m_sess.buf);
        m_sess.buf = NULL;
    }
    memset(&m_sess, 0, sizeof(m_sess));
}

static void sess_expire(void)
{
    if(m_sess.active &&
       (xTaskGetTickCount() - m_sess.last_tick) > pdMS_TO_TICKS(60000))
    {
        sess_free();
    }
}

static void resp(uint8_t ch, const uint8_t *data, uint8_t len)
{
    service_ble_send_resp(ch, data, len);
}

static uint8_t wallet_status_from_store(int rc)
{
    if(rc == 0) return WST_OK;
    if(rc == -2) return WST_PARAM;
    if(rc == -3) return WST_NOMEM;
    return WST_SAVE;
}

static int wallet_edit_target(uint8_t kind, uint8_t id, const uint8_t *uid)
{
    int idx = wallet_index_for_id(id);
    const wallet_card_t *card = wallet_store_get(idx);
    if(!wallet_card_supports_write_mode(card) || card->kind != kind || card->uid_len != 7 ||
       memcmp(card->uid, uid, 7) != 0) return -1;
    return idx;
}

static uint8_t ble_card_edit_begin(const uint8_t *d, uint8_t n)
{
    if(n != 16) return WST_PARAM;
    if(!wallet_store_loaded()) (void)wallet_store_load();
    if(wallet_edit_target(d[0], d[2], &d[3]) < 0) return WST_NOTFOUND;
    uint16_t total = get16be(&d[10]);
    if(!total || total > wallet_ndef_message_capacity(wallet_ndef_area_size(d[0]))) return WST_NO_SPACE;

    sess_free();
    m_sess.buf = malloc(total);
    if(!m_sess.buf) return WST_NOMEM;
    m_sess.active = true;
    m_sess.kind = d[0];
    m_sess.content_mode = WALLET_CONTENT_NDEF_EDIT;
    m_sess.card_id = d[2];
    memcpy(m_sess.uid, &d[3], 7);
    m_sess.total = total;
    m_sess.crc_expected = get32be(&d[12]);
    m_sess.crc = crc32_begin();
    m_sess.last_tick = xTaskGetTickCount();
    return WST_OK;
}

static void ble_card_begin(const uint8_t *d, uint8_t n)
{
    uint8_t rsp[3] = {WST_PARAM, 0, BLE_NFC_CHUNK_MAX};
    if(n >= 2 && d[1] == WALLET_CONTENT_NDEF_EDIT)
    {
        rsp[0] = ble_card_edit_begin(d, n);
        resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, rsp[0] == WST_OK ? sizeof(rsp) : 1);
        return;
    }
    if(n < 13) { resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1); return; }

    uint8_t kind = d[0];
    uint8_t mode = d[1];
    uint8_t uid_len = d[2];
    uint8_t sak = d[3];
    if(uid_len == 0 || uid_len > 10 || (uint16_t)6 + uid_len + 1 > n)
    {
        resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1);
        return;
    }
    const uint8_t *uid = &d[6];
    uint8_t name_len = d[6 + uid_len];
    if(name_len > 23 || (uint16_t)6 + uid_len + 1 + name_len + 6 > n)
    {
        resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1);
        return;
    }
    uint16_t total = get16be(&d[7 + uid_len + name_len]);
    uint32_t crc = get32be(&d[9 + uid_len + name_len]);

    if(kind > HAL_NFC_KIND_M1_4K || total > HAL_NFC_MAX_CARD_BYTES)
    {
        resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1);
        return;
    }
    if(kind >= HAL_NFC_KIND_NTAG213 && kind <= HAL_NFC_KIND_NTAG216)
    {
        if(uid_len != 7 || sak != 0x00 || d[4] != 0x44 || d[5] != 0x00)
        {
            resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1);
            return;
        }
    }
    else
    {
        if(uid_len != 4) { resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1); return; }
        if(kind == HAL_NFC_KIND_M1_UID && (sak != 0x08 && sak != 0x18 && sak != 0x38))
        {
            resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1);
            return;
        }
    }

    size_t area_size = wallet_ndef_area_size(kind);
    if(mode > WALLET_CONTENT_NDEF_BACKUP || (mode == 0 && wallet_card_image_size(kind) != total) ||
       (mode == 1 && (!area_size || total > wallet_ndef_text_capacity(area_size))) ||
       (mode == 3 && (!area_size || !total || total > wallet_ndef_message_capacity(area_size))) ||
       (mode == WALLET_CONTENT_NDEF_BACKUP &&
        (!area_size || total <= 1 || total - 1u > wallet_ndef_message_capacity(area_size))))
    {
        resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1); return;
    }
    if(mode == 2 && kind < HAL_NFC_KIND_M1_1K) { resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 1); return; }

    sess_free();
    m_sess.buf = (uint8_t *)heap_caps_malloc(total ? total : 1, MALLOC_CAP_SPIRAM);
    if(m_sess.buf == NULL) m_sess.buf = (uint8_t *)malloc(total ? total : 1);
    if(m_sess.buf == NULL) { resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, &(uint8_t){WST_NOMEM}, 1); return; }

    m_sess.active = true;
    m_sess.cover = false;
    m_sess.kind = kind;
    m_sess.content_mode = mode;
    m_sess.uid_len = uid_len;
    m_sess.sak = sak;
    m_sess.atqa[0] = d[4];
    m_sess.atqa[1] = d[5];
    memcpy(m_sess.uid, uid, uid_len);
    m_sess.name_len = name_len;
    if(name_len) memcpy(m_sess.name, &d[7 + uid_len], name_len);
    m_sess.name[name_len] = '\0';
    m_sess.total = total;
    m_sess.received = 0;
    m_sess.crc_expected = crc;
    m_sess.crc = crc32_begin();
    m_sess.last_tick = xTaskGetTickCount();

    rsp[0] = WST_OK;
    resp(BLE_FILM_TRANS_CH_NFC_CARD_BEGIN, rsp, 3);
}

static void ble_card_data(const uint8_t *d, uint8_t n)
{
    uint8_t rsp[3] = {WST_PARAM, 0, 0};
    if(!m_sess.active || m_sess.cover || n < 3) { resp(BLE_FILM_TRANS_CH_NFC_CARD_DATA, rsp, 1); return; }
    uint16_t off = get16be(d);
    uint16_t len = (uint16_t)(n - 2);
    if(off != m_sess.received || (uint32_t)off + len > m_sess.total || len > BLE_NFC_CHUNK_MAX)
    {
        rsp[0] = WST_PARAM;
        rsp[1] = (uint8_t)(m_sess.received >> 8);
        rsp[2] = (uint8_t)m_sess.received;
        resp(BLE_FILM_TRANS_CH_NFC_CARD_DATA, rsp, 3);
        return;
    }
    memcpy(m_sess.buf + off, &d[2], len);
    m_sess.crc = crc32_feed(m_sess.crc, &d[2], len);
    m_sess.received = (uint16_t)(off + len);
    m_sess.last_tick = xTaskGetTickCount();
    rsp[0] = WST_OK;
    rsp[1] = (uint8_t)(m_sess.received >> 8);
    rsp[2] = (uint8_t)m_sess.received;
    resp(BLE_FILM_TRANS_CH_NFC_CARD_DATA, rsp, 3);
}

static uint8_t build_ndef_ntag(uint8_t kind, const uint8_t *uid, uint8_t content_mode,
                               const uint8_t *data, uint16_t len, uint8_t **out, uint16_t *out_len)
{
    size_t area_size = wallet_ndef_area_size(kind);
    uint16_t total = wallet_card_image_size(kind);
    if(!area_size || total < 16 + area_size) return WST_PARAM;
    uint8_t *mem = (uint8_t *)heap_caps_malloc(total, MALLOC_CAP_SPIRAM);
    if(mem == NULL) mem = (uint8_t *)malloc(total);
    if(mem == NULL) return WST_NOMEM;
    memset(mem, 0, total);

    memcpy(mem, uid, 3);
    mem[3] = (uint8_t)(0x88 ^ uid[0] ^ uid[1] ^ uid[2]);
    memcpy(mem + 4, uid + 3, 4);
    mem[8] = (uint8_t)(uid[3] ^ uid[4] ^ uid[5] ^ uid[6]);
    mem[12] = 0xE1;
    mem[13] = 0x10;
    mem[14] = (uint8_t)(area_size / 8);

    bool written = content_mode == 1 ? wallet_ndef_write_text(mem + 16, area_size, data, len)
                                     : wallet_ndef_write_message(mem + 16, area_size, data, len);
    if(!written)
    {
        heap_caps_free(mem);
        return content_mode == 1 ? WST_PARAM : WST_BAD_NDEF;
    }
    *out = mem;
    *out_len = total;
    return WST_OK;
}

static uint8_t wallet_replace_saved_ndef(int idx, const uint8_t *message, size_t length)
{
    if(idx < 0) return WST_NOTFOUND;
    wallet_card_t *card = wallet_store_get(idx);
    bool active = card->id == m_emu_id;
    bool expect_emu = idx == wallet_store_current() && wallet_can_start_emu();
    if(active && !wallet_capture(false)) return WST_SAVE;
    const uint8_t *before;
    size_t before_len;
    if(wallet_saved_ndef(card, &before, &before_len) && before_len == length &&
       memcmp(before, message, length) == 0)
    {
        if(!wallet_flush()) return WST_SAVE;
        if(expect_emu) app_wallet_emu_sync();
        return expect_emu && !app_wallet_emu_active() ? WST_EMU_FAIL : WST_OK;
    }

    uint8_t *image = malloc(card->mem_len);
    if(!image) return WST_NOMEM;
    uint8_t *session_image;
    uint8_t status = wallet_backup_temporary(card, &session_image);
    if(status != WST_OK)
    {
        free(image);
        return status;
    }

    status = WST_SAVE;
    if(!active || wallet_end_emu())
    {
        size_t area_size;
        const uint8_t *area = wallet_card_ndef_area(card, &area_size);
        memcpy(image, card->mem, card->mem_len);
        wallet_ndef_result_t result = area ? wallet_ndef_replace_message(image + 16, area_size, message, length)
                                          : WALLET_NDEF_INVALID;
        if(result != WALLET_NDEF_OK)
            status = result == WALLET_NDEF_NO_SPACE ? WST_NO_SPACE : WST_BAD_NDEF;
        else if(wallet_store_replace_ntag_image(idx, image) == 0)
        {
            image = NULL;
            wallet_save_completed();
            status = WST_OK;
        }
    }

    if(active || (status == WST_OK && expect_emu))
    {
        if(status != WST_OK && session_image) wallet_start_emu(idx, session_image);
        else app_wallet_emu_sync();
        if(status == WST_OK && expect_emu && !app_wallet_emu_active()) status = WST_EMU_FAIL;
    }
    free(session_image);
    free(image);
    return status;
}

static void wallet_respond_card_commit(uint8_t status, int idx)
{
    if(status != WST_OK)
    {
        resp(BLE_FILM_TRANS_CH_NFC_CARD_COMMIT, &status, 1);
        return;
    }
    const wallet_card_t *card = wallet_store_get(idx);
    uint8_t rsp[16] = {WST_OK, card->id, (uint8_t)wallet_store_count(),
                       (uint8_t)wallet_store_current(), card->uid_len};
    memcpy(&rsp[5], card->uid, card->uid_len);
    resp(BLE_FILM_TRANS_CH_NFC_CARD_COMMIT, rsp, (uint8_t)(5 + card->uid_len));
}

static void ble_card_commit(void)
{
    uint8_t rsp[16];
    memset(rsp, 0, sizeof(rsp));
    rsp[0] = WST_PARAM;
    if(!m_sess.active || m_sess.cover) { resp(BLE_FILM_TRANS_CH_NFC_CARD_COMMIT, rsp, 1); return; }
    if(m_sess.received != m_sess.total || crc32_end(m_sess.crc) != m_sess.crc_expected)
    {
        resp(BLE_FILM_TRANS_CH_NFC_CARD_COMMIT, rsp, 1);
        return;
    }
    if(m_sess.content_mode == WALLET_CONTENT_NDEF_EDIT)
    {
        int idx = wallet_edit_target(m_sess.kind, m_sess.card_id, m_sess.uid);
        uint8_t status = wallet_replace_saved_ndef(idx, m_sess.buf, m_sess.total);
        sess_free();
        m_command_status = status;
        if(app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
        wallet_respond_card_commit(status, idx);
        return;
    }

    wallet_card_t card;
    memset(&card, 0, sizeof(card));
    card.kind = m_sess.kind;
    card.data_ver = WALLET_DATA_VER;
    card.name_len = m_sess.name_len;
    memcpy(card.name, m_sess.name, sizeof(card.name));
    card.atqa[0] = m_sess.atqa[0];
    card.atqa[1] = m_sess.atqa[1];
    card.sak = m_sess.sak;

    bool restore_backup = m_sess.content_mode == WALLET_CONTENT_NDEF_BACKUP;
    if(restore_backup && m_sess.buf[0] > HAL_NFC_WRITE_PERSISTENT)
    {
        resp(BLE_FILM_TRANS_CH_NFC_CARD_COMMIT, rsp, 1);
        return;
    }

    uint8_t *owned_mem = NULL;
    if(m_sess.kind >= HAL_NFC_KIND_NTAG213 && m_sess.kind <= HAL_NFC_KIND_NTAG216)
    {
        card.data_format = HAL_NFC_DATA_NTAG_PAGES;
        card.uid_len = 7;
        if(m_sess.content_mode == 1 || m_sess.content_mode == 3 || restore_backup)
        {
            uint8_t offset = restore_backup ? 1 : 0;
            rsp[0] = build_ndef_ntag(m_sess.kind, m_sess.uid, m_sess.content_mode,
                                     m_sess.buf + offset, m_sess.total - offset,
                                     &owned_mem, &card.mem_len);
            if(rsp[0] != WST_OK)
            {
                resp(BLE_FILM_TRANS_CH_NFC_CARD_COMMIT, rsp, 1);
                return;
            }
            card.mem = owned_mem;
        }
        else
        {
            uint8_t bcc0 = (uint8_t)(0x88 ^ m_sess.uid[0] ^ m_sess.uid[1] ^ m_sess.uid[2]);
            /* Older Ark clients included the fourth UID byte in the upload header. */
            if(m_sess.uid_len != 7 ||
               memcmp(m_sess.buf, m_sess.uid, 3) != 0 ||
               memcmp(&m_sess.buf[4], &m_sess.uid[3], 4) != 0 ||
               (m_sess.buf[3] != bcc0 && m_sess.buf[3] != (uint8_t)(bcc0 ^ m_sess.uid[3])) ||
               m_sess.buf[8] != (uint8_t)(m_sess.uid[3] ^ m_sess.uid[4] ^ m_sess.uid[5] ^ m_sess.uid[6]))
            {
                rsp[0] = WST_PARAM;
                resp(BLE_FILM_TRANS_CH_NFC_CARD_COMMIT, rsp, 1);
                return;
            }
            m_sess.buf[3] = bcc0;
            card.mem = m_sess.buf;
            card.mem_len = m_sess.total;
        }
        memcpy(card.uid, m_sess.uid, 7);
    }
    else
    {
        card.data_format = m_sess.kind == HAL_NFC_KIND_M1_UID ? HAL_NFC_DATA_NONE : HAL_NFC_DATA_M1_BLOCKS;
        card.uid_len = 4;
        card.mem = m_sess.content_mode == 2 ? m_sess.buf : NULL;
        card.mem_len = m_sess.content_mode == 2 ? m_sess.total : 0;
        memcpy(card.uid, m_sess.uid, 4);
    }

    if(!wallet_store_loaded()) (void)wallet_store_load();
    int idx = -1;
    int rc = -1;
    if(wallet_stop_emu())
    {
        if(restore_backup)
        {
            rc = wallet_store_restore_ntag(&card, m_sess.buf[0], &idx);
        }
        else
        {
            rc = wallet_store_upsert(&card, &idx);
            if(rc == 0 && idx >= 0)
            {
                wallet_store_select(idx);
                m_store_dirty = true;
                rc = wallet_flush() ? 0 : -1;
            }
        }
    }
    if(card.mem != m_sess.buf && card.mem != NULL) heap_caps_free(card.mem);
    sess_free();

    app_wallet_emu_sync();

    if(rc == 0 && app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
    wallet_respond_card_commit(wallet_status_from_store(rc), idx);
}

static void ble_cover_begin(const uint8_t *d, uint8_t n)
{
    uint8_t rsp[3] = {WST_PARAM, 0, BLE_NFC_CHUNK_MAX};
    if(n < 12) { resp(BLE_FILM_TRANS_CH_NFC_COVER_BEGIN, rsp, 1); return; }
    uint8_t id = d[0];
    uint8_t fmt = d[1];
    uint16_t w = get16be(&d[2]);
    uint16_t h = get16be(&d[4]);
    uint16_t total = get16be(&d[6]);
    uint32_t crc = get32be(&d[8]);
    int idx = -1;
    for(int i = 0; i < wallet_store_count(); i++)
    {
        if(wallet_store_get(i)->id == id) { idx = i; break; }
    }
    if(idx < 0) { resp(BLE_FILM_TRANS_CH_NFC_COVER_BEGIN, &(uint8_t){WST_NOTFOUND}, 1); return; }
    if(fmt != 1 || w != WALLET_COVER_W || h != WALLET_COVER_H || total != WALLET_COVER_PAYLOAD)
    {
        resp(BLE_FILM_TRANS_CH_NFC_COVER_BEGIN, rsp, 1); return;
    }

    sess_free();
    m_sess.buf = (uint8_t *)heap_caps_malloc(total, MALLOC_CAP_SPIRAM);
    if(m_sess.buf == NULL) m_sess.buf = (uint8_t *)malloc(total);
    if(m_sess.buf == NULL) { resp(BLE_FILM_TRANS_CH_NFC_COVER_BEGIN, &(uint8_t){WST_NOMEM}, 1); return; }
    m_sess.active = true;
    m_sess.cover = true;
    m_sess.card_id = id;
    m_sess.total = total;
    m_sess.received = 0;
    m_sess.crc_expected = crc;
    m_sess.crc = crc32_begin();
    m_sess.last_tick = xTaskGetTickCount();
    rsp[0] = WST_OK;
    resp(BLE_FILM_TRANS_CH_NFC_COVER_BEGIN, rsp, 3);
}

static void ble_cover_data(const uint8_t *d, uint8_t n)
{
    uint8_t rsp[3] = {WST_PARAM, 0, 0};
    if(!m_sess.active || !m_sess.cover || n < 3) { resp(BLE_FILM_TRANS_CH_NFC_COVER_DATA, rsp, 1); return; }
    uint16_t off = get16be(d);
    uint16_t len = (uint16_t)(n - 2);
    if(off != m_sess.received || (uint32_t)off + len > m_sess.total || len > BLE_NFC_CHUNK_MAX)
    {
        rsp[1] = (uint8_t)(m_sess.received >> 8);
        rsp[2] = (uint8_t)m_sess.received;
        resp(BLE_FILM_TRANS_CH_NFC_COVER_DATA, rsp, 3);
        return;
    }
    memcpy(m_sess.buf + off, &d[2], len);
    m_sess.crc = crc32_feed(m_sess.crc, &d[2], len);
    m_sess.received = (uint16_t)(off + len);
    m_sess.last_tick = xTaskGetTickCount();
    rsp[0] = WST_OK;
    rsp[1] = (uint8_t)(m_sess.received >> 8);
    rsp[2] = (uint8_t)m_sess.received;
    resp(BLE_FILM_TRANS_CH_NFC_COVER_DATA, rsp, 3);
}

static void ble_cover_commit(void)
{
    uint8_t rsp[3] = {WST_PARAM, 0, 0};
    if(!m_sess.active || !m_sess.cover || m_sess.received != m_sess.total ||
       crc32_end(m_sess.crc) != m_sess.crc_expected)
    {
        resp(BLE_FILM_TRANS_CH_NFC_COVER_COMMIT, rsp, 1);
        return;
    }
    int idx = -1;
    for(int i = 0; i < wallet_store_count(); i++)
    {
        if(wallet_store_get(i)->id == m_sess.card_id) { idx = i; break; }
    }
    if(idx < 0) { resp(BLE_FILM_TRANS_CH_NFC_COVER_COMMIT, &(uint8_t){WST_NOTFOUND}, 1); sess_free(); return; }

    int rc = wallet_store_cover_save(idx, m_sess.buf, m_sess.crc_expected);
    if(rc == 0) rc = wallet_store_save();
    uint8_t id = m_sess.card_id;
    sess_free();
    if(rc != 0) { resp(BLE_FILM_TRANS_CH_NFC_COVER_COMMIT, &(uint8_t){WST_SAVE}, 1); return; }
    if(app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
    rsp[0] = WST_OK; rsp[1] = id; rsp[2] = 1;
    resp(BLE_FILM_TRANS_CH_NFC_COVER_COMMIT, rsp, 3);
}

static uint8_t wallet_ndef_chunk(const uint8_t *area, size_t area_size, uint16_t offset,
                                 uint8_t *out, uint8_t *out_len)
{
    const uint8_t *message;
    size_t len;
    wallet_ndef_result_t result = wallet_ndef_find(area, area_size, &message, &len);
    if(result == WALLET_NDEF_EMPTY) return WST_NO_NDEF;
    if(result != WALLET_NDEF_OK) return WST_BAD_NDEF;
    if(offset >= len) return WST_PARAM;

    size_t chunk = len - offset;
    if(chunk > WALLET_NDEF_CHUNK) chunk = WALLET_NDEF_CHUNK;
    uint32_t crc = crc32_end(crc32_feed(crc32_begin(), message, len));
    out[3] = (uint8_t)(offset >> 8);
    out[4] = (uint8_t)offset;
    out[5] = (uint8_t)(len >> 8);
    out[6] = (uint8_t)len;
    out[7] = (uint8_t)(crc >> 24);
    out[8] = (uint8_t)(crc >> 16);
    out[9] = (uint8_t)(crc >> 8);
    out[10] = (uint8_t)crc;
    memcpy(out + 11, message + offset, chunk);
    *out_len = (uint8_t)(11 + chunk);
    return WST_OK;
}

static uint8_t wallet_export_ndef(const wallet_card_t *card, uint8_t source, uint16_t offset,
                                  uint8_t *out, uint8_t *out_len)
{
    if(!card) return WST_NOTFOUND;
    size_t area_size = wallet_ndef_area_size(card->kind);
    if(!area_size || card->data_format != HAL_NFC_DATA_NTAG_PAGES || source > 1) return WST_PARAM;

    if(source == 1)
    {
        if(m_sleep_prepared || m_emu_id != card->id || !app_wallet_emu_active()) return WST_NO_SESSION;
        uint8_t *area = malloc(area_size);
        if(!area) return WST_NOMEM;
        size_t copied = 0;
        uint8_t status = WST_NO_SESSION;
        if(hal_nfc_ntag_read_data_area(area, area_size, &copied) == ESP_OK && copied == area_size)
            status = wallet_ndef_chunk(area, copied, offset, out, out_len);
        free(area);
        return status;
    }

    if(m_emu_id == card->id && !wallet_capture(false)) return WST_SAVE;
    if(!wallet_flush()) return WST_SAVE;
    size_t declared = 0;
    const uint8_t *area = wallet_card_ndef_area(card, &declared);
    return area ? wallet_ndef_chunk(area, declared, offset, out, out_len) : WST_BAD_NDEF;
}

static void ble_wallet_ctrl(const uint8_t *d, uint8_t n)
{
    if(n < 1) { resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_PARAM}, 1); return; }
    uint8_t op = d[0];
    if(!wallet_store_loaded()) (void)wallet_store_load();

    if(op == 0x00) /* LIST */
    {
        uint8_t start = n >= 2 ? d[1] : 0;
        uint8_t out[192];
        memset(out, 0, sizeof(out));
        out[0] = WST_OK;
        out[1] = (uint8_t)wallet_store_count();
        out[2] = (uint8_t)wallet_store_current();
        out[3] = start;
        uint8_t pos = 5;
        uint8_t cnt = 0;
        for(int i = start; i < wallet_store_count(); i++)
        {
            wallet_card_t *c = wallet_store_get(i);
            uint8_t name_len = c->name_len > 23 ? 23 : c->name_len;
            uint8_t need = (uint8_t)(15 + name_len);
            if(pos + need > sizeof(out)) break;
            out[pos++] = c->id;
            out[pos++] = c->kind;
            out[pos++] = c->uid_len;
            out[pos++] = c->sak;
            out[pos++] = c->atqa[0];
            out[pos++] = c->atqa[1];
            memcpy(&out[pos], c->uid, 7); pos += 7;
            out[pos++] = c->flags;
            out[pos++] = name_len;
            memcpy(&out[pos], c->name, name_len); pos += name_len;
            cnt++;
        }
        out[4] = cnt;
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, pos);
        return;
    }

    if(op == 0x04) /* STATS */
    {
        uint8_t out[4] = {WST_OK, (uint8_t)wallet_store_count(),
                          (uint8_t)wallet_store_current(), WALLET_MAX_CARDS};
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, sizeof(out));
        return;
    }

    if(n < 2 && op != 0x04) { resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_PARAM}, 1); return; }
    uint8_t id = d[1];
    int idx = wallet_index_for_id(id);

    if(op == 0x08) /* READ_NDEF */
    {
        uint8_t out[11 + WALLET_NDEF_CHUNK] = {WST_PARAM, id};
        uint8_t out_len = 1;
        if(n == 5)
        {
            out[2] = d[2];
            out[0] = wallet_export_ndef(wallet_store_get(idx), d[2], get16be(d + 3), out, &out_len);
        }
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, out_len);
        return;
    }
    if(op == 0x07) /* SET_WRITE_MODE */
    {
        uint8_t mode = n == 3 ? d[2] : 0;
        uint8_t status = n == 3 ? wallet_set_write_mode(idx, mode) : WST_PARAM;
        const uint8_t out[] = {status, id, mode};
        m_command_status = status;
        if(app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, status == WST_OK ? sizeof(out) : 1);
        return;
    }
    if(op == 0x01) /* SELECT */
    {
        if(idx < 0) { resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_NOTFOUND}, 1); return; }
        uint8_t status = wallet_select(idx, true);
        m_command_status = status;
        if(app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
        uint8_t out[2] = {status, (uint8_t)wallet_store_current()};
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, status == WST_OK ? 2 : 1);
        return;
    }
    if(op == 0x02) /* DELETE */
    {
        if(idx < 0) { resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_NOTFOUND}, 1); return; }
        wallet_card_t *c = wallet_store_get(idx);
        uint8_t del_id = c->id;
        if(c->id == m_emu_id && !wallet_stop_emu())
        {
            app_wallet_emu_sync();
            resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_SAVE}, 1);
            return;
        }
        wallet_store_delete(idx);
        char path[64];
        snprintf(path, sizeof(path), WALLET_DIR "/cover_%u.bin", (unsigned)del_id);
        (void)remove(path);
        (void)wallet_store_save();
        app_wallet_emu_sync();   // 删到无卡即停模拟；仍有卡则模拟新的当前卡
        if(app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
        uint8_t out[3] = {WST_OK, (uint8_t)wallet_store_count(), (uint8_t)wallet_store_current()};
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, 3);
        return;
    }
    if(op == 0x03) /* GET */
    {
        if(idx < 0) { resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_NOTFOUND}, 1); return; }
        wallet_card_t *c = wallet_store_get(idx);
        uint8_t out[192];
        memset(out, 0, sizeof(out));
        uint8_t pos = 0;
        out[pos++] = WST_OK;
        out[pos++] = c->id;
        out[pos++] = c->kind;
        out[pos++] = c->uid_len;
        out[pos++] = c->sak;
        out[pos++] = c->atqa[0];
        out[pos++] = c->atqa[1];
        memcpy(&out[pos], c->uid, 7); pos += 7;
        out[pos++] = c->flags;
        out[pos++] = c->name_len;
        memcpy(&out[pos], c->name, c->name_len); pos += c->name_len;
        out[pos++] = (uint8_t)(c->mem_len >> 8);
        out[pos++] = (uint8_t)c->mem_len;
        out[pos++] = (uint8_t)(c->cover_len >> 8);
        out[pos++] = (uint8_t)c->cover_len;
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, pos);
        return;
    }
    if(op == 0x05) /* RENAME */
    {
        if(idx < 0 || n < 4) { resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_NOTFOUND}, 1); return; }
        uint8_t len = d[2];
        if(len == 0 || len > 23 || (uint8_t)(3 + len) > n)
        {
            resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_PARAM}, 1); return;
        }
        if(wallet_store_rename(idx, (const char *)&d[3], len) != 0)
        {
            resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_PARAM}, 1); return;
        }
        (void)wallet_store_save();
        if(app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
        uint8_t out[32];
        out[0] = WST_OK; out[1] = id; out[2] = len;
        memcpy(&out[3], &d[3], len);
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, (uint8_t)(3 + len));
        return;
    }
    if(op == 0x06) /* CLEAR_COVER */
    {
        if(idx < 0) { resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_NOTFOUND}, 1); return; }
        (void)wallet_store_cover_delete(idx);
        (void)wallet_store_save();
        if(app_manager_get_current() == APP_ID_WALLET) wallet_post_snapshot();
        uint8_t out[2] = {WST_OK, id};
        resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, out, 2);
        return;
    }

    resp(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, &(uint8_t){WST_PARAM}, 1);
}

void app_wallet_on_ble_cmd(uint8_t ch, const uint8_t *data, uint8_t len)
{
    sess_expire();
    switch(ch)
    {
    case BLE_FILM_TRANS_CH_NFC_CARD_BEGIN:  ble_card_begin(data, len); break;
    case BLE_FILM_TRANS_CH_NFC_CARD_DATA:   ble_card_data(data, len); break;
    case BLE_FILM_TRANS_CH_NFC_CARD_COMMIT: ble_card_commit(); break;
    case BLE_FILM_TRANS_CH_NFC_WALLET_CTRL: ble_wallet_ctrl(data, len); break;
    case BLE_FILM_TRANS_CH_NFC_COVER_BEGIN: ble_cover_begin(data, len); break;
    case BLE_FILM_TRANS_CH_NFC_COVER_DATA:  ble_cover_data(data, len); break;
    case BLE_FILM_TRANS_CH_NFC_COVER_COMMIT: ble_cover_commit(); break;
    default: break;
    }
}

#endif /* SYS_NFC_ENABLE */
