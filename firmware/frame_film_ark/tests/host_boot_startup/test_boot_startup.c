/* Dispatch the observed pre-config list and the BOOT_DONE-to-SWITCH interleaving. */

static void test_firmware_startup(int wake, bool nfc_ready, bool ui_ready, bool sd_ready,
                                 app_id_t configured, int show_boot,
                                 app_id_t expected, int expected_boot_pages)
{
    m_app_queue_hdl = m_app_task_hdl = NULL;
    memset(m_app_registry, 0, sizeof(m_app_registry));
    memset(&queued_switch, 0, sizeof(queued_switch));
    startup_wake = wake;
    startup_nfc_ready = nfc_ready;
    startup_ui_ready = ui_ready;
    startup_sd_ready = sd_ready;
    startup_target = configured;
    startup_cfg.boot_page = show_boot;
    startup_syncs = startup_boot_pages = 0;

    film_app_init();

    assert(startup_syncs == sd_ready && startup_boot_pages == expected_boot_pages);
    assert(queued_switch.type == APP_EVT_SWITCH && (uintptr_t)queued_switch.data == (uintptr_t)expected);
}

int main(void){
 app_manager_init();
 app_entry_t image={.on_enter=image_enter,.on_event=image_event};
 m_app_registry[APP_ID_IMAGE]=&image;
 app_event_t list={.type=APP_EVT_SYS,.cmd=123};
 app_handle_event(&list);
 assert(enters==0 && events==0);
 app_ui_ops_t ops={0};
 app_manager_boot_show(&ops,APP_ID_MENU);
 assert(ui_pages==1);
 app_handle_event(&list);
 assert(enters==0 && events==0);
 app_event_t done={.type=APP_EVT_UI_MSG,.cmd=APP_UI_REQ_BOOT_DONE};
 app_handle_event(&done);
 assert(m_boot_page && switches==0);
 app_handle_event(&list);
 assert(enters==0 && events==0);
 app_handle_event(&queued_switch);
 assert(switches==1 && !m_boot_page && m_current_app==APP_ID_MENU);
 m_boot_page=1;m_current_app=APP_ID_IMAGE;m_app_running=0;
 app_event_t direct={.type=APP_EVT_SWITCH,.data=(void*)(uintptr_t)APP_ID_IMAGE};
 app_handle_event(&direct);
 assert(switches==2 && !m_boot_page);
 test_firmware_startup(0, true, true, true, APP_ID_IMAGE, 0, APP_ID_IMAGE, 0);
 test_firmware_startup(0, true, true, false, APP_ID_IMAGE, 0, APP_ID_IMAGE, 0);
 test_firmware_startup(HAL_PWR_WAKE_NFC, true, true, true, APP_ID_IMAGE, 1, APP_ID_WALLET, 0);
 test_firmware_startup(HAL_PWR_WAKE_NFC, false, true, true, APP_ID_IMAGE, 1, APP_ID_IMAGE, 1);
 test_firmware_startup(HAL_PWR_WAKE_NFC, false, true, true, APP_ID_WALLET, 0, APP_ID_MENU, 0);
 test_firmware_startup(HAL_PWR_WAKE_NFC, true, false, true, APP_ID_WALLET, 1, APP_ID_IMAGE, 0);
 puts("PASS: startup gating, NFC restored before UI, and NFC wake fallback");
}
