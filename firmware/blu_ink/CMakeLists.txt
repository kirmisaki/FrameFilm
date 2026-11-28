# blu-ink 独立工程：复用经典冰箱贴固件（frame_film）的服务层/系统层与 3.7" 屏驱动，
# 只替换板级 HAL（引脚 / 电池分压 / 单键 / 唤醒 / W25Q64 存储）。
# 三个经典机型宏在本工程里全部为 0，机型配置由 components/film_hal/inc/bluink_board.h 提供。
cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "0.1.0-bluink")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(blu_ink)
