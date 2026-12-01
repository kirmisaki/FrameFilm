# 复用经典固件的系统层源码。
get_filename_component(BLUINK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
get_filename_component(CLASSIC_ROOT "${BLUINK_ROOT}/../frame_film" ABSOLUTE)
set(CLASSIC_SYS "${CLASSIC_ROOT}/components/film_sys")

idf_component_register(SRCS "${CLASSIC_SYS}/src/sys_init.c"
                            "${CLASSIC_SYS}/src/sys_com.c"
                            "${CLASSIC_SYS}/src/sys_hw.c"
                       INCLUDE_DIRS "${CLASSIC_SYS}/inc"
                       REQUIRES film_hal film_service esp_psram spi_flash esp_hw_support)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -include "${BLUINK_ROOT}/components/film_hal/inc/bluink_board.h")
