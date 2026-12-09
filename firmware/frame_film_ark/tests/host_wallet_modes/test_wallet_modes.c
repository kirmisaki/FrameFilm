#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int esp_err_t;
#include "app_wallet_store.h"
#include "wallet_ndef.h"
#include "wallet_ntag_writer.h"

typedef uint32_t TickType_t;
typedef enum { INPUT_PRESS_UP, INPUT_PRESS_DOWN, INPUT_PRESS_SHORT } input_press_type_t;
typedef struct {
    int type;
    uint32_t cmd;
    uint8_t len;
    uint8_t payload[4];
} app_event_t;

enum { ESP_OK, ESP_ERR_INVALID_STATE, ESP_ERR_NOT_FOUND };
enum { APP_ID_WALLET = 1, APP_EVT_UI_MSG };
#define SERVICE_PARAM_APP_ID_NFC_CFG 8
#define pdMS_TO_TICKS(ms) (ms)
#define sys_logi(tag, ...) do { (void)(tag); if (false) printf(__VA_ARGS__); } while (0)
#define sys_logw(...) ((void)0)
#define MALLOC_CAP_SPIRAM 0
#define heap_caps_malloc(size, flags) malloc(size)
#define heap_caps_free(ptr) free(ptr)
#define pdPASS 1

static TickType_t now;
static int foreground_app;
static int selected;
static int sd_selected;
static int saves;
static bool sd_failed;
static int rf_start_failure_idx;
static bool fail_sd_on_rf_start_failure;
static uint8_t images[2][924];
static uint8_t sd_images[2][924];
static uint8_t sd_flags[2];
static wallet_card_t cards[2];
static bool rf_running;
static bool rf_dirty;
static bool rf_frozen;
static int rf_starts;
static int rf_stops;
static hal_nfc_write_mode_t rf_mode;
static uint8_t rf_image[924];
static uint8_t rf_kind;
static uint16_t rf_image_len;
static uint8_t response[192];
static uint8_t response_len;
static uint8_t response_ch;
static app_event_t ui_message;
static void (*worker_fn)(void *);
static void *worker_arg;
static int write_calls;
static bool reader_active;
static hal_nfc_card_t tag_seen;
static wallet_card_t physical_tag;
static wallet_ntag_write_result_t check_result;
static esp_err_t reader_poll_result;

#include "wallet_definitions.inc"

static bool ui_queue_full;
static wallet_snapshot_t visible_snapshot;
static uint32_t visible_message;
typedef struct wallet_cover wallet_cover_t;
typedef struct { int height; } lv_font_t;
typedef struct { const lv_font_t *font; char text[24]; unsigned updates; } status_label_t;
static const lv_font_t ui_font_wallet_name = {22}, status_font = {18};
static status_label_t status_label;
static status_label_t *m_status_label = &status_label;
#define LV_PART_MAIN 0
static const lv_font_t *app_font_small(void) { return &status_font; }
static const lv_font_t *lv_obj_get_style_text_font(status_label_t *label, int part)
{
    (void)part;
    return label->font;
}
static void lv_obj_set_style_text_font(status_label_t *label, const lv_font_t *font, int part)
{
    (void)part;
    label->font = font;
}
static void lv_label_set_text(status_label_t *label, const char *text)
{
    snprintf(label->text, sizeof(label->text), "%s", text);
    label->updates++;
}

static wallet_cover_t *wallet_load_cover(int idx) { (void)idx; return NULL; }
static int ui_core_post(uint32_t cmd, const void *data, uint8_t len)
{
    assert((cmd == APP_UI_MSG_WALLET_SNAP || cmd == APP_UI_MSG_WALLET_STATUS) && len == sizeof(visible_snapshot));
    if(ui_queue_full) return -1;
    memcpy(&visible_snapshot, data, len);
    visible_message = cmd;
    return 0;
}

static TickType_t xTaskGetTickCount(void) { return now; }
static int app_manager_get_current(void) { return foreground_app; }
static int service_param_app_load(int id, void *data, uint16_t len, int ver)
{
    (void)id; (void)data; (void)len; (void)ver;
    return -1;
}
static void app_shell_on_event(const app_event_t *event) { (void)event; }
static const char *app_text(const char *zh, const char *en) { (void)zh; return en; }
static void wallet_free_card(wallet_card_t *card) { free(card); }
static void wallet_commit_pending(void) { abort(); }
static wallet_card_t *wallet_read_ntag(const hal_nfc_card_t *id, wallet_scan_status_t *status, bool full_image)
{
    assert(!full_image && id->uid_len == 7);
    *status = WSCAN_OK;
    wallet_card_t *tag = malloc(sizeof(*tag));
    assert(tag);
    *tag = physical_tag;
    return tag;
}
static wallet_card_t *wallet_read_card(hal_nfc_card_t *id, wallet_scan_status_t *status)
{
    return wallet_read_ntag(id, status, false);
}
wallet_ntag_write_result_t wallet_ntag_check_blank(const wallet_card_t *tag, const uint8_t *msg, size_t len)
{
    assert(tag && msg && len > 0);
    return check_result;
}
wallet_ntag_write_result_t wallet_ntag_write_blank(const wallet_card_t *tag, const uint8_t *msg, size_t len,
                                                  const atomic_bool *cancel)
{
    assert(tag && msg && len > 0 && !atomic_load(cancel));
    ++write_calls;
    return WALLET_NTAG_WRITE_OK;
}
static int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, unsigned stack, void *arg,
                                  int priority, void *handle, int core)
{
    (void)name; (void)stack; (void)priority; (void)handle; (void)core;
    assert(!worker_fn);
    worker_fn = fn;
    worker_arg = arg;
    return pdPASS;
}
static void vTaskDelete(void *arg) { (void)arg; }

