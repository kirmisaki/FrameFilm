# NFC 无源墨水屏探针：最小验证工程
# 复用 frame_film_ark 的 ST25R3916 库（不修改、不依赖主固件）
cmake_minimum_required(VERSION 3.16)

set(IDF_TARGET "esp32s3")
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/frame_film_ark/components/film_libs")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nfc_epd_probe)
