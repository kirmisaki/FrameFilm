#ifndef __SYS_HW_H__
#define __SYS_HW_H__

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * INCLUDES
 */
#include <stdint.h>

/*********************************************************************
 * MACROS
 */

/*********************************************************************
 * TYPEDEFS
 */
typedef struct
{
    uint16_t chip_id;           /* esp_chip_model_t */
    uint16_t chip_revision;
    uint32_t flash_bytes;
    uint32_t psram_bytes;
    uint8_t psram_bus;          /* 0=unknown, 1=quad, 2=octal */
    const char *target_id;      /* 机型+内存组合，如 "pro-n4r2"；无法确认时为空串 */
} SysHwInfo_t;

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 采集当前硬件识别信息（芯片/Flash/PSRAM/目标板标识）
 *
 * 只做运行时探测，不依赖嵌入镜像的描述符，也不做 OTA 绑定校验。
 */
extern void sys_hw_get_info(SysHwInfo_t *info);

#ifdef __cplusplus
}
#endif

#endif /* __SYS_HW_H__ */
