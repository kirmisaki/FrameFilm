/**
 * 华为 3.98" 无源四色墨水屏：ISO-DEP 刷图会话（仅带 NFC 的 n16r8 编译）
 *
 * 流程与 tools/nfc_epd_probe 的实测结果一致（该工程已端到端刷亮过屏）：
 *   场上电 → 纯载波预充 → 0x7A 7 位短帧唤醒 → 防冲突/选卡 → RATS
 *   → 再纯载波预充 → D1 读屏信息
 *   → D8 扩展信息（6985 时先 PIN 再复核）→ D3 x N（链接传输）
 *   → 纯载波 2s → D4 请求刷新 → 纯载波 22s → DE 轮询到空闲
 *
 * 这段协议只与 ST25R3916 的射频时序相关，故留在 HAL 层；app 层只负责"什么时候刷、
 * 刷什么数据、把进度显示出来"。
 */
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_timer.h"

#include "sys_log.h"
#include "hal_nfc.h"
#include "hal_nfc_epd.h"
#include "st25r3916_nfc.h"   /* ST25R_MAX_FRAME / st25r_card_t */

#if (SYS_NFC_ENABLE == 1)

/*********************************************************************
 * MACROS
 */
/* 断电复位：给屏内部储能放电，保证下一轮是完整的"上电启动" */
#define EPD_FIELD_OFF_MS        (1500)
/* 场稳定后就开始计时，避免把开启瞬态算进预充 */
#define EPD_FIELD_SETTLE_MS     (200)
#define EPD_RATS_TIMEOUT_MS     (200)
#define EPD_D1_TIMEOUT_MS       (2000)
#define EPD_CMD_TIMEOUT_MS      (3000)
#define EPD_D3_TIMEOUT_MS       (5000)
#define EPD_D4_TIMEOUT_MS       (19000)
#define EPD_DE_TIMEOUT_MS       (5000)
#define EPD_RETRY_GAP_MS        (120)

/* 刷图前后的纯载波补给：D3 期间屏一直在解压/写显存，D4 要一次性抬升整屏 */
#define EPD_PRE_D4_MS           (2000)
#define EPD_REFRESH_MS          (22000)
#define EPD_DE_POLL_MS          (1000)
#define EPD_DE_POLL_MAX         (120)

/* ISO-DEP 单帧最多 240 字节 INF（256 字节帧减去 PCB 与余量） */
#define ISODEP_MAX_INF          (240)

#define EPD_D3_HEADER_LEN       (7)
#define EPD_D3_MAX_PACKET       (EPD_D3_HEADER_LEN + 250)

/*********************************************************************
 * LOCAL VARIABLES
 */
/* 发送块号：跨 APDU 连续翻转，RATS 之后从 0 开始（否则屏把新块当重传丢掉） */
static uint8_t s_ns;
static bool s_active;
static volatile bool s_abort;

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static void epd_log_hex(const char *what, const uint8_t *data, int len)
{
    char buf[3 * 32 + 1];
    const int n = (len > 32) ? 32 : len;

    buf[0] = '\0';
    for(int i = 0; i < n; i++)
    {
        snprintf(buf + i * 3, sizeof(buf) - (size_t)i * 3, "%02X ", data[i]);
    }
    sys_logi(HAL_NFC_EPD_TAG, "%s (len=%d): %s", what, len, buf);
}

static uint16_t epd_sw_of(const uint8_t *resp, int len)
{
    return (len >= 2) ? (uint16_t)((resp[len - 2] << 8) | resp[len - 1]) : 0;
}

/**
 * @brief 可分片等待：中止请求能在一个检查点内生效
 *
 * @return true 正常等完；false 已请求中止
 */
static bool epd_wait(uint32_t ms)
{
    while(ms > 0)
    {
        if(s_abort)
        {
            return false;
        }
        const uint32_t step = (ms > 100) ? 100 : ms;
        vTaskDelay(pdMS_TO_TICKS(step));
        ms -= step;
    }
    return true;
}

/**
 * @brief 发一条 APDU，必要时按 ISO-DEP 的 FSC 做链接传输
 *
 * 超过 240 字节的包拆成多个 I-block，除最后一块都带链接位并等 R(ACK)。
 * S(WTX) 只回 WTXM 后继续等卡自己的 I-block，不能重发同一个 I-block。
 */