esp_err_t hal_nfc_reader_begin(void)
{
    assert(!rf_running && !reader_active);
    reader_active = true;
    return ESP_OK;
}
esp_err_t hal_nfc_reader_end(void)
{
    assert(reader_active);
    reader_active = false;
    return ESP_OK;
}
esp_err_t hal_nfc_reader_halt(void)
{
    assert(reader_active);
    return ESP_OK;
}
esp_err_t hal_nfc_reader_poll(hal_nfc_card_t *tag, uint32_t timeout_ms)
{
    assert(reader_active && timeout_ms > 0);
    if(reader_poll_result != ESP_OK)
    {
        now += timeout_ms;
        return reader_poll_result;
    }
    *tag = tag_seen;
    return ESP_OK;
}
static void ble_cover_begin(const uint8_t *data, uint8_t len) { (void)data; (void)len; abort(); }
static void ble_cover_data(const uint8_t *data, uint8_t len) { (void)data; (void)len; abort(); }
static void ble_cover_commit(void) { abort(); }
static void service_ble_send_resp(uint8_t ch, const uint8_t *data, uint8_t len)
{
    assert(ch >= 0x63 && ch <= 0x66 && len <= sizeof(response));
    response_ch = ch;
    response_len = len;
    memcpy(response, data, len);
}
static int app_manager_post_ui_msg(uint32_t cmd, const void *data, uint8_t len)
{
    assert(len <= sizeof(ui_message.payload));
    ui_message = (app_event_t){.type = APP_EVT_UI_MSG, .cmd = cmd, .len = len};
    memcpy(ui_message.payload, data, len);
    return 0;
}

int wallet_store_count(void) { return 2; }
int wallet_store_current(void) { return selected; }
bool wallet_store_loaded(void) { return true; }
int wallet_store_load(void) { abort(); }
int wallet_store_select(int idx) { selected = idx; return 0; }
int wallet_store_delete(int idx) { (void)idx; abort(); }
int wallet_store_cover_delete(int idx) { (void)idx; abort(); }
int wallet_store_rename(int idx, const char *name, int len) { (void)idx; (void)name; (void)len; abort(); }
wallet_card_t *wallet_store_get(int idx)
{
    return idx >= 0 && idx < wallet_store_count() ? &cards[idx] : NULL;
}
int wallet_store_upsert(const wallet_card_t *card, int *idx)
{
    /* The fixtures upload over an existing UID and exercise the caller selecting it. */
    for (int i = 0; i < wallet_store_count(); ++i) {
        if (card->kind == cards[i].kind && card->uid_len == cards[i].uid_len &&
            memcmp(card->uid, cards[i].uid, card->uid_len) == 0) {
            assert(card->mem_len <= sizeof(images[i]));
            memcpy(images[i], card->mem, card->mem_len);
            uint8_t id = cards[i].id;
            uint8_t flags = cards[i].flags;
            cards[i] = *card;
            cards[i].id = id;
            cards[i].flags = flags;
            cards[i].mem = images[i];
            *idx = i;
            return 0;
        }
    }
    abort();
}
int wallet_store_save(void)
{
    ++saves;
    if (sd_failed) return -1;
    sd_selected = selected;
    memcpy(sd_images, images, sizeof(sd_images));
    for (int i = 0; i < wallet_store_count(); ++i) sd_flags[i] = cards[i].flags;
    return 0;
}
int wallet_store_restore_ntag(const wallet_card_t *card, uint8_t mode, int *idx)
{
    if (sd_failed) {
        ++saves;
        return -1;
    }
    int rc = wallet_store_upsert(card, idx);
    assert(rc == 0);
    cards[*idx].flags = (cards[*idx].flags & ~WALLET_FLAG_WRITE_MODE) | (mode << WALLET_WRITE_MODE_SHIFT);
    wallet_store_select(*idx);
    return wallet_store_save();
}

int wallet_store_replace_ntag_image(int idx, uint8_t *image)
{
    if (!sd_failed) {
        memcpy(cards[idx].mem, image, cards[idx].mem_len);
        free(image);
    }
    return wallet_store_save();
}

bool wallet_card_supports_write_mode(const wallet_card_t *card)
{
    return card && card->data_format == HAL_NFC_DATA_NTAG_PAGES;
}
hal_nfc_write_mode_t wallet_card_write_mode(const wallet_card_t *card)
{
    assert(wallet_card_supports_write_mode(card));
    return (card->flags & WALLET_FLAG_WRITE_MODE) >> WALLET_WRITE_MODE_SHIFT;
}
int wallet_store_set_write_mode(int idx, uint8_t mode)
{
    wallet_card_t *card = wallet_store_get(idx);
    uint8_t prior = card->flags;
    card->flags = (prior & ~WALLET_FLAG_WRITE_MODE) | (mode << WALLET_WRITE_MODE_SHIFT);
    if (wallet_store_save() == 0) return 0;
    card->flags = prior;
    return -1;
}

bool hal_nfc_ready(void) { return true; }
bool hal_nfc_emu_running(void) { return rf_running; }
void hal_nfc_deinit(void) { abort(); }
esp_err_t hal_nfc_emu_start(const hal_nfc_card_t *card)
{
    assert(!rf_running && card->mem_len <= sizeof(rf_image));
    if (selected == rf_start_failure_idx) {
        if (fail_sd_on_rf_start_failure) sd_failed = true;
        return ESP_ERR_INVALID_STATE;
    }
    rf_running = true;
    rf_mode = card->write_mode;
    rf_frozen = false;
    rf_dirty = false;
    ++rf_starts;
    rf_kind = card->kind;
    rf_image_len = card->mem_len;
    memcpy(rf_image, card->mem, rf_image_len);
    return ESP_OK;
}
esp_err_t hal_nfc_emu_stop(void)
{
    assert(rf_running);
    if (rf_mode == HAL_NFC_WRITE_PERSISTENT) assert(rf_frozen && !rf_dirty);
    rf_running = false;
    ++rf_stops;
    return ESP_OK;
}
esp_err_t hal_nfc_ntag_capture(uint8_t *image, uint16_t len, bool freeze, bool *changed)
{
    assert(rf_running && rf_mode == (changed ? HAL_NFC_WRITE_PERSISTENT : HAL_NFC_WRITE_TEMPORARY));
    assert(len == rf_image_len);
    rf_frozen |= freeze;
    if (!changed) {
        memcpy(image + 16, rf_image + 16, wallet_ndef_area_size(rf_kind));
        return ESP_OK;
    }
    *changed = rf_dirty;
    if (rf_dirty) {
        memcpy(image + 16, rf_image + 16, wallet_ndef_area_size(rf_kind));
        rf_dirty = false;
    }
    return ESP_OK;
}

esp_err_t hal_nfc_ntag_read_data_area(uint8_t *out, size_t capacity, size_t *length)
{
    size_t size = wallet_ndef_area_size(rf_kind);
    if (!rf_running || !size || capacity < size) return ESP_ERR_INVALID_STATE;
    memcpy(out, rf_image + 16, size);
    *length = size;
    return ESP_OK;
}

