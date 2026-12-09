"""Build and run the NTAG test against the production command handler."""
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
    "driver/gpio.h": "typedef int gpio_num_t;",
    "driver/spi_master.h": "typedef int spi_host_device_t; typedef void *spi_device_handle_t;",
    "esp_err.h": """
        typedef int esp_err_t;
        enum { ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_SIZE };
    """,
    "esp_log.h": """
        #include <stdio.h>
        #define ESP_LOGI(tag, ...) do { (void)(tag); if (0) printf(__VA_ARGS__); } while (0)
        #define ESP_LOGD(tag, ...) ESP_LOGI(tag, __VA_ARGS__)
    """,
    "freertos/FreeRTOS.h": "typedef unsigned UBaseType_t; typedef int BaseType_t;",
    "freertos/task.h": "typedef void *TaskHandle_t;",
    "freertos/semphr.h": "typedef void *SemaphoreHandle_t;",
    "soc/spi_struct.h": "typedef struct spi_dev spi_dev_t;",
}
with tempfile.TemporaryDirectory() as directory:
    build = Path(directory)
    for name, contents in stubs.items():
        stub = build / name
        stub.parent.mkdir(parents=True, exist_ok=True)
        stub.write_text(f"#pragma once\n{contents}\n", encoding="utf-8")
    exe = build / ("test_ntag.exe" if os.name == "nt" else "test_ntag")
    subprocess.run(
        [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
         "-I", str(build), "-I", str(library / "include"), "-I", str(library / "src"),
         str(library / "src" / "st25r3916_ntag.c"), str(tests / "test_ntag.c"),
         "-o", str(exe)],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
