#ifndef __BLUINK_BOARD_H__
#define __BLUINK_BOARD_H__

/*
 * blu-ink 板级配置（ESP32-S3FH4R2 / 4MB Flash + 2MB Quad PSRAM）
 *
 * 本工程直接复用 frame_film 的 service / sys / EPD 驱动源码。为不改动经典固件，
 * 这里预占 sys_cfg.h 的头保护，用本板配置替代三机型配置；hal_epd 的头保护同理
 * 由 hal_epd_bluink.h 预占。所有源文件通过 CMake 的 -include 强制包含本文件。
 */

#define __SYS_CFG_H__

/* 经典三机型宏在本板全部关闭；board 层不再使用这些分支，
   但少量复用的经典源码（如 service_monitor.c）仍会读它们。 */
#define FRAMEFILM_STD                 0
#define FRAMEFILM_PRO                 0
#define FRAMEFILM_MAX                 0

/* 自动唤醒后的低功耗休眠超时（service_monitor.c 的三机型分支都不会命中，
   必须由本板给出；取值参考 Pro 的 30s） */
#define MONITOR_AUTO_SLEEP_TIMEOUT_SEC_LOW 30

#define SYS_DEVICE_NAME               "FRAMEFILMBLUINK"
#define SYS_MANUFACTURER_NAME         "FRAMEFILMBLUINK"
#define SYS_MODEL_NUMBER              "BLU-INK"
#define SYS_SERIAL_NUMBER             "BLUINK000001"
#define SYS_HAREWARE_VERSION          "H1.0"
#define SYS_FIRMWARE_VERSION          "0.1.5"
#define SYS_SYSTEM_ID                 "FrameFilmBluInk"
#define SYS_BLE_DEFAULT_KEY           "FRAMEFILM_KEY"
#define SYS_M_NVS_NAMESPACE           "FRAMEFILM_NVS"
#define SYS_M_NVS_KEY_NAME            "FILMKEY"
#define SYS_M_NVS_KEY_EXTRA           "FILMEXTRA"     // 附加设置（LED 模式 / 蓝牙名后缀）
#define BACE_PATH                     "/spiffs"

/* 硬件识别（0x5D）的目标标识：本板为 4MB Flash + 2MB Quad PSRAM */
#define SYS_HW_BOARD_TARGET           "blu-ink-n4r2"

#include "hal_epd_bluink.h"

#endif /* __BLUINK_BOARD_H__ */
