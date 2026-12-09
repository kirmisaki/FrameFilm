#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int esp_err_t;
#include "app_wallet_store.h"

typedef uint32_t TickType_t;
typedef enum { INPUT_PRESS_UP, INPUT_PRESS_DOWN, INPUT_PRESS_SHORT } input_press_type_t;
typedef struct {
    int type;
    uint32_t cmd;
    uint8_t len;
    uint8_t payload[4];
} app_event_t;

enum { ESP_OK, ESP_ERR_INVALID_STATE };
enum { APP_ID_WALLET = 1, APP_EVT_UI_MSG, APP_EVT_SYS, SYS_EVT_NFC_SCAN_DONE };
#define SERVICE_PARAM_APP_ID_NFC_CFG 8
#define pdMS_TO_TICKS(ms) (ms)
#define sys_logi(...) ((void)0)
#define sys_logw(...) ((void)0)

static TickType_t now;
static int foreground_app;
static int selected;
static int saves;
static bool sd_failed;
static uint8_t images[2][180];
static uint8_t sd_images[2][180];
static uint8_t sd_flags[2];
static wallet_card_t cards[2];
static bool rf_running;
static bool rf_dirty;
static bool rf_frozen;
static int rf_starts;
static int rf_stops;
static hal_nfc_write_mode_t rf_mode;
static uint8_t rf_image[180];
static uint8_t response[192];
static uint8_t response_len;
static app_event_t ui_message;

static TickType_t xTaskGetTickCount(void) { return now; }
static int app_manager_get_current(void) { return foreground_app; }
static int service_param_app_load(int id, void *data, uint16_t len, int ver)
{
    (void)id; (void)data; (void)len; (void)ver;
    return -1;
}
static void app_shell_on_event(const app_event_t *event) { (void)event; }
static void wallet_post_snapshot(void) {}
static void wallet_free_card(wallet_card_t *card) { free(card); }
static void wallet_back_to_emu(void) { abort(); }
static void wallet_commit_pending(void) { abort(); }
static void wallet_start_read(void) { abort(); }
static void wallet_on_scan_done(uint8_t status) { (void)status; abort(); }
static void sess_expire(void) {}
static void ble_card_begin(const uint8_t *data, uint8_t len) { (void)data; (void)len; abort(); }
static void ble_card_data(const uint8_t *data, uint8_t len) { (void)data; (void)len; abort(); }
static void ble_card_commit(void) { abort(); }
static void ble_cover_begin(const uint8_t *data, uint8_t len) { (void)data; (void)len; abort(); }
static void ble_cover_data(const uint8_t *data, uint8_t len) { (void)data; (void)len; abort(); }
static void ble_cover_commit(void) { abort(); }
static void service_ble_send_resp(uint8_t ch, const uint8_t *data, uint8_t len)
{
    assert(ch == 0x66 && len <= sizeof(response));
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
int wallet_store_save(void)
{
    ++saves;
    if (sd_failed) return -1;
    memcpy(sd_images, images, sizeof(sd_images));
    for (int i = 0; i < wallet_store_count(); ++i) sd_flags[i] = cards[i].flags;
    return 0;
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
    assert(!rf_running && card->mem_len == sizeof(rf_image));
    rf_running = true;
    rf_mode = card->write_mode;
    rf_frozen = false;
    rf_dirty = false;
    ++rf_starts;
    memcpy(rf_image, card->mem, sizeof(rf_image));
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
    assert(rf_running && rf_mode == HAL_NFC_WRITE_PERSISTENT);
    assert(len == sizeof(rf_image));
    rf_frozen |= freeze;
    *changed = rf_dirty;
    if (rf_dirty) {
        memcpy(image + 16, rf_image + 16, 144);
        rf_dirty = false;
    }
    return ESP_OK;
}

#include "wallet_runtime.inc"

static void reset(void)
{
    memset(images[0], 0x11, sizeof(images[0]));
    memset(images[1], 0x22, sizeof(images[1]));
    memcpy(sd_images, images, sizeof(sd_images));
    memset(sd_flags, 0, sizeof(sd_flags));
    for (int i = 0; i < wallet_store_count(); ++i) {
        cards[i] = (wallet_card_t){
            .id = (uint8_t)(10 + i * 7), .kind = HAL_NFC_KIND_NTAG213,
            .data_format = HAL_NFC_DATA_NTAG_PAGES, .uid_len = 7,
            .mem_len = sizeof(images[i]), .mem = images[i],
        };
    }
    foreground_app = APP_ID_WALLET;
    selected = saves = rf_starts = rf_stops = 0;
    sd_failed = rf_running = false;
    now = 0;
    m_emu_id = -1;
    m_cfg_loaded = false;
    m_store_dirty = m_save_failed = m_sleep_prepared = false;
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

int main(void)
{
    test_temporary();
    test_persistent();
    puts("Wallet NTAG mode dispatch and lifecycle passed");
    return 0;
}
