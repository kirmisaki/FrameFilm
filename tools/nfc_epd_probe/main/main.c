/**
 * NFC 无源墨水屏探针（最小验证工程）
 *
 * 目标：在 Ark 的 ST25R3916 上验证能否驱动华为无源四色墨水屏。
 * 参考：
 *   - design/3.98inch_NFC_EPD-main（PN5180 方案，同为 0x7A 唤醒帧）
 *   - design/NFC-card-reader-main（CLRC663/ST25R3916 方案，主机侧协议）
 *
 * 流程：场上电 → 纯载波预充 → 唤醒（0x7A / 左对齐 0x7A / WUPA）→ 防冲突选卡
 *       → RATS（ISO-DEP 握手）→ D1（读屏幕几何 TLV）
 * 判定：D1 返回 SW=9000 即说明本机的场功率与耦合够用。
 *
 * 接线（与 ark n16r8 一致）：SPI3，SCLK10 / MOSI19 / MISO9 / CS20 / IRQ7
 */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "st25r3916_nfc.h"
#include "epd_test_image.h"

static const char *TAG = "EPD_PROBE";

#define PROBE_SPI_HOST   SPI3_HOST
#define PROBE_PIN_SCLK   GPIO_NUM_10
#define PROBE_PIN_MOSI   GPIO_NUM_19
#define PROBE_PIN_MISO   GPIO_NUM_9
#define PROBE_PIN_CS     GPIO_NUM_20
#define PROBE_PIN_IRQ    GPIO_NUM_7
#define PROBE_SPI_HZ     10000000

#define FIELD_OFF_MS        2000  /* 断电复位：给屏内部储能放电 */
#define FIELD_SETTLE_MS     200
#define PRECHARGE_MS        10000 /* 帧格式已校对，重新用长预充验证屏的启动时间 */
#define WAKE_WINDOW_MS      400   /* 每个唤醒帧只试一小段，避免长时间调制打断充电 */
#define RATS_TIMEOUT_MS     200
#define D1_TIMEOUT_MS       2000
#define RETRY_GAP_MS        150
#define CYCLE_PAUSE_MS      300

static st25r_handle_t s_nfc = NULL;
static bool s_field_on = false;
/* ISO-DEP 发送块号：跨 APDU 连续翻转，RATS 之后从 0 开始 */
static uint8_t s_ns = 0;

static void log_hex(const char *what, const uint8_t *data, int len)
{
    char buf[3 * 48 + 1];
    const int n = len > 48 ? 48 : len;
    buf[0] = '\0';
    for (int i = 0; i < n; ++i) {
        snprintf(buf + i * 3, sizeof(buf) - (size_t)i * 3, "%02X ", data[i]);
    }
    ESP_LOGI(TAG, "%s (len=%d): %s", what, len, buf);
}

/* 发一条 ISO-DEP I-block（块号 0、不链接），处理 S(WTX)；
   只用于探针的单帧短命令（D1），不含 D3 需要的链接传输。 */
static int isodep_xfer(const uint8_t *apdu, uint16_t apdu_len, uint8_t *resp, uint16_t resp_size,
                       uint32_t timeout_ms)
{
    uint8_t tx[ST25R_MAX_FRAME];
    uint8_t rx[ST25R_MAX_FRAME];

    if (apdu_len > sizeof(tx) - 1) {
        return -1;
    }
    tx[0] = (uint8_t)(0x02 | s_ns);
    memcpy(tx + 1, apdu, apdu_len);
    const uint16_t tx_len = (uint16_t)(apdu_len + 1);

    for (int attempt = 0; attempt < 3; ++attempt) {
        uint16_t rx_len = sizeof(rx);
        esp_err_t err = st25r_reader_transceive(s_nfc, tx, tx_len, rx, &rx_len, timeout_ms);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "   I-block 无应答（%s）", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(RETRY_GAP_MS));
            continue;
        }

        for (int wtx = 0; rx_len >= 2 && (rx[0] & 0xF7) == 0xF2 && wtx < 8; ++wtx) {
            /* S(WTX)：只回 WTXM，然后继续等卡自己的 I-block */
            uint8_t wtx_rsp[2] = {0xF2, (uint8_t)(rx[1] & 0x3F)};
            rx_len = sizeof(rx);
            if (st25r_reader_transceive(s_nfc, wtx_rsp, sizeof(wtx_rsp), rx, &rx_len, timeout_ms) !=
                ESP_OK) {
                rx_len = 0;
                break;
            }
        }
        if (rx_len < 2) {
            ESP_LOGW(TAG, "   WTX 后无应答");
            vTaskDelay(pdMS_TO_TICKS(RETRY_GAP_MS));
            continue;
        }
        if ((rx[0] & 0xC2) != 0x02) {
            ESP_LOGW(TAG, "   非 I-block 响应（PCB=%02X）", rx[0]);
            vTaskDelay(pdMS_TO_TICKS(RETRY_GAP_MS));
            continue;
        }
        uint16_t payload = (uint16_t)(rx_len - 1);
        if (payload > resp_size) {
            payload = resp_size;
        }
        s_ns ^= 1;
        memcpy(resp, rx + 1, payload);
        return (int)payload;
    }
    return -1;
}

