/*********************************************************************
 * FileName : service_codec.c
 * Description : 上传传输编码（zlib 压缩流）的统一解码模块
 *
 * 只负责把「线上字节」还原成「文件字节」：标准 zlib 流（RFC 1950）的
 * 流式 inflate、大小上限保护、失败清理。不解释任何业务格式 —— film 头、
 * 帧数路由、GB 扩展名、通行证资料等校验仍由 service_file 原有流程完成。
 *********************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "zlib.h"

#include "esp_heap_caps.h"

#include "sys_log.h"
#include "service_codec.h"

#define CODEC_TAG                   "codec"
#define CODEC_CHUNK                 (4096)

static uint32_t codec_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

bool service_codec_parse_file_len(const uint8_t *data, uint8_t len,
                                  uint32_t *file_size, file_wire_encoding_t *encoding)
{
    if(data == NULL || file_size == NULL || encoding == NULL) return false;
    if(len == 4)
    {
        *file_size = codec_be32(data);
        *encoding = FILE_WIRE_RAW;
        return true;
    }
    if(len == 5 && data[4] == SERVICE_WIRE_ZLIB_FLAG)
    {
        *file_size = codec_be32(data);
        *encoding = FILE_WIRE_ZLIB;
        return true;
    }
    return false;
}

int service_codec_inflate_file(const char *src_path, const char *dst_path,
                               uint32_t max_size, uint32_t *out_size)
{
    if(src_path == NULL || dst_path == NULL || max_size == 0) return -1;
    if(out_size) *out_size = 0;

    remove(dst_path);

    FILE *fin = fopen(src_path, "rb");
    if(fin == NULL)
    {
        sys_loge(CODEC_TAG, "Open compressed source failed: %s", src_path);
        return -1;
    }
    FILE *fout = fopen(dst_path, "wb");
    if(fout == NULL)
    {
        sys_loge(CODEC_TAG, "Open decoded output failed: %s", dst_path);
        fclose(fin);
        return -1;
    }

    /* 缓冲放堆上：file_task 栈只有 8KB，不能放局部数组；调用结束即释放 */
    uint8_t *in_buf = (uint8_t *)malloc(CODEC_CHUNK);
    uint8_t *out_buf = (uint8_t *)malloc(CODEC_CHUNK);
    if(in_buf == NULL || out_buf == NULL)
    {
        sys_loge(CODEC_TAG, "Decode buffers alloc failed");
        if(in_buf) free(in_buf);
        if(out_buf) free(out_buf);
        fclose(fin);
        fclose(fout);
        remove(dst_path);
        return -1;
    }

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if(inflateInit(&zs) != Z_OK)
    {
        sys_loge(CODEC_TAG, "inflateInit failed");
        free(in_buf);
        free(out_buf);
        fclose(fin);
        fclose(fout);
        remove(dst_path);
        return -1;
    }

    uint32_t total_out = 0;
    int zret = Z_OK;
    int failed = 0;

    while(1)
    {
        size_t in_n = fread(in_buf, 1, CODEC_CHUNK, fin);
        if(in_n == 0) break;
        zs.next_in = in_buf;
        zs.avail_in = (uInt)in_n;
        while(zs.avail_in > 0)
        {
            size_t avail_in_before = zs.avail_in;
            zs.next_out = out_buf;
            zs.avail_out = CODEC_CHUNK;
            zret = inflate(&zs, Z_NO_FLUSH);
            size_t produced = CODEC_CHUNK - zs.avail_out;
            if(produced)
            {
                if(produced > max_size - total_out)
                {
                    sys_loge(CODEC_TAG, "Decoded size exceeds limit: %u", (unsigned)max_size);
                    failed = 1;
                    break;
                }
                if(fwrite(out_buf, 1, produced, fout) != produced)
                {
                    sys_loge(CODEC_TAG, "Write decoded output failed: %s", dst_path);
                    failed = 1;
                    break;
                }
                total_out += (uint32_t)produced;
            }
            if(zret == Z_STREAM_END) break;
            if(zret != Z_OK && zret != Z_BUF_ERROR)
            {
                sys_loge(CODEC_TAG, "inflate error: %d", zret);
                failed = 1;
                break;
            }
            if(produced == 0 && zs.avail_in == avail_in_before)
            {
                sys_loge(CODEC_TAG, "inflate stalled, treating as corrupt");
                failed = 1;
                break;
            }
        }
        if(failed || zret == Z_STREAM_END) break;
    }

    if(!failed && zret != Z_STREAM_END)
    {
        sys_loge(CODEC_TAG, "inflate stream not finished: %d", zret);
        failed = 1;
    }

    inflateEnd(&zs);
    free(in_buf);
    free(out_buf);
    fclose(fin);
    int close_ret = fclose(fout);

    if(failed || close_ret != 0)
    {
        remove(dst_path);
        return -1;
    }
    if(out_size) *out_size = total_out;
    return 0;
}

int service_codec_inflate_mem(const uint8_t *src, uint32_t src_len,
                              uint32_t max_size, uint8_t **out, uint32_t *out_size)
{
    if(out == NULL || out_size == NULL) return -1;
    *out = NULL;
    *out_size = 0;
    if(src == NULL || src_len == 0 || max_size == 0) return -1;

    /* 多留 1 字节：解压结果恰好等于 max_size 时仍能走到 Z_STREAM_END，
       超过 1 字节才判为超限（防解压炸弹） */
    uint8_t *dst = (uint8_t *)heap_caps_malloc(max_size + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(dst == NULL)
    {
        sys_loge(CODEC_TAG, "PSRAM decode buffer alloc failed: %u", (unsigned)max_size);
        return -1;
    }

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if(inflateInit(&zs) != Z_OK)
    {
        sys_loge(CODEC_TAG, "inflateInit failed");
        heap_caps_free(dst);
        return -1;
    }

    uint32_t total_out = 0;
    zs.next_in = (Bytef *)src;
    zs.avail_in = (uInt)src_len;
    int zret = Z_OK;
    int failed = 0;

    while(1)
    {
        size_t avail_in_before = zs.avail_in;
        uint32_t cap = max_size + 1 - total_out;
        zs.next_out = dst + total_out;
        zs.avail_out = (uInt)cap;
        zret = inflate(&zs, Z_NO_FLUSH);
        uint32_t produced = cap - (uint32_t)zs.avail_out;
        total_out += produced;
        if(zret == Z_STREAM_END) break;
        if(total_out > max_size)
        {
            sys_loge(CODEC_TAG, "Decoded size exceeds limit: %u", (unsigned)max_size);
            failed = 1;
            break;
        }
        if(zret != Z_OK && zret != Z_BUF_ERROR)
        {
            sys_loge(CODEC_TAG, "inflate error: %d", zret);
            failed = 1;
            break;
        }
        if(produced == 0 && zs.avail_in == avail_in_before)
        {
            sys_loge(CODEC_TAG, "inflate stalled, treating as corrupt");
            failed = 1;
            break;
        }
    }

    inflateEnd(&zs);
    if(failed)
    {
        heap_caps_free(dst);
        return -1;
    }
    if(out_size) *out_size = total_out;
    return 0;
}
