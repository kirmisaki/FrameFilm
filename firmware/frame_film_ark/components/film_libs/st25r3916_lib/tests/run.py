"""Build and run the host NTAG emulation, reader, and PICC sleep tests."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


tests = Path(__file__).resolve().parent
library = tests.parent
compiler = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang")
if not compiler:
    raise SystemExit("Set CC to a C compiler or install clang.")

stubs = {
    "driver/gpio.h": "typedef int gpio_num_t;\n#define GPIO_NUM_NC -1",
    "driver/spi_master.h": "typedef int spi_host_device_t; typedef void *spi_device_handle_t;",
    "esp_err.h": """
        typedef int esp_err_t;
        enum { ESP_OK, ESP_FAIL, ESP_ERR_INVALID_ARG, ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_SIZE,
               ESP_ERR_TIMEOUT, ESP_ERR_INVALID_RESPONSE, ESP_ERR_NOT_FOUND, ESP_ERR_NOT_ALLOWED,
               ESP_ERR_NOT_FINISHED };
        const char *esp_err_to_name(esp_err_t err);
    """,
    "esp_log.h": """
        #include <stdio.h>
        #define ESP_LOGI(tag, ...) do { (void)(tag); if (0) printf(__VA_ARGS__); } while (0)
        #define ESP_LOGD(tag, ...) ESP_LOGI(tag, __VA_ARGS__)
        #define ESP_LOGE(tag, ...) ESP_LOGI(tag, __VA_ARGS__)
    """,
    "esp_timer.h": "#include <stdint.h>\nint64_t esp_timer_get_time(void);",
    "freertos/FreeRTOS.h": """
        typedef unsigned UBaseType_t;
        typedef int BaseType_t;
        #define pdMS_TO_TICKS(ms) (ms)
    """,
    "freertos/task.h": """
        typedef void *TaskHandle_t;
        void vTaskDelay(unsigned ticks);
        void vTaskDelete(TaskHandle_t task);
    """,
    "freertos/semphr.h": """
        typedef void *SemaphoreHandle_t;
        int xSemaphoreGive(SemaphoreHandle_t sem);
        int xSemaphoreTake(SemaphoreHandle_t sem, unsigned timeout);
    """,
    "soc/spi_struct.h": "typedef struct spi_dev spi_dev_t;",
}
with tempfile.TemporaryDirectory() as directory:
    build = Path(directory)
    for name, contents in stubs.items():
        stub = build / name
        stub.parent.mkdir(parents=True, exist_ok=True)
        stub.write_text(f"#pragma once\n{contents}\n", encoding="utf-8")
    # Compile the production worker and sleep functions with the non-RF dependencies mocked.
    picc = (library / "src" / "st25r3916_picc.c").read_text(encoding="utf-8")
    (build / "picc_sleep_impl.h").write_text(
        picc[picc.index("static void picc_task("):picc.index("esp_err_t st25r_picc_begin(")]
        + picc[picc.index("static esp_err_t picc_wakeup_status("):
               picc.index("esp_err_t st25r_picc_set_card(")],
        encoding="utf-8",
    )
    for name, source in [
        ("test_ntag", "st25r3916_ntag.c"),
        ("test_ntag_reader", "st25r3916_pcd.c"),
        ("test_picc_sleep", None),
    ]:
        exe = build / (name + (".exe" if os.name == "nt" else ""))
        subprocess.run(
            [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-I", str(build), "-I", str(library / "include"), "-I", str(library / "src"),
             *([str(library / "src" / source)] if source else []), str(tests / (name + ".c")),
             "-o", str(exe)],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