/* 自检：用我们自己拼的 7 位短帧发标准 REQA(0x26)/WUPA(0x52)。
   贴一张普通 NTAG 就能验证“短帧发射路径”本身是否合法 ——
   若 NTAG 只认芯片自带的 WUPA 命令、不认这两个自定义短帧，
   那发出去的 0x7A 波形同样不可信，问题在发射侧而不是屏。 */
static void short_frame_selftest(void)
{
    /* 用 NTAG 当靶子，扫“字节对齐 × 位数语义 × ISO 寄存器组合”，
       找出 ST25R3916 上能真正发出 7 位短帧的那一种配置。 */
    static const uint8_t bytes[] = {0x26, 0x4C};      /* REQA 低位对齐 / 左移一位 */
    static const uint8_t bits_list[] = {7, 1};
    static const uint8_t iso_list[] = {0x01, 0x81, 0x00, 0x80}; /* ANTCL/无奇偶 组合 */

    for (size_t b = 0; b < sizeof(bytes); ++b) {
        for (size_t n = 0; n < sizeof(bits_list); ++n) {
            for (size_t i = 0; i < sizeof(iso_list); ++i) {
                uint16_t atqa = 0;
                esp_err_t err = st25r_reader_probe_short(s_nfc, bytes[b], bits_list[n], iso_list[i],
                                                         &atqa);
                if (err == ESP_OK) {
                    ESP_LOGW(TAG, "   ★ 自检 0x%02X ntx=%u ISO=0x%02X：NTAG ATQA=%04X，可用",
                             bytes[b], bits_list[n], iso_list[i], atqa);
                }
            }
        }
    }
    ESP_LOGW(TAG, "   自检结束（只打印命中的组合；全无 ★ 即短帧发射不可用）");
}

/* 场强扫档：TX 驱动内阻 0（最强）~3（最弱），每档试 0x7A 与 WUPA。
   注意：被动 NFC 器件在过强场下会被钳位，表现为“有电但不应答”。 */
static bool wake_and_select(st25r_card_t *card, const char **which)
{
    static char label[48];

    /* 先用最强场 + 2s 长窗口只发 0x7A：帧格式已用 NTAG 校过，这里只验证屏的启动时间 */
    (void)st25r_reader_set_tx_level(s_nfc, 0);
    esp_err_t err = st25r_reader_poll_with_wake(s_nfc, 0x7A, 7, card, 2000);
    if (err == ESP_OK) {
        *which = "0x7A / TX 档 0（2s 长窗口）";
        return true;
    }
    ESP_LOGW(TAG, "   0x7A 长窗口（2s）无应答");

    for (uint8_t level = 0; level < 4; ++level) {
        (void)st25r_reader_set_tx_level(s_nfc, level);

        esp_err_t err = st25r_reader_poll_with_wake(s_nfc, 0x7A, 7, card, 300);
        if (err != ESP_OK) {
            err = st25r_reader_poll_with_wake(s_nfc, 0xF4, 7, card, 300);
        }
        if (err != ESP_OK) {
            err = st25r_reader_poll_with_wake(s_nfc, 0x00, 0, card, 300);
        }
        if (err == ESP_OK) {
            snprintf(label, sizeof(label), "TX 档 %u（0x7A/WUPA）", level);
            *which = label;
            (void)st25r_reader_set_tx_level(s_nfc, 0);
            return true;
        }
        ESP_LOGW(TAG, "   TX 档 %u：0x7A 与 WUPA 均无应答", level);
    }
    (void)st25r_reader_set_tx_level(s_nfc, 0);
    return false;
}

