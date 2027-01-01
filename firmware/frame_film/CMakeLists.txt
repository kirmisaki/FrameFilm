# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

# 机型选择：std / pro / max / still。留空时使用 sys_cfg.h 内的手改默认值（Pro）。
# CMakePresets.json 与 build.ps1 会显式传入 std / pro / max / still；
# 若未传入（例如在 IDE 插件里只切换了 SDKCONFIG），则按 SDKCONFIG 文件名自动推断：
# sdkconfig_still -> still、sdkconfig_max -> max、sdkconfig_pro_n16r8 -> pro、sdkconfig_std -> std
set(FRAMEFILM_MODEL "" CACHE STRING "FrameFilm 机型：std / pro / max / still；留空则按 SDKCONFIG 文件名推断")
get_filename_component(_FRAMEFILM_SDKCONFIG_NAME "${SDKCONFIG}" NAME)
if(_FRAMEFILM_SDKCONFIG_NAME MATCHES "^sdkconfig_([a-z]+)")
    set(_FRAMEFILM_MODEL_FROM_SDKCONFIG "${CMAKE_MATCH_1}")
    if(_FRAMEFILM_MODEL_FROM_SDKCONFIG MATCHES "^(std|pro|max|still)$")
        string(TOLOWER "${FRAMEFILM_MODEL}" _FRAMEFILM_MODEL_GIVEN)
        if(_FRAMEFILM_MODEL_GIVEN AND NOT _FRAMEFILM_MODEL_GIVEN STREQUAL _FRAMEFILM_MODEL_FROM_SDKCONFIG)
            message(STATUS "FRAMEFILM_MODEL='${FRAMEFILM_MODEL}' 与 SDKCONFIG=${_FRAMEFILM_SDKCONFIG_NAME} 不一致，以 SDKCONFIG 为准使用 '${_FRAMEFILM_MODEL_FROM_SDKCONFIG}'")
        endif()
        set(FRAMEFILM_MODEL "${_FRAMEFILM_MODEL_FROM_SDKCONFIG}" CACHE STRING "FrameFilm 机型：std / pro / max / still；留空则按 SDKCONFIG 文件名推断" FORCE)
    endif()
endif()
if(FRAMEFILM_MODEL)
    string(TOLOWER "${FRAMEFILM_MODEL}" _FRAMEFILM_MODEL)
    if(NOT _FRAMEFILM_MODEL MATCHES "^std$|^pro$|^max$|^still$")
        message(FATAL_ERROR "FRAMEFILM_MODEL 必须是 std / pro / max / still，当前为 '${FRAMEFILM_MODEL}'")
    endif()
    string(TOUPPER "${_FRAMEFILM_MODEL}" _FRAMEFILM_MODEL_UPPER)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DFRAMEFILM_MODEL_${_FRAMEFILM_MODEL_UPPER}=1")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DFRAMEFILM_MODEL_${_FRAMEFILM_MODEL_UPPER}=1")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(frame_film)