#include "wallet_runtime.inc"

static void reset(void)
{
    sess_free();
    memset(images[0], 0x11, sizeof(images[0]));
    memset(images[1], 0x22, sizeof(images[1]));
    memcpy(sd_images, images, sizeof(sd_images));
    memset(sd_flags, 0, sizeof(sd_flags));
    for (int i = 0; i < wallet_store_count(); ++i) {
        cards[i] = (wallet_card_t){
            .id = (uint8_t)(10 + i * 7), .kind = HAL_NFC_KIND_NTAG213,
            .data_format = HAL_NFC_DATA_NTAG_PAGES, .uid_len = 7,
            .uid = {4, 1, 2, 3, 4, 5, (uint8_t)i},
            .mem_len = 180, .mem = images[i],
        };
    }
    foreground_app = APP_ID_WALLET;
    selected = sd_selected = saves = rf_starts = rf_stops = 0;
    rf_start_failure_idx = -1;
    fail_sd_on_rf_start_failure = false;
    sd_failed = rf_running = false;
    now = 0;
    m_mode = WALLET_MODE_EMU;
    m_scan_state = WALLET_SCAN_FAIL;
    m_snapshot_pending = ui_queue_full = false;
    memset(&visible_snapshot, 0, sizeof(visible_snapshot));
    visible_message = 0;
    m_command_status = WST_OK;
    atomic_store(&m_scan_result, NULL);
    atomic_store(&m_scan_running, false);
    atomic_store(&m_scan_cancel, false);
    atomic_store(&m_emu_resync, false);
    atomic_store(&m_reader_task_result, -1);
    worker_fn = NULL;
    write_calls = 0;
    reader_active = false;
    reader_poll_result = ESP_OK;
    check_result = WALLET_NTAG_WRITE_OK;
    m_emu_id = -1;
    m_cfg_loaded = false;
    m_store_dirty = m_selection_pending = m_save_failed = m_sleep_prepared = false;
    app_wallet_emu_sync();
    assert(rf_mode == HAL_NFC_WRITE_READ_ONLY);
}

static bool reader_write(uint8_t value)
{
    assert(rf_running);
    if (rf_frozen || rf_mode == HAL_NFC_WRITE_READ_ONLY) return false;
    rf_image[16] = value;
    rf_dirty = true;
    return true;
}

static void ble_mode(int idx, uint8_t mode)
{
    const uint8_t request[] = {0x07, cards[idx].id, mode};
    app_wallet_on_ble_cmd(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, request, sizeof(request));
    assert(response_len == 3 && response[0] == WST_OK);
    assert(response[1] == cards[idx].id && response[2] == mode);
}

static void ble_select(int idx, uint8_t expected)
{
    const uint8_t request[] = {0x01, cards[idx].id};
    app_wallet_on_ble_cmd(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, request, sizeof(request));
    assert(response[0] == expected);
    if (expected == WST_OK) assert(response_len == 2 && response[1] == idx);
}

static void tick_at(TickType_t ms)
{
    now = ms;
    app_wallet_tick();
}

static void key_select(bool next)
{
    app_event_t event = { .type = APP_EVT_UI_MSG, .cmd = APP_UI_REQ_WALLET_CMD, .len = 1,
                          .payload = { next ? WALLET_CMD_NEXT : WALLET_CMD_PREV } };
    wallet_on_event(&event);
}

static void test_key_switch_save(void)
{
    reset();
    key_select(true);
    assert(rf_running && rf_image[16] == 0x22 && selected == 1);
    assert(saves == 0 && sd_selected == 0 && m_selection_pending);
    tick_at(100);
    key_select(false);
    assert(rf_image[16] == 0x11 && selected == 0 && saves == 0);
    tick_at(200);
    key_select(true);
    tick_at(499);
    assert(saves == 0 && sd_selected == 0);

    sd_failed = true;
    tick_at(500);
    assert(saves == 1 && m_save_failed && rf_image[16] == 0x22 && selected == 1);
    tick_at(1499);
    assert(saves == 1);
    sd_failed = false;
    tick_at(1500);
    assert(saves == 2 && sd_selected == 1 && !m_selection_pending && !m_save_failed);

    key_select(false);
    ble_select(0, WST_OK); /* A remote confirmation still waits for SD. */
    assert(saves == 3 && sd_selected == 0 && !m_selection_pending);
    key_select(true);
    assert(app_wallet_sleep_prepare());
    assert(saves == 4 && sd_selected == 1 && rf_mode == HAL_NFC_WRITE_READ_ONLY);

    reset();
    key_select(true);
    sd_failed = true;
    assert(app_wallet_sleep_prepare());
    assert(saves == 1 && sd_selected == 0 && m_save_failed);
    assert(rf_running && rf_image[16] == 0x22 && rf_mode == HAL_NFC_WRITE_READ_ONLY);
}

static void test_key_switch_keeps_last_persistent_write(void)
{
    reset();
    ble_mode(0, HAL_NFC_WRITE_PERSISTENT);
    assert(reader_write(0x59));
    int before = saves;
    sd_failed = true;
    key_select(true);
    assert(selected == 0 && m_command_status == WST_SAVE && rf_image[16] == 0x59);
    assert(sd_images[0][16] == 0x11 && !m_selection_pending && saves == before + 1);
    sd_failed = false;
    key_select(true);
    assert(selected == 1 && rf_image[16] == 0x22 && m_selection_pending);
    assert(sd_images[0][16] == 0x59 && sd_selected == 0 && saves == before + 2);

    rf_start_failure_idx = 0;
    key_select(false);
    assert(selected == 1 && rf_image[16] == 0x22 && m_command_status == WST_EMU_FAIL);
    tick_at(300);
    assert(saves == before + 3 && sd_selected == 1);
}

