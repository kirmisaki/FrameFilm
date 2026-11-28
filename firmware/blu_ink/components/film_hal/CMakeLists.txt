# blu-ink 板级 HAL：复用经典固件的 hal_init / hal_epd_370，替换其它外设实现。
get_filename_component(BLUINK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
get_filename_component(CLASSIC_ROOT "${BLUINK_ROOT}/../frame_film" ABSOLUTE)
set(CLASSIC_HAL "${CLASSIC_ROOT}/components/film_hal")

set(srcs "bluink_hal.c"
         "bluink_storage.c"
         "${CLASSIC_HAL}/src/hal_init.c"
         "${CLASSIC_HAL}/src/hal_epd_370.c")

set(requires film_sys driver fatfs esp_adc button led_strip spi_flash wear_levelling esp_partition)

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "inc" "${CLASSIC_HAL}/inc"
                       REQUIRES ${requires})

# 强制预包含板级头：它预占 __SYS_CFG_H__ 与 __HAL_EPD_H__，
# 使经典 sys_cfg.h / hal_epd.h 的机型与选屏内容不参与展开。
target_compile_options(${COMPONENT_LIB} PRIVATE
    -include "${CMAKE_CURRENT_LIST_DIR}/inc/bluink_board.h")