/* 发一条 APDU，必要时按 ISO-DEP 的 FSC（256 字节帧）做链接传输：
   超过 240 字节的包拆成多个 I-block，除最后一块都带链接位并等 R(ACK)。
   块号 Ns 必须跨 APDU 连续翻转，否则屏会把新块当成重传丢掉。 */
#define ISODEP_MAX_INF 240

static int isodep_send(const uint8_t *apdu, uint16_t apdu_len, uint8_t *resp, uint16_t resp_size,
                       uint32_t timeout_ms)
{
    uint16_t off = 0;

    while (off < apdu_len) {
        uint16_t chunk = (uint16_t)(apdu_len - off);
        if (chunk > ISODEP_MAX_INF) {
            chunk = ISODEP_MAX_INF;
        }
        const bool more = (uint32_t)(off + chunk) < apdu_len;

        uint8_t tx[1 + ISODEP_MAX_INF];
        tx[0] = (uint8_t)(0x02 | s_ns | (more ? 0x10 : 0x00));
        memcpy(tx + 1, apdu + off, chunk);

        uint8_t rx[ST25R_MAX_FRAME];
        uint16_t rx_len = sizeof(rx);
        esp_err_t err = st25r_reader_transceive(s_nfc, tx, (uint16_t)(chunk + 1), rx, &rx_len,
                                                timeout_ms);
        if (err != ESP_OK) {
            return -1;
        }

        for (int wtx = 0; rx_len >= 2 && (rx[0] & 0xF7) == 0xF2 && wtx < 64; ++wtx) {
            /* S(WTX)：回 WTXM 之后等卡继续处理，不能再重发同一个 I-block */
            uint8_t w[2] = {0xF2, (uint8_t)(rx[1] & 0x3F)};
            if (wtx == 0) {
                ESP_LOGI(TAG, "   S(WTX) 延长等待（WTXM=%u）", w[1]);
            }
            rx_len = sizeof(rx);
            err = st25r_reader_transceive(s_nfc, w, sizeof(w), rx, &rx_len, timeout_ms);
            if (err != ESP_OK) {
                rx_len = 0;
                break;
            }
        }
        if (rx_len < 1) {
            return -2;
        }

        if (more) {
            if ((rx[0] & 0xE6) != 0xA2 || (rx[0] & 0x01) != s_ns) {
                ESP_LOGW(TAG, "   链接块未收到 R(ACK)（PCB=%02X）", rx[0]);
                return -3;
            }
            off = (uint16_t)(off + chunk);
            s_ns ^= 1;
            continue;
        }

        if ((rx[0] & 0xC2) != 0x02) {
            ESP_LOGW(TAG, "   未预期响应：PCB=%02X len=%d", rx[0], rx_len);
            return -4;
        }
        s_ns ^= 1;
        uint16_t payload = (uint16_t)(rx_len - 1);
        if (payload > resp_size) {
            payload = resp_size;
        }
        memcpy(resp, rx + 1, payload);
        return (int)payload;
    }
    return -5;
}

static uint16_t sw_of(const uint8_t *resp, int len)
{
    return (len >= 2) ? (uint16_t)((resp[len - 2] << 8) | resp[len - 1]) : 0;
}

/* 两张图的两个映射变体：a 带列交错，b 直通 */
typedef struct {
    const char *label;
    const uint8_t *blob;
    const uint32_t *off;
    const uint16_t *len;
    int count;
    bool done;
} probe_variant_t;

static probe_variant_t s_variants[] = {
    {"A(图标+正确排布)", k_epd_blob_a, k_epd_off_a, k_epd_len_a, EPD_PKT_COUNT_A, false},
    {"B(图标+直通)",     k_epd_blob_b, k_epd_off_b, k_epd_len_b, EPD_PKT_COUNT_B, false},
    {"C(图标+240列)",    k_epd_blob_c, k_epd_off_c, k_epd_len_c, EPD_PKT_COUNT_C, false},
};