static void test_temporary(void)
{
    reset();
    assert(!reader_write(0x99));

    m_snap = (wallet_snapshot_t){.mode = WALLET_MODE_EMU, .can_set_write_mode = true, .card_id = cards[0].id};
    wallet_ui_on_key(INPUT_PRESS_SHORT);
    assert(ui_message.cmd == APP_UI_REQ_WALLET_CMD && ui_message.len == 2);
    wallet_on_event(&ui_message);
    assert(m_command_status == WST_OK && rf_mode == HAL_NFC_WRITE_TEMPORARY);
    assert(reader_write(0x33));

    /* Reader leaves and returns while the same emulation instance stays active. */
    int starts = rf_starts;
    app_wallet_emu_sync();
    app_wallet_leave();
    assert(rf_starts == starts && rf_image[16] == 0x33);
    ble_mode(1, HAL_NFC_WRITE_PERSISTENT);
    assert(rf_starts == starts && rf_image[16] == 0x33);
    assert(sd_images[0][16] == 0x11 && sd_flags[0] != sd_flags[1]);
    ble_select(1, WST_OK);
    assert(rf_image[16] == 0x22 && rf_mode == HAL_NFC_WRITE_PERSISTENT);
    wallet_on_event(&ui_message); /* stale UI selection still refers to the first card */
    assert(rf_mode == HAL_NFC_WRITE_PERSISTENT);
    ble_select(0, WST_OK);
    assert(rf_image[16] == 0x11 && rf_mode == HAL_NFC_WRITE_TEMPORARY);

    assert(reader_write(0x44));
    assert(app_wallet_sleep_prepare());
    assert(rf_image[16] == 0x11 && rf_mode == HAL_NFC_WRITE_READ_ONLY && !reader_write(0x55));
}

static void test_rejected_selection_restores_temporary_session(void)
{
    reset();
    ble_mode(0, HAL_NFC_WRITE_TEMPORARY);
    assert(reader_write(0x33));

    sd_failed = true;
    ble_select(1, WST_SAVE);
    assert(selected == 0 && sd_selected == 0 && !m_selection_pending);
    assert(rf_running && rf_image[16] == 0x33 && sd_images[0][16] == 0x11);

    sd_failed = false;
    rf_start_failure_idx = 1;
    ble_select(1, WST_EMU_FAIL);
    assert(selected == 0 && sd_selected == 0 && !m_selection_pending);
    assert(rf_running && rf_image[16] == 0x33 && sd_images[0][16] == 0x11);

    key_select(true);
    assert(m_command_status == WST_EMU_FAIL && selected == 0 && rf_image[16] == 0x33);
    assert(reader_write(0x44));

    fail_sd_on_rf_start_failure = true;
    ble_select(1, WST_EMU_FAIL);
    assert(selected == 0 && sd_selected == 1 && m_selection_pending && m_save_failed);
    assert(rf_running && rf_image[16] == 0x44 && sd_images[0][16] == 0x11);
    sd_failed = false;
    tick_at(1000);
    assert(sd_selected == 0 && !m_selection_pending && !m_save_failed);
    assert(rf_running && rf_image[16] == 0x44 && sd_images[0][16] == 0x11);

    rf_start_failure_idx = -1;
    ble_select(1, WST_OK);
    assert(selected == 1 && sd_selected == 1 && rf_image[16] == 0x22);
    ble_select(0, WST_OK);
    assert(rf_running && rf_image[16] == 0x11 && rf_mode == HAL_NFC_WRITE_TEMPORARY);

    assert(wallet_stop_emu());
    rf_start_failure_idx = 0;
    ble_select(0, WST_EMU_FAIL);
    assert(!rf_running && selected == 0 && sd_selected == 0);
}

static void test_persistent(void)
{
    reset();
    ble_mode(0, HAL_NFC_WRITE_PERSISTENT);
    foreground_app = 0;
    int before = saves;
    assert(reader_write(0x31));
    tick_at(50);
    assert(reader_write(0x32));
    tick_at(100);
    tick_at(399);
    assert(saves == before && sd_images[0][16] == 0x11);
    tick_at(400);
    assert(saves == before + 1 && sd_images[0][16] == 0x32);

    assert(reader_write(0x33));
    tick_at(450);
    sd_failed = true;
    tick_at(750);
    assert(saves == before + 2 && sd_images[0][16] == 0x32 && m_save_failed);
    tick_at(1749);
    assert(saves == before + 2);
    sd_failed = false;
    tick_at(1750);
    assert(saves == before + 3 && sd_images[0][16] == 0x33 && !m_save_failed);

    /* A pending write that has not reached app_tick is captured at cutover. */
    assert(reader_write(0x34));
    sd_failed = true;
    ble_select(1, WST_SAVE);
    assert(selected == 0 && rf_mode == HAL_NFC_WRITE_PERSISTENT && rf_image[16] == 0x34);
    assert(sd_images[0][16] == 0x33);
    sd_failed = false;
    assert(reader_write(0x35));
    ble_select(1, WST_OK);
    assert(sd_images[0][16] == 0x35 && rf_image[16] == 0x22);

    ble_select(0, WST_OK);
    assert(reader_write(0x36));
    sd_failed = true;
    assert(!app_wallet_sleep_prepare());
    assert(rf_image[16] == 0x36 && rf_mode == HAL_NFC_WRITE_PERSISTENT);
    assert(reader_write(0x37));
    sd_failed = false;
    assert(app_wallet_sleep_prepare());
    assert(sd_images[0][16] == 0x37 && rf_image[16] == 0x37);
    assert(rf_mode == HAL_NFC_WRITE_READ_ONLY && !reader_write(0x38));
}

static const uint8_t uri_record[] = {
    0xD1, 1, 12, 'U', 4, 'e', 'x', 'a', 'm', 'p', 'l', 'e', '.', 'c', 'o', 'm',
};
static const uint32_t uri_crc = 0x8FA7F5D9;
static const uint32_t edited_uri_crc = 0x990489BF;

static void ble_request(uint8_t ch, const uint8_t *request, uint8_t len, uint8_t status)
{
    response_len = 0;
    app_wallet_on_ble_cmd(ch, request, len);
    assert(response_ch == ch && response_len > 0 && response[0] == status);
}

static void test_rejected_mode_change_restores_temporary_session(void)
{
    reset();
    ble_mode(0, HAL_NFC_WRITE_TEMPORARY);
    assert(reader_write(0x33));

    sd_failed = true;
    const uint8_t request[] = {0x07, cards[0].id, HAL_NFC_WRITE_PERSISTENT};
    ble_request(BLE_FILM_TRANS_CH_NFC_WALLET_CTRL, request, sizeof(request), WST_SAVE);
    assert(response_len == 1 && wallet_card_write_mode(&cards[0]) == HAL_NFC_WRITE_TEMPORARY);
    assert(rf_running && rf_mode == HAL_NFC_WRITE_TEMPORARY && rf_image[16] == 0x33);
    assert(reader_write(0x44) && sd_images[0][16] == 0x11);

    sd_failed = false;
    ble_mode(0, HAL_NFC_WRITE_PERSISTENT);
    assert(rf_running && rf_mode == HAL_NFC_WRITE_PERSISTENT && rf_image[16] == 0x11);
    assert(sd_images[0][16] == 0x11);
}

