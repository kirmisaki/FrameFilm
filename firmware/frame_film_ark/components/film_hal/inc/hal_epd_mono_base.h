#ifndef __HAL_EPD_MONO_BASE_H__
#define __HAL_EPD_MONO_BASE_H__

/*********************************************************************
 * mono 差分基线编码（纯函数，无 ESP-IDF 依赖，可做主机单测）
 *
 * 驱动内部把"上一帧"存成**码位域**（bit-reversed + 极性取反后的字节），
 * 差分刷新时逐像素比较 (old, next) 的 2bit 跳变码。本头把"位图 → 码位域"
 * 的换算抽出来，供以下两处共用：
 *   · hal_epd_370.c 的 epd_spectra_mono_code_byte()
 *   · hal_epd_mono_rebase()：ColorFast 之后把差分基线重设为当前帧
 *     （SAME）或当前帧的反相（INVERT，用于整屏强制重绘）
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include <stddef.h>
#include <stdint.h>

/*********************************************************************
 * MACROS
 */
/* 码位语义：.film 与时钟位图约定 1=黑、0=白，而实测面板 mono_fast/mono_clear
 * 波形把码位 1 当白、0 当黑，编码前统一取反。换屏/换波形后若画面反色改这里。 */
#define HAL_EPD_MONO_CODE_BIT_WHITE     (1)

/* 基线复位值（清屏后面板实际为黑） */
#define HAL_EPD_MONO_INIT_CODE_BYTE     ((HAL_EPD_MONO_CODE_BIT_WHITE) ? 0x00 : 0xFF)

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * GLOBAL FUNCTIONS（static inline）
 */

/**
 * @brief 字节内位序反转（位图 MSB 在前 → 面板位序）
 */
static inline uint8_t hal_epd_mono_reverse_bits(uint8_t x)
{
    x = (uint8_t)((x >> 4) | (x << 4));
    x = (uint8_t)(((x >> 2) & 0x33) | ((x << 2) & 0xCC));
    x = (uint8_t)(((x >> 1) & 0x55) | ((x << 1) & 0xAA));
    return x;
}

/**
 * @brief 位图字节 → mono 码位字节
 */
static inline uint8_t hal_epd_mono_code_byte(uint8_t bitmap_byte)
{
    uint8_t v = hal_epd_mono_reverse_bits(bitmap_byte);

    if (HAL_EPD_MONO_CODE_BIT_WHITE)
    {
        v = (uint8_t)~v;
    }
    return v;
}

/**
 * @brief 把位图写进差分基线（m_mono_prev）
 *
 * @param prev   基线缓冲（码位域，长度 ≥ len）
 * @param bitmap 1bpp 位图（720x480/8 字节，1=黑、0=白）
 * @param len    字节数
 * @param invert  0 = 基线与位图一致（屏上内容就是这张位图）
 *                1 = 基线与位图互为反相（下一次 mono 每个像素都会跳变 → 整屏重绘）
 *
 * 反相之所以等价，是因为 code_byte(~b) = ~code_byte(b)：
 * 位序反转与按位取反可交换，极性取反只是再取反一次。
 */
static inline void hal_epd_mono_base_fill(uint8_t *prev, const uint8_t *bitmap,
                                          size_t len, int invert)
{
    for (size_t i = 0; i < len; i++)
    {
        uint8_t c = hal_epd_mono_code_byte(bitmap[i]);

        prev[i] = invert ? (uint8_t)~c : c;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* __HAL_EPD_MONO_BASE_H__ */