static int epd_isodep_send(const uint8_t *apdu, uint16_t apdu_len, uint8_t *resp,
                           uint16_t resp_size, uint32_t timeout_ms)
{
    uint16_t off = 0;

    while(off < apdu_len)
    {
        uint16_t chunk = (uint16_t)(apdu_len - off);

        if(chunk > ISODEP_MAX_INF)
        {
            chunk = ISODEP_MAX_INF;
        }
        const bool more = (uint32_t)(off + chunk) < apdu_len;

        uint8_t tx[1 + ISODEP_MAX_INF];
        tx[0] = (uint8_t)(0x02 | s_ns | (more ? 0x10u : 0x00u));
        memcpy(tx + 1, apdu + off, chunk);

        uint8_t rx[ST25R_MAX_FRAME];
        uint16_t rx_len = sizeof(rx);
        esp_err_t err = hal_nfc_reader_transceive(tx, (uint16_t)(chunk + 1), rx, &rx_len,
                                                  timeout_ms);
        if(err != ESP_OK)
        {
            return -1;
        }

        for(int wtx = 0; rx_len >= 2 && (rx[0] & 0xF7) == 0xF2 && wtx < 64; wtx++)
        {
            uint8_t w[2] = {0xF2, (uint8_t)(rx[1] & 0x3F)};

            rx_len = sizeof(rx);
            if(hal_nfc_reader_transceive(w, sizeof(w), rx, &rx_len, timeout_ms) != ESP_OK)
            {
                rx_len = 0;
                break;
            }
        }
        if(rx_len < 1)
        {
            return -2;
        }

        if(more)
        {
            if((rx[0] & 0xE6) != 0xA2 || (rx[0] & 0x01) != s_ns)
            {
                sys_logw(HAL_NFC_EPD_TAG, "链接块未收到 R(ACK)（PCB=%02X）", rx[0]);
                return -3;
            }
            off = (uint16_t)(off + chunk);
            s_ns ^= 1;
            continue;
        }

        if((rx[0] & 0xC2) != 0x02)
        {
            sys_logw(HAL_NFC_EPD_TAG, "未预期响应：PCB=%02X len=%d", rx[0], rx_len);
            return -4;
        }
        s_ns ^= 1;
        uint16_t payload = (uint16_t)(rx_len - 1);
        if(payload > resp_size)
        {
            payload = resp_size;
        }
        memcpy(resp, rx + 1, payload);
        return (int)payload;
    }
    return -5;
}

/** @brief 带重试地发一条短 APDU，返回 SW（失败返回 0） */
static uint16_t epd_cmd_sw(const uint8_t *apdu, uint16_t len, uint8_t *resp, uint16_t resp_size,
                           uint32_t timeout_ms)
{
    for(int attempt = 0; attempt < 3; attempt++)
    {
        if(s_abort)
        {
            return 0;
        }
        const int n = epd_isodep_send(apdu, len, resp, resp_size, timeout_ms);

        if(n >= 2)
        {
            return epd_sw_of(resp, n);
        }
        vTaskDelay(pdMS_TO_TICKS(EPD_RETRY_GAP_MS));
    }
    return 0;
}

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