static void upload_begin(int idx, uint8_t mode, uint16_t total, uint32_t crc, uint8_t status)
{
    uint8_t request[] = {
        cards[idx].kind, mode, 7, 0, 0x44, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
        (uint8_t)(total >> 8), (uint8_t)total,
        (uint8_t)(crc >> 24), (uint8_t)(crc >> 16), (uint8_t)(crc >> 8), (uint8_t)crc,
    };
    memcpy(request + 6, cards[idx].uid, 7);
    ble_request(0x63, request, sizeof(request), status);
    assert(response_len == (status == WST_OK ? 3 : 1));
    if (status == WST_OK) assert(response[1] == 0 && response[2] == 180);
}

static void upload_data(uint16_t offset, const uint8_t *data, uint8_t len,
                        uint8_t status, uint16_t received)
{
    uint8_t request[2 + 181] = { (uint8_t)(offset >> 8), (uint8_t)offset };
    assert(len <= sizeof(request) - 2);
    memcpy(request + 2, data, len);
    ble_request(0x64, request, (uint8_t)(len + 2), status);
    assert(response_len == 3 && get16be(response + 1) == received);
}

static void upload_commit(int idx, uint8_t status)
{
    ble_request(0x65, NULL, 0, status);
    if (status == WST_OK) {
        assert(response_len == 12 && response[1] == cards[idx].id);
        assert(response[2] == wallet_store_count() && response[3] == idx && response[4] == 7);
        assert(memcmp(response + 5, cards[idx].uid, response[4]) == 0);
        assert(selected == idx && m_emu_id == cards[idx].id && rf_running);
    } else {
        assert(response_len == 1);
    }
}

static void read_ndef(int idx, uint8_t source, uint16_t offset, uint8_t status)
{
    const uint8_t request[] = { 0x08, cards[idx].id, source, (uint8_t)(offset >> 8), (uint8_t)offset };
    ble_request(0x66, request, sizeof(request), status);
    if (status == WST_OK) {
        assert(response_len > 11 && response[1] == cards[idx].id && response[2] == source);
        assert(get16be(response + 3) == offset);
    } else {
        assert(response_len == 1);
    }
}

static void assert_fragment(uint16_t total, uint32_t crc, const uint8_t *bytes, size_t len)
{
    assert(response_len == 11 + len);
    assert(get16be(response + 5) == total);
    assert(get32be(response + 7) == crc);
    assert(memcmp(response + 11, bytes, len) == 0);
}

static void test_ndef_sources(void)
{
    reset();
    upload_begin(1, 3, sizeof(uri_record), uri_crc, WST_OK);
    upload_data(0, uri_record, sizeof(uri_record), WST_OK, sizeof(uri_record));
    upload_commit(1, WST_OK);
    assert(sd_images[1][12] == 0xE1 && sd_images[1][14] == 0x12);
    read_ndef(1, 0, 0, WST_OK);
    assert_fragment(sizeof(uri_record), uri_crc, uri_record, sizeof(uri_record));
    read_ndef(1, 0, sizeof(uri_record), WST_PARAM);
    read_ndef(1, 2, 0, WST_PARAM);

    uint8_t edited[sizeof(uri_record)];
    memcpy(edited, uri_record, sizeof(edited));
    memcpy(edited + sizeof(edited) - 3, "org", 3);

    ble_mode(1, HAL_NFC_WRITE_TEMPORARY);
    memcpy(rf_image + 18, edited, sizeof(edited));
    rf_dirty = true;
    int before = saves;
    read_ndef(1, 1, 0, WST_OK);
    assert_fragment(sizeof(edited), edited_uri_crc, edited, sizeof(edited));
    read_ndef(1, 0, 0, WST_OK);
    assert_fragment(sizeof(uri_record), uri_crc, uri_record, sizeof(uri_record));
    assert(rf_dirty && !m_store_dirty && saves == before);
    ble_select(0, WST_OK);
    read_ndef(1, 1, 0, WST_NO_SESSION);

    ble_select(1, WST_OK);
    ble_mode(1, HAL_NFC_WRITE_PERSISTENT);
    memcpy(rf_image + 18, edited, sizeof(edited));
    rf_dirty = true;
    before = saves;
    read_ndef(1, 1, 0, WST_OK);
    assert_fragment(sizeof(edited), edited_uri_crc, edited, sizeof(edited));
    assert(rf_dirty && !m_store_dirty && !rf_frozen && saves == before);

    sd_failed = true;
    read_ndef(1, 0, 0, WST_SAVE);
    assert(!rf_dirty && m_store_dirty && !rf_frozen && saves == before + 1);
    assert(memcmp(images[1] + 18, edited, sizeof(edited)) == 0);
    assert(memcmp(sd_images[1] + 18, uri_record, sizeof(uri_record)) == 0);
    sd_failed = false;
    read_ndef(1, 0, 0, WST_OK);
    assert_fragment(sizeof(edited), edited_uri_crc, edited, sizeof(edited));
    assert(!m_store_dirty && saves == before + 2);
    assert(memcmp(sd_images[1] + 18, edited, sizeof(edited)) == 0);

    cards[0].kind = HAL_NFC_KIND_M1_UID;
    cards[0].data_format = HAL_NFC_DATA_NONE;
    read_ndef(0, 0, 0, WST_PARAM);
    read_ndef(0, 1, 0, WST_PARAM);
    images[1][16] = 0x03;
    images[1][17] = 0;
    read_ndef(1, 0, 0, WST_NO_NDEF);
    images[1][17] = 0xFD;
    read_ndef(1, 0, 0, WST_BAD_NDEF);
}