/* 读一次 D1 信息并打印：用于对比"D3 前 / D3 后 / 刷新后"的屏内状态 */
static void dump_d1_status(const char *when)
{
    static const uint8_t d1[5] = {0x00, 0xD1, 0x00, 0x00, 0x00};
    uint8_t buf[ST25R_MAX_FRAME];
    const int n = isodep_xfer(d1, sizeof(d1), buf, sizeof(buf), 2000);
    if (n < 2) {
        ESP_LOGW(TAG, "   D1[%s]：无应答", when);
        return;
    }
    log_hex(when, buf, n);
    if (n >= 2) {
        ESP_LOGI(TAG, "   D1[%s] SW=%04X len=%d", when,
                 (uint16_t)((buf[n - 2] << 8) | buf[n - 1]), n);
    }
}

/* D8 读扩展信息 →（若 6985 未解锁）PIN → 再 D8；然后 D1(状态) → D3 → D1(状态) → D4 → D1(状态) */
static bool epd_run_upload(probe_variant_t *v)
{
    uint8_t resp[64];

    dump_d1_status("D3前");

    static const uint8_t d8[10] = {0xF0, 0xD8, 0x00, 0x00, 0x05,
                                    0x00, 0x00, 0x00, 0x00, 0x0E};
    int n = isodep_send(d8, sizeof(d8), resp, sizeof(resp), 3000);
    uint16_t sw = sw_of(resp, n);
    ESP_LOGI(TAG, "   D8 扩展信息：len=%d SW=%04X", n, sw);

    if (sw == 0x6985) {
        static const uint8_t pin[10] = {0x00, 0x20, 0x00, 0x01, 0x05,
                                        0x52, 0x65, 0x69, 0x99, 0x19};
        n = isodep_send(pin, sizeof(pin), resp, sizeof(resp), 3000);
        sw = sw_of(resp, n);
        ESP_LOGI(TAG, "   PIN 认证：len=%d SW=%04X", n, sw);
        if (sw != 0x9000) {
            return false;
        }
        n = isodep_send(d8, sizeof(d8), resp, sizeof(resp), 3000);
        sw = sw_of(resp, n);
        ESP_LOGI(TAG, "   D8 复核：len=%d SW=%04X", n, sw);
        if (sw != 0x9000) {
            return false;
        }
    } else if (sw != 0x9000) {
        return false;
    }

    const int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < v->count; ++i) {
        const uint8_t *pkt = v->blob + v->off[i];
        const uint16_t len = v->len[i];
        bool ok = false;
        int retries = 0;
        for (; retries < 3 && !ok; ++retries) {
            n = isodep_send(pkt, len, resp, sizeof(resp), 5000);
            ok = (sw_of(resp, n) == 0x9000);
            if (!ok) {
                vTaskDelay(pdMS_TO_TICKS(120));
            }
        }
        if (!ok) {
            ESP_LOGE(TAG, "   D3 %d/%d 失败（SW=%04X）", i + 1, v->count, sw_of(resp, n));
            return false;
        }
        if ((i + 1) % 10 == 0 || i + 1 == v->count) {
            ESP_LOGI(TAG, "   D3 %d/%d（重试 %d 次）", i + 1, v->count, retries - 1);
        }
    }
    ESP_LOGI(TAG, "   D3 上传完成，耗时 %d ms", (int)((esp_timer_get_time() - t0) / 1000));
    dump_d1_status("D3后");

    /* 同一会话内重发一遍 D3：排除"部分写入"导致屏认为帧不完整 */
    ESP_LOGW(TAG, "   重发一遍 D3（同会话，共 %d 包）", v->count);
    for (int i = 0; i < v->count; ++i) {
        const uint8_t *pkt = v->blob + v->off[i];
        n = isodep_send(pkt, v->len[i], resp, sizeof(resp), 5000);
        if (sw_of(resp, n) != 0x9000) {
            ESP_LOGW(TAG, "   重发中断于第 %d 包（SW=%04X）", i + 1, sw_of(resp, n));
            break;
        }
    }
    dump_d1_status("重发后");

    ESP_LOGW(TAG, "   D3 完成，纯载波补给 2s（升压电容蓄能）后再发 D4");
    vTaskDelay(pdMS_TO_TICKS(2000));

    /* 楼梯图 + 只对调第 0/1 列：判断"1px 粒度置换"本身会不会让屏不刷 */
    static const uint8_t d4[5] = {0xF0, 0xD4, 0x94, 0x80, 0x00};
    sw = 0;
    for (int attempt = 1; attempt <= 3; ++attempt) {
        n = isodep_send(d4, sizeof(d4), resp, sizeof(resp), 19000);
        sw = sw_of(resp, n);
        ESP_LOGI(TAG, "   D4 第 %d 次：len=%d SW=%04X", attempt, n, sw);
        if (sw == 0x9000) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (sw != 0x9000) {
        return false;
    }

    /* D4 之后屏进入电泳，要一直保持载波并轮询 DE 到 busy=否 为止。
       关键教训：之前只轮询 6 次就收工，随后切场 —— 等于把正在跑的刷新掐断，
       画面自然出不来。这里每 2s 查一次，最多等 180s，期间绝不切场。 */
    const int64_t t_refresh = esp_timer_get_time();
    bool idle_confirmed = false;
    for (int i = 0; i < 90; ++i) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        static const uint8_t de[5] = {0xF0, 0xDE, 0x00, 0x00, 0x01};
        n = isodep_send(de, sizeof(de), resp, sizeof(resp), 5000);
        const uint16_t de_sw = sw_of(resp, n);
        ESP_LOGI(TAG, "   DE %d：len=%d SW=%04X busy=%s（刷新已过 %d s）", i + 1, n, de_sw,
                 (n >= 3) ? (resp[0] ? "是" : "否") : "?",
                 (int)((esp_timer_get_time() - t_refresh) / 1000000));
        if (de_sw == 0x9000 && n >= 3 && resp[0] == 0x00) {
            ESP_LOGI(TAG, "   刷新完成（DE 空闲）");
            idle_confirmed = true;
            break;
        }
        if (n < 2) {
            /* 偶发丢包不算结束：大图刷新初期屏常短暂不应答，继续等到上限 */
            ESP_LOGW(TAG, "     （本次无应答，继续等）");
        }
    }
    if (!idle_confirmed) {
        ESP_LOGW(TAG, "   等到上限仍未空闲（这一帧屏端没跑完）");
    }
    return idle_confirmed;
}

