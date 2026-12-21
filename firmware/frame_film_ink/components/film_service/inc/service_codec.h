#ifndef __SERVICE_CODEC_H__
#define __SERVICE_CODEC_H__

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */
/* FILE_LEN 第 5 字节：标记后续 FILE_DATA 为标准 zlib 流（RFC 1950）。
   与经典固件 frame_film 的 FILM_COMPRESSED_FLAG 保持同值。 */
#define SERVICE_WIRE_ZLIB_FLAG      (0x5A)

/*********************************************************************
 * TYPEDEFS
 */
/* 上传会话的传输编码：只描述 BLE 线上字节如何编码，与业务文件类型无关。
   RAW  : FILE_DATA 即最终文件字节（8 色/游戏/资源等任何文件）
   ZLIB : FILE_DATA 是整份文件的 zlib 压缩流，保存提交前流式 inflate 还原 */
typedef enum {
    FILE_WIRE_RAW = 0,
    FILE_WIRE_ZLIB = 1,
} file_wire_encoding_t;

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

/**
 * @brief 解析 FILE_LEN 载荷：4B 大端长度（RAW）或 4B 长度 + 0x5A（ZLIB）
 *
 * @param data      载荷指针
 * @param len       载荷长度（须为 4 或 5）
 * @param file_size 输出：线上字节数（压缩模式下为压缩流长度）
 * @param encoding  输出：传输编码
 * @return true 合法；false 非法（未知长度/未知标记）
 */
extern bool service_codec_parse_file_len(const uint8_t *data, uint8_t len,
                                         uint32_t *file_size, file_wire_encoding_t *encoding);

/**
 * @brief 把文件形式的 zlib 流解压到目标文件（流式，4KB 缓冲）
 *
 * 要求 zlib 流正常结束（Z_STREAM_END，Adler-32 由 zlib 校验），且解压结果
 * 不超过 max_size。失败时删除 dst（不保留半成品）。调用者负责后续业务校验。
 *
 * @param src_path 压缩流文件路径
 * @param dst_path 解压输出路径（调用前会先删除同名旧文件）
 * @param max_size 允许的最大解压字节数（防解压炸弹）
 * @param out_size 输出：实际解压字节数（可为 NULL）
 * @return 0 成功；-1 失败（打开失败/解压错误/流未结束/超限/写失败）
 */
extern int service_codec_inflate_file(const char *src_path, const char *dst_path,
                                      uint32_t max_size, uint32_t *out_size);

/**
 * @brief 把内存中的 zlib 流解压到新分配的 PSRAM 缓冲
 *
 * 用于模板 app 的 BLE 内存直显路径（不写 SD）。成功后由调用方用
 * heap_caps_free() 释放 *out（service_film_push_take 接管所有权后自行释放）。
 *
 * @param src      压缩流缓冲
 * @param src_len  压缩流长度
 * @param max_size 允许的最大解压字节数
 * @param out      输出：PSRAM 缓冲（失败时为 NULL）
 * @param out_size 输出：实际解压字节数
 * @return 0 成功；-1 失败
 */
extern int service_codec_inflate_mem(const uint8_t *src, uint32_t src_len,
                                     uint32_t max_size, uint8_t **out, uint32_t *out_size);

#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_CODEC_H__ */