static void test_ndef_upload_limits(void)
{
    reset();
    cards[1].kind = HAL_NFC_KIND_NTAG215;
    cards[1].mem_len = 540;
    uint8_t message[492] = { 0xC1, 1, 0, 0, 1, 0xE5, 'T', 2, 'e', 'n' };
    uint8_t *text = message + 10;
    const uint16_t text_len = sizeof(message) - 10;
    for (size_t i = 0; i < text_len; ++i) text[i] = (uint8_t)('A' + i % 26);
    const uint32_t text_crc = 0xD89D7C55;
    const uint32_t message_crc = 0x6E2A0DAF;
    const uint8_t malformed[] = { 0x51, 1, 1, 'U', 0 }; /* Missing MB. */
    const uint32_t malformed_crc = crc32_end(crc32_feed(crc32_begin(), malformed, sizeof(malformed)));

    upload_begin(0, 3, 143, 0, WST_PARAM);
    upload_begin(0, 3, 0, 0, WST_PARAM);
    upload_begin(1, 3, sizeof(malformed), malformed_crc, WST_OK);
    upload_data(0, malformed, sizeof(malformed), WST_OK, sizeof(malformed));
    upload_commit(1, WST_BAD_NDEF);
    assert(selected == 0 && saves == 0);

    upload_begin(1, 3, sizeof(uri_record), uri_crc ^ 1, WST_OK);
    upload_data(0, uri_record, sizeof(uri_record), WST_OK, sizeof(uri_record));
    upload_commit(1, WST_PARAM);
    assert(selected == 0 && saves == 0);

    upload_begin(1, 1, text_len + 1, 0, WST_PARAM);
    upload_begin(1, 1, text_len, text_crc, WST_OK);
    upload_data(1, text, 1, WST_PARAM, 0);
    upload_data(0, text, 181, WST_PARAM, 0);
    upload_data(0, text, 180, WST_OK, 180);
    upload_commit(1, WST_PARAM);
    upload_data(180, text + 180, 180, WST_OK, 360);
    upload_data(360, text + 360, (uint8_t)(text_len - 360), WST_OK, text_len);
    upload_commit(1, WST_OK);
    assert(sd_images[1][14] == 62);
    assert(memcmp(sd_images[1] + 16, (const uint8_t[]){ 3, 0xFF, 1, 0xEC }, 4) == 0);
    assert(memcmp(sd_images[1] + 20, message, sizeof(message)) == 0);

    for (uint16_t off = 0; off < sizeof(message); off += 176) {
        size_t remaining = sizeof(message) - off;
        read_ndef(1, 0, off, WST_OK);
        assert_fragment(sizeof(message), message_crc, message + off, remaining < 176 ? remaining : 176);
    }
    read_ndef(1, 1, sizeof(message) - 1, WST_OK);
    assert_fragment(sizeof(message), message_crc, message + sizeof(message) - 1, 1);
    read_ndef(1, 1, sizeof(message), WST_PARAM);
}

static void upload_backup(int idx, const uint8_t *payload, uint16_t len, uint8_t status)
{
    uint32_t crc = crc32_end(crc32_feed(crc32_begin(), payload, len));
    upload_begin(idx, WALLET_CONTENT_NDEF_BACKUP, len, crc, WST_OK);
    for (uint16_t off = 0; off < len; off += BLE_NFC_CHUNK_MAX) {
        uint16_t chunk = len - off;
        if (chunk > BLE_NFC_CHUNK_MAX) chunk = BLE_NFC_CHUNK_MAX;
        upload_data(off, payload + off, (uint8_t)chunk, WST_OK, off + chunk);
    }
    upload_commit(idx, status);
}

static void test_ndef_backup_restore(void)
{
    reset();
    cards[1].kind = HAL_NFC_KIND_NTAG216;
    cards[1].mem_len = 924;
    // The largest NTAG216 NDEF message contains a 6-byte Unknown record header.
    uint8_t payload[869] = { HAL_NFC_WRITE_TEMPORARY, 0xC5, 0, 0, 0, 3, 0x5E };
    upload_begin(1, WALLET_CONTENT_NDEF_BACKUP, sizeof(payload) + 1, 0, WST_PARAM);
    upload_begin(1, WALLET_CONTENT_NDEF_BACKUP, 1, 0, WST_PARAM);
    payload[0] = 3;
    upload_backup(1, payload, sizeof(payload), WST_PARAM);
    payload[0] = HAL_NFC_WRITE_TEMPORARY;
    payload[1] = 0x45; // Missing MB.
    upload_backup(1, payload, sizeof(payload), WST_BAD_NDEF);
    assert(rf_stops == 0 && saves == 0 && selected == 0);

    payload[1] = 0xC5;
    sd_failed = true;
    upload_backup(1, payload, sizeof(payload), WST_SAVE);
    assert(selected == 0 && sd_images[1][16] == 0x22);
    sd_failed = false;
    upload_backup(1, payload, sizeof(payload), WST_OK);
    assert(saves == 2 && rf_mode == HAL_NFC_WRITE_TEMPORARY);
    assert(sd_flags[1] == (HAL_NFC_WRITE_TEMPORARY << WALLET_WRITE_MODE_SHIFT));
    assert(memcmp(sd_images[1] + 20, payload + 1, sizeof(payload) - 1) == 0);
}

static void begin_ndef_edit(int idx, const uint8_t *message, uint16_t len, uint8_t status)
{
    uint32_t crc = crc32_end(crc32_feed(crc32_begin(), message, len));
    uint8_t request[16] = {
        cards[idx].kind, WALLET_CONTENT_NDEF_EDIT, cards[idx].id,
        0, 0, 0, 0, 0, 0, 0, (uint8_t)(len >> 8), (uint8_t)len,
        (uint8_t)(crc >> 24), (uint8_t)(crc >> 16), (uint8_t)(crc >> 8), (uint8_t)crc,
    };
    memcpy(&request[3], cards[idx].uid, 7);
    ble_request(0x63, request, sizeof(request), status);
    assert(response_len == (status == WST_OK ? 3 : 1));
}