static void probe_round(probe_variant_t *v)
{
    /* 场上电循环：无源屏需要一次完整的断电→上电才会重新启动 */
    if (s_field_on) {
        (void)st25r_reader_end(s_nfc);
        s_field_on = false;
    }
    vTaskDelay(pdMS_TO_TICKS(FIELD_OFF_MS));
    if (st25r_reader_begin(s_nfc) != ESP_OK) {
        ESP_LOGE(TAG, "读卡模式启动失败");
        return;
    }
    s_field_on = true;
    vTaskDelay(pdMS_TO_TICKS(FIELD_SETTLE_MS));

    ESP_LOGW(TAG, "纯载波预充 %d ms（场已开，不发任何数据；可改 PRECHARGE_MS 再拉长）",
             PRECHARGE_MS);
    vTaskDelay(pdMS_TO_TICKS(PRECHARGE_MS));

    st25r_card_t card;
    const char *which = NULL;
    short_frame_selftest();
    if (!wake_and_select(&card, &which)) {
        ESP_LOGW(TAG, "① 4 档场强下 0x7A/WUPA 均无 ATQA（母线已能充到 12V，说明屏在取电）");
        ESP_LOGW(TAG, "   排查：① 把屏翻面/平移，找天线最佳位置；② 屏贴着时再贴普通卡，");
        ESP_LOGW(TAG, "   若普通卡也读不到 → 屏把天线拉失谐了（要重调 ANT_TUNE）");
        return;
    }

    ESP_LOGI(TAG, "① 唤醒成功（%s）ATQA=%04X SAK=%02X%s", which, card.atqa, card.sak,
             (card.sak & 0x20) ? "（ISO-DEP，符合无源屏）" : "（不是 ISO-DEP 卡）");
    log_hex("   UID", card.uid, card.uid_len);

    ESP_LOGW(TAG, "② 握手前再纯载波预充 %d ms", PRECHARGE_MS);
    vTaskDelay(pdMS_TO_TICKS(PRECHARGE_MS));

    /* RATS：FSDI=8（256B 帧长），CID=0 */
    const uint8_t rats[2] = {0xE0, 0x80};
    uint8_t buf[ST25R_MAX_FRAME];
    uint16_t len = sizeof(buf);
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = st25r_reader_transceive(s_nfc, rats, sizeof(rats), buf, &len, RATS_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "② RATS 无应答（%s）—— 场功率/耦合不足以完成 ISO-DEP 握手",
                 esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "② RATS 成功（%d ms）", (int)((esp_timer_get_time() - t0) / 1000));
    log_hex("   ATS", buf, len);
    s_ns = 0; /* RATS 之后第一条 I-block 的块号从 0 开始 */

    /* D1：读屏幕几何 TLV（0xA0=尺寸, 0xA1=扫描方向） */
    const uint8_t d1[5] = {0x00, 0xD1, 0x00, 0x00, 0x00};
    t0 = esp_timer_get_time();
    const int n = isodep_xfer(d1, sizeof(d1), buf, sizeof(buf), D1_TIMEOUT_MS);
    if (n < 2) {
        ESP_LOGE(TAG, "③ D1 无应答 —— 握手过了但屏掉电（典型“场够读卡、不够带载”）");
        return;
    }
    log_hex("③ D1 响应", buf, n);
    const uint16_t sw = (uint16_t)((buf[n - 2] << 8) | buf[n - 1]);
    ESP_LOGI(TAG, "③ D1 耗时 %d ms，SW=%04X（%s）", (int)((esp_timer_get_time() - t0) / 1000), sw,
             sw == 0x9000 ? "屏在线，本机可行" : "非预期状态字");

    if (sw == 0x9000 && v) {
        /* 每轮都重发同一份数据：要看「同一变体重复发能否成功」，所以不再按 done 跳过 */
        ESP_LOGW(TAG, "④ 开始刷测试图 [%s]：PIN → D3 × %d → D4 → DE", v->label, v->count);
        v->done = epd_run_upload(v);
        ESP_LOGW(TAG, "④ 测试图 [%s] 刷入结果：%s", v->label, v->done ? "D4 已受理" : "失败");
    }
}

