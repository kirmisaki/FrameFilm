# 复用经典固件的服务层源码（BLE / 文件 / 显示 / OTA / 参数 / 监控 / WiFi）。
get_filename_component(BLUINK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
get_filename_component(CLASSIC_ROOT "${BLUINK_ROOT}/../frame_film" ABSOLUTE)
set(CLASSIC_SERVICE "${CLASSIC_ROOT}/components/film_service")

set(srcs)
foreach(name init ble ble_gatts log ota param monitor file film wifi)
    list(APPEND srcs "${CLASSIC_SERVICE}/src/service_${name}.c")
endforeach()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "${CLASSIC_SERVICE}/inc"
                       REQUIRES film_hal film_sys bt nvs_flash app_update esp_wifi esp_netif esp_http_client json)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -include "${BLUINK_ROOT}/components/film_hal/inc/bluink_board.h")

# 本板默认不自动休眠
target_compile_definitions(${COMPONENT_LIB} PRIVATE SYS_DEFAULT_SLEEP_MODE=0)