static void test_replace_saved_ndef(void)
{
    reset();
    for (int idx = 0; idx < 2; ++idx) {
        memcpy(images[idx] + 12, (const uint8_t[]){0xE1, 0x10, 0x12, 0x00}, 4);
        memset(images[idx] + 16, 0, 144);
    }
    ble_mode(0, HAL_NFC_WRITE_TEMPORARY);
    assert(reader_write(0x33));
    int stops = rf_stops;

    begin_ndef_edit(1, uri_record, sizeof(uri_record), WST_OK);
    upload_data(0, uri_record, sizeof(uri_record), WST_OK, sizeof(uri_record));
    ++cards[1].uid[6];
    ble_request(0x65, NULL, 0, WST_NOTFOUND);
    --cards[1].uid[6];
    assert(rf_stops == stops && images[1][16] == 0);

    begin_ndef_edit(1, uri_record, sizeof(uri_record), WST_OK);
    upload_data(0, uri_record, sizeof(uri_record), WST_OK, sizeof(uri_record));
    ble_request(0x65, NULL, 0, WST_OK);
    assert(response[1] == cards[1].id && response[3] == 0 && selected == 0 && rf_stops == stops);
    assert(rf_image[16] == 0x33 && images[1][160] == 0x22);
    read_ndef(1, 0, 0, WST_OK);
    assert_fragment(sizeof(uri_record), uri_crc, uri_record, sizeof(uri_record));

    sd_failed = true;
    begin_ndef_edit(0, uri_record, sizeof(uri_record), WST_OK);
    upload_data(0, uri_record, sizeof(uri_record), WST_OK, sizeof(uri_record));
    ble_request(0x65, NULL, 0, WST_SAVE);
    assert(rf_running && rf_image[16] == 0x33 && images[0][16] == 0);
    sd_failed = false;

    rf_start_failure_idx = 0;
    begin_ndef_edit(0, uri_record, sizeof(uri_record), WST_OK);
    upload_data(0, uri_record, sizeof(uri_record), WST_OK, sizeof(uri_record));
    ble_request(0x65, NULL, 0, WST_EMU_FAIL);
    assert(!rf_running && selected == 0 && sd_images[0][16] == 3);
    rf_start_failure_idx = -1;

    int written = saves;
    begin_ndef_edit(0, uri_record, sizeof(uri_record), WST_OK);
    upload_data(0, uri_record, sizeof(uri_record), WST_OK, sizeof(uri_record));
    ble_request(0x65, NULL, 0, WST_OK);
    assert(saves == written && rf_running && rf_mode == HAL_NFC_WRITE_TEMPORARY && rf_image[16] == 3);
}

static void test_saved_preview_updates_after_commit(void)
{
    reset();
    const uint8_t cc[] = {0xE1, 0x10, 0x12, 0};
    const size_t area_size = 144;
    memcpy(images[0] + 12, cc, sizeof(cc));
    assert(wallet_ndef_write_text(images[0] + 16, area_size, (const uint8_t *)"Saved A", 7));
    memcpy(images[1] + 12, cc, sizeof(cc));
    assert(wallet_ndef_write_message(images[1] + 16, area_size, uri_record, sizeof(uri_record)));
    ble_mode(0, HAL_NFC_WRITE_TEMPORARY);
    assert(visible_snapshot.status[0] == '\0');
    assert(visible_snapshot.ndef_preview_kind == WALLET_NDEF_PREVIEW_TEXT);
    assert(strcmp(visible_snapshot.ndef_preview, "Saved A") == 0);

    assert(wallet_ndef_write_text(rf_image + 16, area_size, (const uint8_t *)"Temporary", 9));
    rf_dirty = true;
    tick_at(100);
    wallet_post_snapshot();
    assert(strcmp(visible_snapshot.ndef_preview, "Saved A") == 0);

    ble_mode(0, HAL_NFC_WRITE_PERSISTENT);
    assert(wallet_ndef_write_text(rf_image + 16, area_size, (const uint8_t *)"Saved B", 7));
    rf_dirty = true;
    tick_at(200);
    tick_at(499);
    assert(visible_message == APP_UI_MSG_WALLET_SNAP && strcmp(visible_snapshot.ndef_preview, "Saved A") == 0);

    sd_failed = true;
    tick_at(500);
    assert(visible_message == APP_UI_MSG_WALLET_STATUS && strcmp(visible_snapshot.status, "SD SAVE FAILED") == 0);
    assert(visible_snapshot.ndef_preview_kind == WALLET_NDEF_PREVIEW_OTHER);

    sd_failed = false;
    tick_at(1500);
    assert(visible_message == APP_UI_MSG_WALLET_STATUS && visible_snapshot.status[0] == '\0');
    assert(strcmp(visible_snapshot.ndef_preview, "Saved B") == 0);

    assert(wallet_ndef_write_text(rf_image + 16, area_size, (const uint8_t *)"Saved C", 7));
    rf_dirty = true;
    tick_at(1600);
    tick_at(1900);
    assert(visible_message == APP_UI_MSG_WALLET_STATUS && strcmp(visible_snapshot.ndef_preview, "Saved C") == 0);

    key_select(true);
    assert(visible_message == APP_UI_MSG_WALLET_SNAP && visible_snapshot.ndef_preview_kind == WALLET_NDEF_PREVIEW_URI);
    assert(strcmp(visible_snapshot.ndef_preview, "https://example.com") == 0);
}

static void test_status_row_avoids_duplicate_draw(void)
{
    m_snap = (wallet_snapshot_t){.ndef_preview_kind = WALLET_NDEF_PREVIEW_URI,
                                 .ndef_preview = "https://example.com/long-path"};
    m_status_text[0] = '\0';
    status_label = (status_label_t){.font = &status_font};
    wallet_show_emu_status();
    assert(status_label.font == &ui_font_wallet_name && status_label.updates == 1);
    assert(strncmp(status_label.text, "SAVED URL", 9) == 0);
    wallet_show_emu_status();
    assert(status_label.updates == 1); /* A truncated label is still the same preview. */

    snprintf(m_snap.status, sizeof(m_snap.status), "%s", "SD SAVE FAILED");
    wallet_show_emu_status();
    assert(status_label.font == &status_font && status_label.updates == 2);
    assert(strcmp(status_label.text, "SD SAVE FAILED") == 0);
}

static void test_scan_preview_snapshot(void)
{
    reset();
    m_mode = WALLET_MODE_COPY;
    m_scan_state = WALLET_SCAN_DONE;
    atomic_store(&m_scan_result, &cards[1]);
    memcpy(images[1] + 12, (const uint8_t[]){0xE1, 0x10, 0x12, 0}, 4);

    wallet_snapshot_t snap;
    const uint8_t text[] = "Hello Ark";
    assert(wallet_ndef_write_text(images[1] + 16, 144, text, sizeof(text) - 1));
    wallet_build_snapshot(&snap);
    assert(snap.ndef_result == WALLET_NDEF_OK && snap.ndef_preview_kind == WALLET_NDEF_PREVIEW_TEXT);
    assert(strcmp(snap.ndef_preview, "Hello Ark") == 0);
    assert(snap.copy_mem_len == 180 && saves == 0 && selected == 0);

    assert(wallet_ndef_write_message(images[1] + 16, 144, uri_record, sizeof(uri_record)));
    m_save_failed = true; /* A previous SD error must not replace the scan result. */
    wallet_build_snapshot(&snap);
    assert(snap.ndef_result == WALLET_NDEF_OK && snap.ndef_preview_kind == WALLET_NDEF_PREVIEW_URI);
    assert(strcmp(snap.ndef_preview, "https://example.com") == 0);

    images[1][14] = 0x13; /* CC exceeds the NTAG213 area. */
    wallet_build_snapshot(&snap);
    assert(snap.ndef_result == WALLET_NDEF_INVALID && snap.ndef_preview[0] == '\0');
    images[1][14] = 0x12;
    images[1][16] = 0xFE;
    wallet_build_snapshot(&snap);
    assert(snap.ndef_result == WALLET_NDEF_EMPTY && snap.ndef_preview[0] == '\0');
    assert(saves == 0 && selected == 0);
    atomic_store(&m_scan_result, NULL);
}