void app_main(void)
{
    st25r_config_t cfg = ST25R_CONFIG_DEFAULT();
    cfg.host = PROBE_SPI_HOST;
    cfg.pin_sclk = PROBE_PIN_SCLK;
    cfg.pin_mosi = PROBE_PIN_MOSI;
    cfg.pin_miso = PROBE_PIN_MISO;
    cfg.pin_cs = PROBE_PIN_CS;
    cfg.pin_irq = PROBE_PIN_IRQ;
    cfg.clock_hz = PROBE_SPI_HZ;

    ESP_LOGI(TAG, "NFC 无源屏探针启动（ST25R3916 / SPI3 / 10 MHz）");
    esp_err_t err = st25r_init(&cfg, &s_nfc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "st25r_init 失败（%s）—— 检查 NFC 3.3V 供电与 SPI 接线", esp_err_to_name(err));
        return;
    }
    (void)gpio_set_pull_mode(PROBE_PIN_IRQ, GPIO_PULLDOWN_ONLY);

    uint8_t ic_type = 0, rev = 0;
    if (st25r_chip_info(s_nfc, &ic_type, &rev) == ESP_OK) {
        ESP_LOGI(TAG, "芯片 IC_TYPE=0x%02X REV=0x%02X（ST25R3916 应为 0x05）", ic_type, rev);
    }

    for (int round = 1;; ++round) {
        /* 同一套"正确排布"，三种不同内容：看屏挂掉是跟内容有关还是跟排布有关。
           判定用 DE：能走到 "busy=否 / 刷新完成" 就是屏接受了这一帧。 */
        /* 次序：图标+正确排布 → 图标+直通（对照）。 */
        static const int k_seq[] = {0, 1};
        probe_variant_t *v = &s_variants[k_seq[(round - 1) % 2]];
        ESP_LOGW(TAG, "======== 第 %d 轮 [%s]（场上电 → 预充 → 唤醒）========", round, v->label);
        probe_round(v);
        vTaskDelay(pdMS_TO_TICKS(CYCLE_PAUSE_MS));
    }
}
