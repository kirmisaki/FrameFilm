/* Startup scheduler collaborators; production lifecycle/event functions are injected by run.py. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#define APP_SLEEP_STOP_CMD 0xfffffffeu
#define APP_QUEUE_LENGTH 16
#define APP_QUEUE_ITEM_SIZE 64
#define APP_TICK_MS 100
#define APP_TASK_NAME "host"
#define APP_TASK_STACK 4096
#define APP_TASK_PRIO 5
#define APP_MANAGER_TAG "host"
#define SYS_APP_SWITCH_MODE 2
#define SYS_APP_SWITCH_FULL 2
#define SYS_NFC_ENABLE 1
#define HAL_NFC_WAKE_ENABLE 1
#define SYS_UI_ENABLE 1
#define APP_INIT_TAG "host"
#define APP_SWITCH_MODE_FULL 2
#define APP_BOOT_PAGE_SHOW 1
#define SYS_EVT_ANY 0xffff
#define SYS_EVT_BLE_APP_CMD 1
#define BLE_FILM_TRANS_CH_CTRL_APP_SWITCH 0x4b
#define BLE_FILM_TRANS_CH_CTRL_KEY_INJECT 0x4e
#define BLE_FILM_TRANS_CH_CTRL_ANIM_PLAY 0x4f
#define BLE_FILM_TRANS_CH_CTRL_SETTINGS 0x62
#define BLE_FILM_TRANS_CH_NFC_CARD_BEGIN 0x63
#define BLE_FILM_TRANS_CH_NFC_COVER_COMMIT 0x69
#define BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET 0x6f
#define APP_PARAM_GET_BUF_MAX 60
#define APP_UI_REQ_BOOT_DONE 4
#define INPUT_PRESS_SHORT 1
#define UI_CALIB_FRAME 0
#define pdTRUE 1
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define sys_loge(...) ((void)0)
#define sys_logw(...) ((void)0)
#define sys_logi(...) ((void)0)
enum { APP_ID_IMAGE, APP_ID_TEMPLATE, APP_ID_ANIMATION, APP_ID_CLOCK, APP_ID_MENU,
       APP_ID_SETTINGS, APP_ID_PASS, APP_ID_WALLET, APP_ID_TAMAGO, APP_ID_MAX };
enum { APP_LAYER_UI=1, HAL_PWR_WAKE_NFC=1, SD_MOUNT=1 };
enum {APP_EVT_INPUT,APP_EVT_TIMER,APP_EVT_SWITCH,APP_EVT_SYS,APP_EVT_BOOT,APP_EVT_UI_MSG};
enum {APP_INPUT_CONSUMED,APP_INPUT_PASS};
typedef int app_id_t; typedef int input_press_type_t;
typedef struct {int type,input;uint32_t cmd;void *data;uint8_t payload[64],len;} app_event_t;
typedef struct {int id,layer,tick_ms,sleep_face; void (*on_enter)(void);void (*on_exit)(void);void (*on_tick)(void);void (*on_event)(const app_event_t*);} app_entry_t;
typedef struct {int dummy;} app_ui_ops_t;
static const app_entry_t *m_app_registry[APP_ID_MAX];
static int m_app_running,m_current_app,m_boot_page,m_sleep_page,m_boot_ui_shown,m_boot_next_app,m_boot_evt_pending;
static int m_menu_sel,m_last_guest_app,m_tick_acc_ms,m_switch_mode;
static atomic_bool m_sleep_stopped,m_sleep_stop_sent;
static void *m_app_queue_hdl,*m_app_timer,*m_app_task_hdl;
static int enters,events,switches,ui_pages;
static app_event_t queued_switch;
static void app_handle_event(const app_event_t*);
static void app_manager_boot_end(void);
static int app_state_save(void){return 0;}
static int ui_core_stop_for_sleep(void){return 0;}
static int app_sleep_keeps_screen(void){return 0;}
static void app_sleep_present(int a,int b){(void)a;(void)b;}
static int app_do_switch_target(int id,const char *f){(void)id;(void)f;return 0;}
static void app_do_switch(int id){switches++;m_current_app=id;m_boot_page=0;m_app_running=1;}
static void service_ble_send_resp(int a,void*b,int c){(void)a;(void)b;(void)c;}
static int app_param_ch_route(int a,const void*b,int c){(void)a;(void)b;(void)c;return 0;}
static int app_manager_process_input(int a){(void)a;return APP_INPUT_PASS;}
static int app_is_ui_layer(int id){return id==APP_ID_MENU;}
static void ui_core_post_key(int a){(void)a;}
static bool app_wants_sys_event(const app_entry_t *a,int id){(void)id;return a!=NULL;}
static void app_input_dispatch(int a){(void)a;}
static int ble_key_to_press(int a){return a;}
static void app_manager_boot_mark(void){m_boot_evt_pending=1;}
static void ui_core_page_enter(int id,const app_ui_ops_t *ops){(void)id;(void)ops;assert(m_boot_page && m_boot_ui_shown);ui_pages++;}
static void app_manager_switch(int id){queued_switch=(app_event_t){.type=APP_EVT_SWITCH,.data=(void*)(uintptr_t)id};}
static void *xQueueCreate(int a,int b){(void)a;(void)b;return (void*)1;}
static int sys_event_subscribe(int a,void*b,void*c){(void)a;(void)b;(void)c;assert(m_boot_page);return 1;}
static void *app_manager_on_sys_event;
static void app_timer_callback(void){}
static void app_task_handle(void){}
static void *xTimerCreate(const char*a,int b,int c,void*d,void(*e)(void)){(void)a;(void)b;(void)c;(void)d;(void)e;return (void*)1;}
static void xTimerStart(void*a,int b){(void)a;(void)b;assert(m_boot_page);}
static int xTaskCreate(void(*a)(void),const char*b,int c,void*d,int e,void**f){(void)a;(void)b;(void)c;(void)d;(void)e;*f=(void*)1;assert(m_boot_page);return 1;}
static int app_switch_effective_mode(void){return 2;}
static int app_render_has_app_menu(void){return 1;}
static void image_enter(void){enters++;}
static void image_event(const app_event_t*e){(void)e;events++;}

static const app_entry_t g_app_image_entry = {.id = APP_ID_IMAGE};
static const app_entry_t g_app_template_entry = {.id = APP_ID_TEMPLATE};
static const app_entry_t g_app_animation_entry = {.id = APP_ID_ANIMATION};
static const app_entry_t g_app_clock_entry = {.id = APP_ID_CLOCK};
static const app_entry_t g_app_menu_entry = {.id = APP_ID_MENU};
static const app_entry_t g_app_settings_entry = {.id = APP_ID_SETTINGS};
static const app_entry_t g_app_pass_entry = {.id = APP_ID_PASS};
static const app_entry_t g_app_wallet_entry = {.id = APP_ID_WALLET};
static const app_entry_t g_app_tamago_entry = {.id = APP_ID_TAMAGO};

static bool startup_nfc_ready, startup_ui_ready, startup_sd_ready;
static int startup_wake, startup_syncs, startup_boot_pages;
static app_id_t startup_target;
static struct { int boot_page; } startup_cfg;

static void app_wallet_emu_sync(void)
{
    assert(m_app_task_hdl == NULL);
    startup_syncs++;
}
static void app_wallet_tick(void) {}
static bool app_wallet_sleep_prepare(void) { return true; }
static void app_wallet_on_ble_cmd(uint8_t ch, const uint8_t *data, uint8_t len) { (void)ch; (void)data; (void)len; }
static uint8_t app_anim_play_by_name(const char *name) { (void)name; return 0; }
static void app_settings_ble_set(const uint8_t *data, uint8_t len) { (void)data; (void)len; }
static uint8_t app_settings_ble_get(uint8_t *out, uint8_t len) { (void)out; (void)len; return 0; }
static bool hal_nfc_ready(void) { return startup_nfc_ready; }
static int hal_sd_get_status(void) { return startup_sd_ready ? SD_MOUNT : 0; }
static int hal_pwr_get_wakeup_cause(void) { return startup_wake; }
static int ui_core_init(void) { assert(startup_syncs == startup_sd_ready); return startup_ui_ready ? 0 : -1; }
static bool ui_core_is_ready(void) { return startup_ui_ready; }
static bool app_manager_prepare_sleep(void) { return true; }
static void service_monitor_set_sleep_prepare_cb(bool (*cb)(void)) { (void)cb; }
static uint8_t app_init_ble_app_id_get(void) { return 0; }
static void service_ble_set_app_id_get_cb(uint8_t (*cb)(void)) { (void)cb; }
static void app_init_register_inputs(void) {}
static void app_boot_cfg_init(void) {}
static void app_settings_init(void) {}
#define app_boot_cfg_get() (&startup_cfg)
static app_id_t app_boot_cfg_resolve_target(void) { return startup_target; }
static void app_init_boot_start(app_id_t target) { startup_boot_pages++; app_manager_switch(target); }
static int app_manager_get_switch_mode(void) { return m_switch_mode; }
static void app_manager_register(const app_entry_t *entry) { m_app_registry[entry->id] = entry; }
static bool app_manager_is_registered(app_id_t id) { return m_app_registry[id] != NULL; }