static void finish_reader_job(void)
{
    assert(worker_fn && reader_active);
    worker_fn(worker_arg);
    worker_fn = NULL;
    assert(!reader_active && !atomic_load(&m_scan_running));
}

static void test_scan_completion_and_cancel(void)
{
    reset();
    physical_tag = cards[1];
    tag_seen.uid_len = physical_tag.uid_len;

    wallet_start_read();
    app_wallet_tick();
    assert(m_scan_state == WALLET_SCAN_SCANNING && reader_active && !rf_running);
    finish_reader_job();
    assert(m_scan_state == WALLET_SCAN_SCANNING);
    ui_queue_full = true;
    tick_at(500);
    assert(m_scan_state == WALLET_SCAN_DONE && saves == 0 && !rf_running);
    assert(m_snapshot_pending && visible_snapshot.scan == WALLET_SCAN_SCANNING);
    assert(atomic_load(&m_scan_result)->id == physical_tag.id);
    ui_queue_full = false;
    tick_at(600);
    assert(m_scan_state == WALLET_SCAN_DONE && atomic_load(&m_reader_task_result) < 0);
    assert(!m_snapshot_pending && visible_snapshot.scan == WALLET_SCAN_DONE);
    wallet_back_to_emu();

    wallet_start_read();
    finish_reader_job();
    assert(wallet_on_back());
    tick_at(700);
    assert(m_mode == WALLET_MODE_EMU && !atomic_load(&m_scan_result) && rf_running);

    wallet_start_read();
    assert(wallet_on_back());
    finish_reader_job();
    tick_at(800);
    assert(m_mode == WALLET_MODE_EMU && !atomic_load(&m_scan_result) && rf_running);

    reader_poll_result = ESP_ERR_NOT_FOUND;
    wallet_start_read();
    finish_reader_job();
    app_wallet_tick();
    assert(m_scan_state == WALLET_SCAN_FAIL && !atomic_load(&m_scan_result));
    assert(wallet_on_back() && rf_running && saves == 0);
}

static void prepare_tag_write(void)
{
    assert(wallet_stop_emu());
    m_mode = WALLET_MODE_COPY;
    m_scan_state = WALLET_SCAN_DONE;
    memcpy(images[0] + 12, (const uint8_t[]){0xE1, 0x10, 0x12, 0}, 4);
    assert(wallet_ndef_write_text(images[0] + 16, 144, (const uint8_t *)"Write test", 10));
    memcpy(images[1] + 12, (const uint8_t[]){0xE1, 0x10, 0x12, 0, 0xFE}, 5);
    physical_tag = cards[1];
    memcpy(tag_seen.uid, physical_tag.uid, sizeof(physical_tag.uid));
    tag_seen.sak = 0;
    tag_seen.uid_len = 7;
    wallet_card_t *scan = malloc(sizeof(*scan));
    assert(scan);
    *scan = physical_tag;
    atomic_store(&m_scan_result, scan);
    wallet_build_snapshot(&m_snap);
    assert(m_snap.can_write_tag && m_snap.ndef_result == WALLET_NDEF_EMPTY);
    wallet_ui_on_key(INPUT_PRESS_DOWN);
    assert(ui_message.payload[0] == WALLET_CMD_ARM_TAG_WRITE);
    wallet_on_event(&ui_message);
}

static void test_physical_write_confirmation(void)
{
    reset();
    prepare_tag_write();
    assert(m_scan_state == WALLET_SCAN_WRITE_CONFIRM && m_tag_write && !reader_active && !worker_fn);
    assert(m_tag_write->ndef_len == 17);
    assert(wallet_on_back() && m_scan_state == WALLET_SCAN_DONE && !m_tag_write && write_calls == 0);

    wallet_ui_on_key(INPUT_PRESS_DOWN);
    wallet_on_event(&ui_message);
    wallet_ui_on_key(INPUT_PRESS_SHORT);
    wallet_on_event(&ui_message);
    assert(worker_fn && m_scan_state == WALLET_SCAN_WRITING && write_calls == 0 && reader_active);
    finish_reader_job();
    assert(!reader_active && !rf_running && m_scan_state == WALLET_SCAN_WRITING);
    tick_at(100);
    assert(m_scan_state == WALLET_SCAN_WRITE_OK && write_calls == 1 && rf_running && saves == 0);

    prepare_tag_write();
    ++tag_seen.uid[6];
    wallet_ui_on_key(INPUT_PRESS_SHORT);
    wallet_on_event(&ui_message);
    assert(worker_fn);
    finish_reader_job();
    tick_at(200);
    assert(m_scan_state == WALLET_SCAN_WRITE_FAIL && m_tag_write_result == WALLET_TAG_WRITE_CHANGED);
    assert(write_calls == 1 && !reader_active && rf_running && saves == 0);
}

int main(void)
{
    test_key_switch_save();
    test_key_switch_keeps_last_persistent_write();
    test_temporary();
    test_rejected_selection_restores_temporary_session();
    test_rejected_mode_change_restores_temporary_session();
    test_persistent();
    test_ndef_sources();
    test_ndef_upload_limits();
    test_ndef_backup_restore();
    test_replace_saved_ndef();
    test_saved_preview_updates_after_commit();
    test_status_row_avoids_duplicate_draw();
    test_scan_preview_snapshot();
    test_scan_completion_and_cancel();
    test_physical_write_confirmation();
    puts("Wallet NTAG mode lifecycle and BLE NDEF integration passed");
    return 0;
}
