# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

# 固件版本来自 sdkconfig（CONFIG_APP_PROJECT_VER_FROM_CONFIG）：
#   ark 配置 3.2.5 / ink 配置 1.0.0，与 sys_cfg.h 的 SYS_FIRMWARE_VERSION 对应。

# 工程名随 UI 皮肤切换，构建产物对应为 frame_film_ark.bin/.elf/.map（Ark）或
# frame_film_ink.bin/.elf/.map（Ink）。PROJECT_NAME 在 project() 时固定，此时
# CONFIG_FILM_UI_INK 还没生成，所以先按 SDKCONFIG 文件（-D SDKCONFIG=... 或
# CMakePresets 预设）判断。
if(NOT DEFINED SDKCONFIG)
    set(SDKCONFIG "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig")
endif()
get_filename_component(_film_sdkconfig "${SDKCONFIG}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(_film_project "frame_film_ark")
if(EXISTS "${_film_sdkconfig}")
    file(STRINGS "${_film_sdkconfig}" _film_ink_line REGEX "^CONFIG_FILM_UI_INK=y$")
    if(_film_ink_line)
        set(_film_project "frame_film_ink")
    endif()
endif()

# 第三方库统一放在 components/film_libs/ 下。IDF 只扫描 components/ 的一级子目录，
# 因此把 film_libs 注册为额外组件目录（其下每个子目录仍是一个独立组件）。
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/components/film_libs")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(${_film_project})

# LVGL 通过 CONFIG_LV_ATTRIBUTE_CUSTOM_INCLUDE 引入 lv_attr_ext_ram.h（在 film_ui/inc），
# 把它的内置内存池放到 PSRAM。该头只被 lvgl 自身编译时包含，故补到 lvgl 目标的私有
# include 路径；必须在 project() 之后（组件已处理完）执行。
idf_component_get_property(lvgl_lib lvgl__lvgl COMPONENT_LIB)
if(lvgl_lib)
    target_include_directories(${lvgl_lib} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/components/film_ui/inc")
endif()