esp_err_t hal_nfc_epd_detect(uint32_t precharge_ms, uint32_t wake_window_ms)
{
    uint8_t buf[ST25R_MAX_FRAME];

    if(hal_nfc_handle() == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if(s_active)
    {
        return ESP_OK;
    }
    s_abort = false;

    esp_err_t err = hal_nfc_reader_begin();
    if(err != ESP_OK)
    {
        sys_logw(HAL_NFC_EPD_TAG, "读卡模式启动失败：%s", esp_err_to_name(err));
        return err;
    }
    if(!epd_wait(EPD_FIELD_SETTLE_MS + precharge_ms))
    {
        hal_nfc_reader_end();
        return ESP_ERR_INVALID_STATE;
    }

    /* 实测 0 档（最强场）稳定；屏在过强场下会被钳位，保留档位给现场排查 */
    (void)hal_nfc_reader_set_tx_level(0);

    hal_nfc_card_t card;
    err = hal_nfc_reader_poll_wake(&card, 0x7A, 7, wake_window_ms);
    if(err != ESP_OK)
    {
        /* 兜底：万一短帧被硬件滤掉，标准 WUPA 也有机会唤醒 */
        err = hal_nfc_reader_poll_wake(&card, 0x00, 0, 400);
    }
    if(err != ESP_OK)
    {
        (void)hal_nfc_reader_end();
        return ESP_ERR_TIMEOUT;
    }
    sys_logi(HAL_NFC_EPD_TAG, "唤醒成功 ATQA=%02X%02X SAK=%02X UID_LEN=%u", card.atqa[1],
             card.atqa[0], card.sak, (unsigned)card.uid_len);

    /* 握手前再补一次纯载波：RATS 之后就是带载通信，屏的储能必须满 */
    if(!epd_wait(precharge_ms))
    {
        (void)hal_nfc_reader_end();
        return ESP_ERR_INVALID_STATE;
    }

    /* RATS：FSDI=8（256B 帧长），CID=0 */
    {
        static const uint8_t rats[2] = {0xE0, 0x80};
        uint16_t len = sizeof(buf);

        err = hal_nfc_reader_transceive(rats, sizeof(rats), buf, &len, EPD_RATS_TIMEOUT_MS);
        if(err != ESP_OK)
        {
            sys_logw(HAL_NFC_EPD_TAG, "RATS 无应答（%s）", esp_err_to_name(err));
            (void)hal_nfc_reader_end();
            return err;
        }
        epd_log_hex("ATS", buf, len);
    }
    s_ns = 0;

    /* D1：读屏几何信息，SW=9000 即说明"场够读卡也够带载" */
    {
        static const uint8_t d1[5] = {0x00, 0xD1, 0x00, 0x00, 0x00};
        const int n = epd_isodep_send(d1, sizeof(d1), buf, sizeof(buf), EPD_D1_TIMEOUT_MS);

        if(n < 2)
        {
            sys_logw(HAL_NFC_EPD_TAG, "D1 无应答 —— 握手过了但屏掉电");
            (void)hal_nfc_reader_end();
            return ESP_ERR_TIMEOUT;
        }
        epd_log_hex("D1", buf, n);
        if(epd_sw_of(buf, n) != 0x9000)
        {
            sys_logw(HAL_NFC_EPD_TAG, "D1 SW=%04X", epd_sw_of(buf, n));
            (void)hal_nfc_reader_end();
            return ESP_ERR_INVALID_RESPONSE;
        }
    }

    s_active = true;
    sys_logi(HAL_NFC_EPD_TAG, "墨水屏在线，会话保持");
    return ESP_OK;
}

bool hal_nfc_epd_session(void)
{
    return s_active;
}

esp_err_t hal_nfc_epd_upload(const uint8_t *blob, uint32_t len, hal_nfc_epd_progress_t cb,
                             void *ctx)
{
    uint8_t resp[64];
    uint32_t off = 0;
    uint16_t packets = 0;
    uint16_t sw;

    if(!s_active)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if(blob == NULL || len < EPD_D3_MAX_PACKET || len > HAL_NFC_EPD_BLOB_MAX)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    /* ---- D8 扩展信息；未解锁（6985）先 PIN 再复核 ---- */
    {
        static const uint8_t d8[10] = {0xF0, 0xD8, 0x00, 0x00, 0x05,
                                       0x00, 0x00, 0x00, 0x00, 0x0E};

        sw = epd_cmd_sw(d8, sizeof(d8), resp, sizeof(resp), EPD_CMD_TIMEOUT_MS);
        sys_logi(HAL_NFC_EPD_TAG, "D8 扩展信息 SW=%04X", sw);
        if(sw == 0x6985)
        {
            static const uint8_t pin[10] = {0x00, 0x20, 0x00, 0x01, 0x05,
                                            0x52, 0x65, 0x69, 0x99, 0x19};

            sw = epd_cmd_sw(pin, sizeof(pin), resp, sizeof(resp), EPD_CMD_TIMEOUT_MS);
            sys_logi(HAL_NFC_EPD_TAG, "PIN 认证 SW=%04X", sw);
            if(sw != 0x9000)
            {
                return ESP_ERR_INVALID_RESPONSE;
            }
            sw = epd_cmd_sw(d8, sizeof(d8), resp, sizeof(resp), EPD_CMD_TIMEOUT_MS);
            sys_logi(HAL_NFC_EPD_TAG, "D8 复核 SW=%04X", sw);
        }
        if(sw != 0x9000)
        {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }

    /* ---- D3：逐包写入（包自描述长度，见头文件说明）---- */
    while(off < len)
    {
        if(s_abort)
        {
            return ESP_ERR_INVALID_STATE;
        }
        if(len - off < EPD_D3_HEADER_LEN)
        {
            sys_logw(HAL_NFC_EPD_TAG, "blob 尾部不足一个包头（剩余 %u）", (unsigned)(len - off));
            return ESP_ERR_INVALID_SIZE;
        }

        const uint8_t *pkt = blob + off;
        const uint16_t plen = (uint16_t)(pkt[4] + EPD_D3_HEADER_LEN - 2);
        if(pkt[0] != 0xF0 || pkt[1] != 0xD3 || plen < EPD_D3_HEADER_LEN ||
           plen > EPD_D3_MAX_PACKET || (uint32_t)plen > (len - off))
        {
            sys_logw(HAL_NFC_EPD_TAG, "blob 包非法（off=%u hdr=%02X %02X %02X len=%u）",
                     (unsigned)off, pkt[0], pkt[1], (uint8_t)(pkt[4]), (unsigned)plen);
            return ESP_ERR_INVALID_SIZE;
        }

        bool ok = false;
        for(int attempt = 0; attempt < 3 && !ok; attempt++)
        {
            const int n = epd_isodep_send(pkt, plen, resp, sizeof(resp), EPD_D3_TIMEOUT_MS);

            ok = (epd_sw_of(resp, n) == 0x9000);
            if(!ok)
            {
                if(s_abort)
                {
                    return ESP_ERR_INVALID_STATE;
                }
                vTaskDelay(pdMS_TO_TICKS(EPD_RETRY_GAP_MS));
            }
        }
        if(!ok)
        {
            sys_logw(HAL_NFC_EPD_TAG, "D3 第 %u 包失败", (unsigned)(packets + 1));
            return ESP_ERR_INVALID_RESPONSE;
        }

        off += plen;
        packets++;
        if(cb != NULL)
        {
            /* D3 占进度 0~70%，剩下的留给刷新等待 */
            cb((uint8_t)((uint64_t)off * 70u / len), ctx);
        }
    }
    sys_logi(HAL_NFC_EPD_TAG, "D3 完成，共 %u 包 / %u 字节", (unsigned)packets, (unsigned)len);

    /* ---- 纯载波补给 → D4 请求刷新 ---- */
    if(cb != NULL)
    {
        cb(72, ctx);
    }
    if(!epd_wait(EPD_PRE_D4_MS))
    {
        return ESP_ERR_INVALID_STATE;
    }

    {
        static const uint8_t d4[5] = {0xF0, 0xD4, 0x94, 0x80, 0x00};

        sw = 0;
        for(int attempt = 0; attempt < 3; attempt++)
        {
            const int n = epd_isodep_send(d4, sizeof(d4), resp, sizeof(resp), EPD_D4_TIMEOUT_MS);

            sw = epd_sw_of(resp, n);
            sys_logi(HAL_NFC_EPD_TAG, "D4 第 %d 次 SW=%04X", attempt + 1, sw);
            if(sw == 0x9000)
            {
                break;
            }
            if(!epd_wait(1000))
            {
                return ESP_ERR_INVALID_STATE;
            }
        }
        if(sw != 0x9000)
        {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }

    /* ---- 保持纯载波等待屏幕完成刷新（期间不能发任何数据）---- */
    if(cb != NULL)
    {
        cb(80, ctx);
    }
    {
        const uint32_t step = 1000;

        for(uint32_t t = 0; t < EPD_REFRESH_MS; t += step)
        {
            if(!epd_wait(step))
            {
                return ESP_ERR_INVALID_STATE;
            }
            if(cb != NULL)
            {
                cb((uint8_t)(80u + (uint64_t)t * 15u / EPD_REFRESH_MS), ctx);
            }
        }
    }

    /* ---- DE 轮询刷新状态：状态 0x00 = 空闲 ---- */
    for(int i = 0; i < EPD_DE_POLL_MAX; i++)
    {
        static const uint8_t de[5] = {0xF0, 0xDE, 0x00, 0x00, 0x01};
        const int n = epd_isodep_send(de, sizeof(de), resp, sizeof(resp), EPD_DE_TIMEOUT_MS);

        if(n >= 3 && epd_sw_of(resp, n) == 0x9000 && resp[0] == 0x00)
        {
            sys_logi(HAL_NFC_EPD_TAG, "刷新完成（DE 空闲）");
            if(cb != NULL)
            {
                cb(100, ctx);
            }
            return ESP_OK;
        }
        if(!epd_wait(EPD_DE_POLL_MS))
        {
            return ESP_ERR_INVALID_STATE;
        }
    }

    sys_logw(HAL_NFC_EPD_TAG, "DE 轮询超时（屏可能仍在刷新）");
    return ESP_ERR_TIMEOUT;
}

void hal_nfc_epd_abort(void)
{
    s_abort = true;
}

void hal_nfc_epd_release(void)
{
    s_active = false;
    s_abort = false;
    if(hal_nfc_handle() != NULL)
    {
        (void)hal_nfc_reader_end();
        /* 场关掉后给屏留一点放电时间，否则下一轮可能被当成"未断电"而不重启 */
        vTaskDelay(pdMS_TO_TICKS(EPD_FIELD_OFF_MS));
    }
}

#endif /* SYS_NFC_ENABLE */
