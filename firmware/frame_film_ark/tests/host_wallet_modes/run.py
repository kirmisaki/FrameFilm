"""Run wallet lifecycle and UI/BLE dispatch with fake RF, SD, and clock."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ARK = HERE.parents[1]
APP = ARK / "components/film_app"
WALLET = APP / "apps/wallet"
FUNCTIONS = """
wallet_index_for_id wallet_cfg_load app_wallet_nfc_enabled wallet_schedule_save wallet_capture wallet_save_completed wallet_flush
wallet_end_emu wallet_stop_emu wallet_backup_temporary wallet_type_name wallet_card_to_hal wallet_start_emu
wallet_mode_allows_emu wallet_can_start_emu app_wallet_emu_sync app_wallet_emu_active wallet_card_ndef_area wallet_preview_ndef wallet_saved_ndef wallet_build_snapshot wallet_post_snapshot wallet_post_emu_status
wallet_cancel_scan wallet_take_pending wallet_tag_write_finished wallet_arm_tag_write wallet_tag_write_task wallet_start_tag_write
wallet_scan_task wallet_start_read wallet_back_to_emu wallet_on_scan_done
wallet_select wallet_set_write_mode wallet_next_prev app_wallet_tick wallet_on_event wallet_on_back
app_wallet_leave app_wallet_sleep_prepare wallet_ui_on_key
wallet_show_emu_status
crc32_begin crc32_feed crc32_end get16be get32be sess_free sess_expire resp
wallet_status_from_store wallet_edit_target ble_card_edit_begin ble_card_begin ble_card_data build_ndef_ntag
wallet_replace_saved_ndef wallet_respond_card_commit ble_card_commit
wallet_ndef_chunk wallet_export_ndef ble_wallet_ctrl app_wallet_on_ble_cmd
""".split()
GLOBALS = """
m_mode m_scan_state m_scan_cancel m_emu_resync m_scan_result m_scan_running m_snap m_snapshot_pending m_command_status m_status_text
m_cfg m_cfg_loaded m_emu_id m_emu_write_mode m_store_dirty m_selection_pending m_save_failed m_sleep_prepared
m_dirty_since m_last_write m_last_save_attempt m_sess m_tag_write_result m_reader_task_result m_tag_write
""".split()


def extract(source, pattern, filename="app_wallet.c"):
    match = re.search(pattern, source, re.MULTILINE)
    if match is None:
        raise ValueError(f"Missing production definition matching {pattern}")
    return f'#line {source.count(chr(10), 0, match.start()) + 1} "{filename}"\n{match[0]}'


def extract_function(source, name, filename="app_wallet.c"):
    pattern = rf"^[A-Za-z_][^\n;{{}}]*\b{name}\([^;{{}}]*\)\s*\{{(?:[^\r\n]*\}}$|[\s\S]*?^\}})"
    return extract(source, pattern, filename)


def main():
    compiler = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang")
    if compiler is None:
        raise SystemExit("Set CC to a C compiler or install clang.")
    source = (WALLET / "app_wallet.c").read_text(encoding="utf-8")
    store = (WALLET / "app_wallet_store.c").read_text(encoding="utf-8")
    ble = (ARK / "components/film_service/inc/service_ble.h").read_text(encoding="utf-8")
    definitions = r"^#define (?:WALLET_(?:TAG|CFG_VER|MODE_|SCAN_|CMD_|CONTENT_|NDEF_CHUNK)|WST_|APP_UI_(?:REQ|MSG)_WALLET_)[^\n]+"
    declarations = re.findall(definitions, source, re.MULTILINE)
    declarations.extend(re.findall(r"^#define (?:BLE_FILM_TRANS_CH_NFC_|BLE_NFC_CHUNK_MAX)[^\n]+", ble, re.MULTILINE))
    for name in ("wallet_snapshot_t", "wallet_cfg_t", "wallet_ble_sess_t", "wallet_tag_write_t"):
        declarations.append(extract(source, rf"^typedef struct \{{[^}}]+\}} {name};"))
    declarations.append(extract(source, r"^typedef enum \{[^}]+\} wallet_scan_status_t;"))
    declarations.extend(extract(source, rf"^static [^\n;]+\b{name}\b[^\n;]*;") for name in GLOBALS)
    functions = [extract_function(store, "wallet_card_image_size", "app_wallet_store.c")]
    functions.extend(extract_function(source, name) for name in FUNCTIONS)

    with tempfile.TemporaryDirectory(prefix="framefilm-wallet-modes-") as directory:
        work = Path(directory)
        for name in ("driver/gpio.h", "driver/spi_master.h", "sys_cfg.h", "esp_err.h"):
            stub = work / name
            stub.parent.mkdir(parents=True, exist_ok=True)
            stub.touch()
        (work / "wallet_definitions.inc").write_text("\n\n".join(declarations), encoding="utf-8")
        (work / "wallet_runtime.inc").write_text("\n\n".join(functions), encoding="utf-8")
        binary = work / ("wallet_modes.exe" if os.name == "nt" else "wallet_modes")
        subprocess.run([
            compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(work),
            "-I", str(WALLET), "-I", str(ARK / "components/film_hal/inc"),
            str(HERE / "test_wallet_modes.c"), str(WALLET / "wallet_ndef.c"), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
