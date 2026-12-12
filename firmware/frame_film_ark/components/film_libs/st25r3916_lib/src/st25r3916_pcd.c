/*
 * SPDX-License-Identifier: MIT
 *
 * NFC-A reader (PCD) side: REQA/WUPA, anticollision and SELECT.
 */
#include "st25r3916_priv.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "st25r3916/pcd";

/* ISO14443-3 timings, in milliseconds for the ST25R3916 no-response timer. */
#define ST25R_TIMEOUT_REQ_MS    4
#define ST25R_TIMEOUT_ANTICOLL  8
#define ST25R_TIMEOUT_SELECT    8
#define ST25R_TIMEOUT_HALT_MS   2

/* 场取电的无源标签（华为墨水屏）应答明显更慢：poll_with_wake() 会临时放宽这两项 */
static uint32_t s_anticoll_timeout_ms = ST25R_TIMEOUT_ANTICOLL;
static uint32_t s_select_timeout_ms = ST25R_TIMEOUT_SELECT;

static inline uint8_t bcc8(const uint8_t *p)
{
    return (uint8_t)(p[0] ^ p[1] ^ p[2] ^ p[3]);
}

static bool write_fwt(st25r_handle_t h, uint32_t ms)
{
    /* NRT 步进为 64/fc 时最多只能覆盖约 309 ms（65535 × 64 / 13.56 MHz），
       更长的等待（墨水屏 D1/D4 这类秒级响应）必须切到 4096 步进（约 19.8 s）。 */
    const bool long_step = ms > 250u;
    uint8_t timer = 0;
    if (!st25r_reg_read8(h, ST25R_REG_TIMER_EMV, &timer)) {
        return false;
    }
    if (long_step != ((timer & ST25R_TIMER_NRT_STEP) != 0)) {
        const bool ok = long_step ? st25r_reg_modify(h, ST25R_REG_TIMER_EMV, ST25R_TIMER_NRT_STEP, 0)
                                  : st25r_reg_modify(h, ST25R_REG_TIMER_EMV, 0, ST25R_TIMER_NRT_STEP);
        if (!ok) {
            return false;
        }
    }
    const uint16_t nrt = st25r_calc_nrt(ms, long_step);
    return st25r_reg_write16(h, ST25R_REG_NO_RESP_TIMER1, nrt);
}

static esp_err_t field_on(st25r_handle_t h)
{
    uint8_t v = 0;
    if (!st25r_reg_read8(h, ST25R_REG_OP_CONTROL, &v)) {
        ESP_LOGE(TAG, "field_on: read OP_CONTROL failed");
        return ESP_FAIL;
    }
    if (v & ST25R_OP_TX_EN) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!st25r_cmd(h, ST25R_CMD_NFC_INITIAL_FIELD_ON)) {
        ESP_LOGE(TAG, "field_on: NFC_INITIAL_FIELD_ON failed");
        return ESP_FAIL;
    }
    vTaskDelay(pdMS_TO_TICKS(5));
    /* 打开 TX/RX（set = tx_en|rx_en），写反成 clear 会把刚拉起的场立刻关掉。 */
    if (!st25r_reg_modify(h, ST25R_REG_OP_CONTROL, ST25R_OP_TX_EN | ST25R_OP_RX_EN, 0)) {
        ESP_LOGE(TAG, "field_on: enable TX/RX failed");
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/* Mode configuration                                                        */
/* ------------------------------------------------------------------------- */
esp_err_t st25r_pcd_configure(st25r_handle_t h)
{
    if (!h || !h->ready) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!st25r_cmd(h, ST25R_CMD_STOP_ALL_ACTIVITIES)) {
        ESP_LOGE(TAG, "configure: STOP_ALL_ACTIVITIES failed");
        return ESP_FAIL;
    }
    if (!st25r_reg_clear(h, ST25R_REG_OP_CONTROL, ST25R_OP_WU)) {
        ESP_LOGE(TAG, "configure: clear WU failed");
        return ESP_FAIL;
    }

    /* 卡模拟在没有外部场时会把模拟前端（含振荡器）断电，读卡前必须重新拉起，
       否则 NFC_INITIAL_FIELD_ON 没有时钟可用、场拉不起来（读卡静默失败）。 */
    if (!st25r_enable_osc(h)) {
        ESP_LOGE(TAG, "configure: oscillator did not start");
        return ESP_FAIL;
    }

    /* Initiator, ISO14443A, automatic anticollision (ar = auto). */
    if (!st25r_reg_write8(h, ST25R_REG_MODE, (uint8_t)(ST25R_MODE_OM_ISO14443A | 0x01))) {
        ESP_LOGE(TAG, "configure: write MODE failed");
        return ESP_FAIL;
    }
    if (!st25r_reg_write8(h, ST25R_REG_BITRATE, 0x00)) {
        ESP_LOGE(TAG, "configure: write BITRATE failed");
        return ESP_FAIL;
    }
    if (!st25r_reg_write8(h, ST25R_REG_ISO14443A, 0x00)) {
        ESP_LOGE(TAG, "configure: write ISO14443A failed");
        return ESP_FAIL;
    }

    st25r_reg_clear(h, ST25R_REG_AUX_DEF, ST25R_AUX_DIS_CORR);

    /* 从卡模拟切回来时，模拟路径改过的这些寄存器必须复位：
       - ANT_TUNE 被模拟写成 0x00/0xFF（负载调制用），读卡时必须回到 0x82/0x82，
         否则天线失谐、读卡距离骤降甚至完全读不到卡；
       - NFCIP1_PT 的低 3 位是"被动目标自动应答"，留在读卡模式会干扰发射；
       - AUX_DEF 的 UID 长度停在 7（模拟 NTAG），读卡侧应为默认的 4；
       - MASK_RX_TIMER 被模拟设成 ~100µs，读卡侧要清掉。 */
    st25r_reg_write8(h, ST25R_REG_ANT_TUNE1, 0x82);
    st25r_reg_write8(h, ST25R_REG_ANT_TUNE2, 0x82);
    st25r_reg_clear(h, ST25R_REG_NFCIP1_PT,
                    ST25R_PT_D_AC_AP2P | ST25R_PT_D_212_424_1R | ST25R_PT_D_106_AC_A);
    st25r_reg_modify(h, ST25R_REG_AUX_DEF, 0, ST25R_AUX_UID_LEN_MASK);
    st25r_reg_write8(h, ST25R_REG_MASK_RX_TIMER, 0x00);

    st25r_reg_write8(h, ST25R_B(ST25R_REG_B_OVERSHOOT_1), 0x40);
    st25r_reg_write8(h, ST25R_B(ST25R_REG_B_OVERSHOOT_2), 0x03);
    st25r_reg_write8(h, ST25R_B(ST25R_REG_B_UNDERSHOOT_1), 0x40);
    st25r_reg_write8(h, ST25R_B(ST25R_REG_B_UNDERSHOOT_2), 0x03);

    st25r_reg_write8(h, ST25R_B(0x0C), 0x47); /* correlator 1 */
    st25r_reg_write8(h, ST25R_B(0x0D), 0x00); /* correlator 2 */

    st25r_irq_enable(h, ST25R_IRQ_WL | ST25R_IRQ_TXE | ST25R_IRQ_RXS | ST25R_IRQ_RXE | ST25R_IRQ_PAR |
                            ST25R_IRQ_CRC | ST25R_IRQ_ERR1 | ST25R_IRQ_ERR2 | ST25R_IRQ_NRE | ST25R_IRQ_COL);

    /* Receiver: 600 kHz filter, dynamic squelch, AGC. */
    if (!st25r_reg_write8(h, ST25R_REG_RX_CONF1, 0x08) || /* z_600k */
        !st25r_reg_write8(h, ST25R_REG_RX_CONF2, 0x2D) || /* sqm_dyn|agc_en|agc_m|agc6_3 */
        !st25r_reg_write8(h, ST25R_REG_RX_CONF3, 0xD8) ||
        !st25r_reg_write8(h, ST25R_REG_RX_CONF4, 0x22) ||
        !st25r_cmd(h, ST25R_CMD_RESET_RX_GAIN)) {
        ESP_LOGE(TAG, "configure: receiver setup failed");
        return ESP_FAIL;
    }
    st25r_irq_mask_all(h, 0);

    const esp_err_t err = field_on(h);
    if (err == ESP_OK) {
        h->reader_active = true;
        uint8_t op = 0, aux = 0;
        (void)st25r_reg_read8(h, ST25R_REG_OP_CONTROL, &op);
        (void)st25r_reg_read8(h, ST25R_REG_AUX_DISPLAY, &aux);
        ESP_LOGI(TAG, "reader ready: op=%02X aux=%02X", op, aux);
    }
    return err;
}

/* ------------------------------------------------------------------------- */
/* Low level NFC-A transactions                                              */
/* ------------------------------------------------------------------------- */
esp_err_t st25r_pcd_transceive(st25r_handle_t h, const uint8_t *tx, uint16_t tx_len, uint8_t *rx,
                               uint16_t *rx_len, uint32_t timeout_ms)
{
    if (!h || !h->ready || !tx || !tx_len || !rx || !rx_len) {
        return ESP_ERR_INVALID_ARG;
    }
    write_fwt(h, timeout_ms);
    if (!st25r_reg_write8(h, ST25R_REG_ISO14443A, 0x00) ||
        !st25r_reg_clear(h, ST25R_REG_AUX_DEF, ST25R_AUX_NO_CRC_RX) || !st25r_irq_clear(h) ||
        !st25r_cmd(h, ST25R_CMD_CLEAR_FIFO) || !st25r_fifo_write(h, tx, tx_len) ||
        !st25r_tx_bytes(h, tx_len, 0) || !st25r_cmd(h, ST25R_CMD_TRANSMIT_WITH_CRC)) {
        return ESP_FAIL;
    }

    bool timed_out = false;
    uint32_t irq = st25r_wait_irq_ex(h, ST25R_IRQ_RXE | ST25R_IRQ_RXS | ST25R_IRQ_PAR | ST25R_IRQ_CRC |
                                            ST25R_IRQ_ERR1 | ST25R_IRQ_ERR2,
                                      timeout_ms, &timed_out);
    if (timed_out) {
        return ESP_ERR_TIMEOUT;
    }
    if (irq & (ST25R_IRQ_PAR | ST25R_IRQ_CRC | ST25R_IRQ_ERR1 | ST25R_IRQ_ERR2)) {
        st25r_cmd(h, ST25R_CMD_CLEAR_FIFO);
        return ESP_ERR_INVALID_RESPONSE;
    }

    /* RXS only means the frame is still being received: wait for its end. */
    if (!(irq & ST25R_IRQ_RXE)) {
        bool to_rxe = false;
        irq |= st25r_wait_irq_ex(h, ST25R_IRQ_RXE | ST25R_IRQ_PAR | ST25R_IRQ_CRC | ST25R_IRQ_ERR1 | ST25R_IRQ_ERR2,
                                 timeout_ms, &to_rxe);
        if (irq & (ST25R_IRQ_PAR | ST25R_IRQ_CRC | ST25R_IRQ_ERR1 | ST25R_IRQ_ERR2)) {
            st25r_cmd(h, ST25R_CMD_CLEAR_FIFO);
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (!(irq & ST25R_IRQ_RXE)) {
            return ESP_ERR_TIMEOUT;
        }
    }

    uint16_t bytes = 0;
    uint8_t bits = 0;
    if (!st25r_fifo_size(h, &bytes, &bits) || bytes == 0) {
        return ESP_ERR_TIMEOUT;
    }
    uint16_t len = (uint16_t)((bytes > *rx_len) ? *rx_len : bytes);
    if (!st25r_fifo_read(h, rx, len)) {
        return ESP_FAIL;
    }
    *rx_len = len;
    return ESP_OK;
}

bool st25r_pcd_request(st25r_handle_t h, bool wakeup, uint16_t *atqa)
{
    if (!atqa) {
        return false;
    }
    *atqa = 0;
    write_fwt(h, ST25R_TIMEOUT_REQ_MS);
    if (!st25r_reg_write8(h, ST25R_REG_ISO14443A, ST25R_ISO_ANTCL) ||
        !st25r_reg_set(h, ST25R_REG_AUX_DEF, ST25R_AUX_NO_CRC_RX) || !st25r_irq_clear(h) ||
        !st25r_cmd(h, ST25R_CMD_CLEAR_FIFO) ||
        !st25r_cmd(h, wakeup ? ST25R_CMD_TRANSMIT_WUPA : ST25R_CMD_TRANSMIT_REQA)) {
        return false;
    }

    bool timed_out = false;
    uint32_t irq = st25r_wait_irq_ex(h, ST25R_IRQ_RXE | ST25R_IRQ_RXS | ST25R_IRQ_COL, ST25R_TIMEOUT_REQ_MS,
                                     &timed_out);
    if ((irq & ST25R_IRQ_RXE) == 0) {
        /* Wait for the end of the frame answered by the chip's anticollision. */
        bool to_rxe = false;
        irq |= st25r_wait_irq_ex(h, ST25R_IRQ_RXE, ST25R_TIMEOUT_REQ_MS, &to_rxe);
        if ((irq & ST25R_IRQ_RXE) == 0) {
            /* 现场诊断：没有任何应答时，周期性看一眼芯片到底有没有报中断/冲突 */
            static uint32_t s_no_answer;
            if ((++s_no_answer % 250u) == 1u) {
                ESP_LOGD(TAG, "no ATQA: irq=%08X", (unsigned)irq);
            }
            return false;
        }
    }

    uint8_t rbuf[2] = {0, 0};
    if (!st25r_fifo_read(h, rbuf, sizeof(rbuf))) {
        return false;
    }
    *atqa = (uint16_t)(((uint16_t)rbuf[1] << 8) | rbuf[0]);
    ESP_LOGD(TAG, "ATQA %04X (irq=%08X)", (unsigned)*atqa, (unsigned)irq);
    return true;
}

bool st25r_pcd_anticollision(st25r_handle_t h, uint8_t lv, uint8_t out[5])
{
    if (!out || lv < 1 || lv > 3) {
        return false;
    }
    write_fwt(h, s_anticoll_timeout_ms);
    if (!st25r_reg_write8(h, ST25R_REG_ISO14443A, ST25R_ISO_ANTCL) ||
        !st25r_reg_clear(h, ST25R_REG_AUX_DEF, ST25R_AUX_NO_CRC_RX)) {
        return false;
    }

    uint8_t frame[7] = {(uint8_t)(0x91 + lv * 2), 0x20, 0, 0, 0, 0, 0};
    uint32_t sbytes = 2, sbits = 0;
    uint8_t offset = 0;
    uint8_t coll_byte = 0;
    bool collision = false;
    uint32_t guard = 32;
    uint16_t actual = 0;

    do {
        if (!st25r_irq_clear(h) || !st25r_cmd(h, ST25R_CMD_CLEAR_FIFO) ||
            !st25r_fifo_write(h, frame, (uint16_t)(sbytes + (sbits ? 1 : 0))) ||
            !st25r_tx_bytes(h, (uint16_t)sbytes, (uint8_t)sbits) ||
            !st25r_cmd(h, ST25R_CMD_TRANSMIT_WITHOUT_CRC)) {
            return false;
        }

        bool timed_out = false;
        const uint32_t irq = st25r_wait_irq_ex(h, ST25R_IRQ_RXE | ST25R_IRQ_COL, s_anticoll_timeout_ms,
                                               &timed_out);
        collision = (irq & ST25R_IRQ_COL) != 0;
        if (timed_out || (!collision && !(irq & ST25R_IRQ_RXE))) {
            ESP_LOGI(TAG, "anticoll lv%u no answer (irq=%08X)", lv, (unsigned)irq);
            return false;
        }

        uint8_t cd = 0;
        uint16_t avail = 0;
        uint8_t avail_bits = 0;
        if (!st25r_fifo_size(h, &avail, &avail_bits) || avail == 0) {
            return false;
        }
        actual = (uint16_t)((5 - offset) < avail ? (5 - offset) : avail);
        if (!st25r_fifo_read(h, out + offset, actual) || !st25r_reg_read8(h, ST25R_REG_COLLISION, &cd)) {
            return false;
        }

        if (collision) {
            const uint8_t cbytes = (uint8_t)((cd >> 4) & 0x0F);
            const uint8_t cbits = (uint8_t)((cd >> 1) & 0x07);
            coll_byte = out[offset + actual - 1];
            coll_byte |= (uint8_t)(1u << cbits);

            sbytes = (uint32_t)(cbytes + (cbits == 0x07 ? 1 : 0));
            sbits = (uint32_t)((cbits + 1) & 0x07);
            if (sbytes < 2 || sbytes >= sizeof(frame)) {
                ESP_LOGD(TAG, "collision display 0x%02X out of frame", cd);
                return false;
            }
            frame[1] = (uint8_t)((sbytes << 4) | sbits); /* NVB */
            memcpy(frame + 2 + offset, out + offset, actual);
            frame[sbytes] = coll_byte;
            offset = (uint8_t)(actual - 1);
        }

        if (sbits) {
            out[offset] = (uint8_t)((out[offset] >> sbits) << sbits);
            out[offset] |= coll_byte;
        }
        vTaskDelay(0);
    } while (collision && guard--);

    if (collision) {
        return false;
    }
    if (offset + actual != 5 || out[4] != bcc8(out)) {
        ESP_LOGI(TAG, "anticoll BCC fail: got %02X %02X %02X %02X %02X", out[0], out[1], out[2], out[3],
                 out[4]);
        return false;
    }
    return true;
}

bool st25r_pcd_select_level(st25r_handle_t h, uint8_t lv, uint8_t out[5], uint8_t *sak)
{
    if (!st25r_pcd_anticollision(h, lv, out)) {
        return false;
    }

    uint8_t frame[7] = {(uint8_t)(0x91 + lv * 2), 0x70, 0, 0, 0, 0, 0};
    memcpy(frame + 2, out, 5);

    uint8_t rbuf[4] = {0, 0, 0, 0};
    uint16_t rx_len = sizeof(rbuf);
    const esp_err_t err = st25r_pcd_transceive(h, frame, sizeof(frame), rbuf, &rx_len, s_select_timeout_ms);
    if (err != ESP_OK || rx_len < 1) {
        ESP_LOGD(TAG, "select lv%u failed (%s)", lv, esp_err_to_name(err));
        return false;
    }
    *sak = rbuf[0];
    return true;
}

/* ------------------------------------------------------------------------- */
/* Public reader API                                                         */
/* ------------------------------------------------------------------------- */
esp_err_t st25r_reader_begin(st25r_handle_t h)
{
    if (!h || !h->ready) {
        return ESP_ERR_INVALID_ARG;
    }
    st25r_lock(h);
    /* 从卡模拟切回来时，芯片里残留的 PT 内存/调制/定时器/中断状态太多，
       逐项枚举容易漏；这里直接重跑一次芯片初始化（SET_DEFAULT + 读卡默认值），
       与上电时的读卡路径完全一致。 */
    esp_err_t err = st25r_chip_init(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "chip re-init failed (%s)", esp_err_to_name(err));
    } else {
        h->need_reinit = false;
        err = st25r_pcd_configure(h);
    }
    st25r_unlock(h);
    return err;
}

esp_err_t st25r_reader_end(st25r_handle_t h)
{
    if (!h || !h->ready) {
        return ESP_ERR_INVALID_ARG;
    }
    st25r_lock(h);
    st25r_field_off(h);
    h->reader_active = false;
    /* 读卡侧改了 RX_CONF/相关器/AUX_DEF 等，模拟侧逐项复位容易漏：
       标记一下，下次启动模拟前重跑一次芯片初始化。 */
    h->need_reinit = true;
    st25r_unlock(h);
    return ESP_OK;
}

esp_err_t st25r_reader_request(st25r_handle_t h, bool wakeup, uint16_t *atqa)
{
    if (!h || !h->ready || !atqa) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!h->reader_active) {
        return ESP_ERR_INVALID_STATE;
    }
    st25r_lock(h);
    const bool ok = st25r_pcd_request(h, wakeup, atqa);
    st25r_unlock(h);
    return ok ? ESP_OK : ESP_ERR_TIMEOUT;
}

/* 场取电标签的唤醒应答可能很慢，参考实现给的是 10~100ms */
#define ST25R_TIMEOUT_WAKE_MS   20

/* 自定义短帧唤醒（无 CRC）。华为无源墨水屏只认 0x7A 这类非标唤醒帧，
   标准 WUPA/REQA 未必应答。 */
static bool pcd_custom_wake(st25r_handle_t h, uint8_t byte, uint8_t bits, uint16_t *atqa)
{
    write_fwt(h, ST25R_TIMEOUT_WAKE_MS);
    /* 姿势已用 NTAG 实测校过：
       - 位数按“总位数”给：0 个整字节 + 7 位（原来写成 1 字节 + 7 位 = 15 位，帧是错的）；
       - ISO14443A 写 0x00（不置 ANTCL、不动奇偶）：置 ANTCL 会让应答失真（ATQA 读成 5100），
         关奇偶反而读不到卡。 */
    if (!st25r_reg_write8(h, ST25R_REG_ISO14443A, 0x00) ||
        !st25r_reg_set(h, ST25R_REG_AUX_DEF, ST25R_AUX_NO_CRC_RX) || !st25r_irq_clear(h) ||
        !st25r_cmd(h, ST25R_CMD_CLEAR_FIFO) || !st25r_fifo_write(h, &byte, 1) ||
        !st25r_tx_bytes(h, 0, bits) || !st25r_cmd(h, ST25R_CMD_TRANSMIT_WITHOUT_CRC)) {
        return false;
    }

    bool timed_out = false;
    uint32_t irq = st25r_wait_irq_ex(h, ST25R_IRQ_TXE | ST25R_IRQ_RXE | ST25R_IRQ_RXS | ST25R_IRQ_COL,
                                     ST25R_TIMEOUT_WAKE_MS, &timed_out);
    if ((irq & ST25R_IRQ_TXE) == 0) {
        ESP_LOGW(TAG, "wake 0x%02X/%ubit: 帧根本没发出去（irq=%08X）", byte, bits, (unsigned)irq);
        return false;
    }
    if ((irq & ST25R_IRQ_RXE) == 0) {
        irq |= st25r_wait_irq_ex(h, ST25R_IRQ_RXE | ST25R_IRQ_COL, ST25R_TIMEOUT_WAKE_MS, &timed_out);
        if ((irq & ST25R_IRQ_RXE) == 0) {
            return false;
        }
    }

    uint8_t rbuf[2] = {0, 0};
    if (!st25r_fifo_read(h, rbuf, sizeof(rbuf))) {
        return false;
    }
    *atqa = (uint16_t)(((uint16_t)rbuf[1] << 8) | rbuf[0]);
    return true;
}

esp_err_t st25r_reader_poll_with_wake(st25r_handle_t h, uint8_t wake_byte, uint8_t wake_bits,
                                      st25r_card_t *card, uint32_t timeout_ms)
{
    if (!h || !h->ready || !card) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!h->reader_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (wake_byte != 0 && (wake_bits < 1 || wake_bits > 7)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (timeout_ms == 0) {
        timeout_ms = 50;
    }

    memset(card, 0, sizeof(*card));
    card->tech = ST25R_TECH_NFC_A;

    /* 场取电的屏应答慢得多，防冲突/选卡按参考实现的 100/120 ms 放宽 */
    const uint32_t saved_ac = s_anticoll_timeout_ms;
    const uint32_t saved_sel = s_select_timeout_ms;
    s_anticoll_timeout_ms = 100;
    s_select_timeout_ms = 120;

    esp_err_t result = ESP_ERR_NOT_FOUND;
    const int64_t start = esp_timer_get_time();
    while ((esp_timer_get_time() - start) < (int64_t)timeout_ms * 1000) {
        st25r_lock(h);

        uint16_t atqa = 0;
        const bool woke = (wake_byte == 0) ? st25r_pcd_request(h, true, &atqa)
                                           : pcd_custom_wake(h, wake_byte, wake_bits, &atqa);
        if (!woke) {
            st25r_unlock(h);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        uint8_t out[5] = {0, 0, 0, 0, 0};
        uint8_t sak = 0;
        bool ok = true;
        bool complete = false;
        uint8_t lv = 1;
        for (; lv <= 3; ++lv) {
            if (!st25r_pcd_select_level(h, lv, out, &sak)) {
                ok = false;
                break;
            }
            const uint8_t *u = out + ((out[0] == 0x88) ? 1 : 0);
            memcpy(card->uid + (lv - 1) * 3, u, (size_t)(out[0] == 0x88 ? 3 : 4));
            if ((sak & 0x04) == 0) {
                complete = true;
                break;
            }
        }
        st25r_unlock(h);

        if (ok && complete) {
            card->atqa = atqa;
            card->sak = sak;
            card->uid_len = (uint8_t)(lv * 3 + 1);
            if (sak == 0x08 || sak == 0x88) {
                card->type = ST25R_CARD_MIFARE_CLASSIC_1K;
            } else if (sak == 0x18) {
                card->type = ST25R_CARD_MIFARE_CLASSIC_2K;
            } else if (sak == 0x38 || sak == 0x98) {
                card->type = ST25R_CARD_MIFARE_CLASSIC_4K;
            } else if (sak == 0x00) {
                card->type = ST25R_CARD_MIFARE_ULTRALIGHT;
            } else if (sak == 0x10 || sak == 0x11) {
                card->type = ST25R_CARD_MIFARE_PLUS;
            } else if (sak == 0x20 || sak == 0x28) {
                card->type = ST25R_CARD_MIFARE_DESFIRE;
            } else if (sak & 0x20) {
                card->type = ST25R_CARD_ISO14443_4;
            } else {
                card->type = ST25R_CARD_UNKNOWN;
            }
            result = ESP_OK;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    s_anticoll_timeout_ms = saved_ac;
    s_select_timeout_ms = saved_sel;
    return result;
}

esp_err_t st25r_reader_poll(st25r_handle_t h, st25r_card_t *card, uint32_t timeout_ms)
{
    if (!h || !h->ready || !card) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!h->reader_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (timeout_ms == 0) {
        timeout_ms = 50;
    }

    memset(card, 0, sizeof(*card));
    card->tech = ST25R_TECH_NFC_A;

    const int64_t start = esp_timer_get_time();
    while ((esp_timer_get_time() - start) < (int64_t)timeout_ms * 1000) {
        st25r_lock(h);

        uint16_t atqa = 0;
        /* WUPA instead of REQA so a card that was halted by a previous
         * transaction is woken up again on the next poll. */
        if (!st25r_pcd_request(h, true, &atqa)) {
            st25r_unlock(h);
            /* 连续轮询时让出 CPU，否则 IDLE1 长时间得不到调度会触发任务看门狗。 */
            vTaskDelay(1);
            continue;
        }

        uint8_t out[5] = {0, 0, 0, 0, 0};
        uint8_t sak = 0;
        bool complete = false;
        bool ok = true;
        uint8_t lv = 1;

        for (; lv <= 3; ++lv) {
            if (!st25r_pcd_select_level(h, lv, out, &sak)) {
                ok = false;
                break;
            }
            const uint8_t *u = out + ((out[0] == 0x88) ? 1 : 0);
            memcpy(card->uid + (lv - 1) * 3, u, (size_t)(out[0] == 0x88 ? 3 : 4));
            if ((sak & 0x04) == 0) {
                complete = true;
                break;
            }
        }
        st25r_unlock(h);

        if (!ok || !complete) {
            vTaskDelay(1);
            continue;
        }

        card->atqa = atqa;
        card->sak = sak;
        card->uid_len = (uint8_t)(lv * 3 + 1);

        /* ATQA/SAK to a coarse type, enough for a card wallet. */
        if (sak == 0x08 || sak == 0x88) {
            card->type = ST25R_CARD_MIFARE_CLASSIC_1K;
        } else if (sak == 0x18) {
            card->type = ST25R_CARD_MIFARE_CLASSIC_2K;
        } else if (sak == 0x38 || sak == 0x98) {
            card->type = ST25R_CARD_MIFARE_CLASSIC_4K;
        } else if (sak == 0x00) {
            card->type = ST25R_CARD_MIFARE_ULTRALIGHT;
        } else if (sak == 0x10 || sak == 0x11) {
            card->type = ST25R_CARD_MIFARE_PLUS;
        } else if (sak == 0x20 || sak == 0x28) {
            card->type = ST25R_CARD_MIFARE_DESFIRE;
        } else if (sak & 0x20) {
            card->type = ST25R_CARD_ISO14443_4;
        } else {
            card->type = ST25R_CARD_UNKNOWN;
        }
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t st25r_reader_transceive(st25r_handle_t h, const uint8_t *tx, uint16_t tx_len, uint8_t *rx,
                                  uint16_t *rx_len, uint32_t timeout_ms)
{
    if (!h || !h->ready || !tx || !tx_len || !rx || !rx_len || !*rx_len) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!h->reader_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (timeout_ms == 0) {
        timeout_ms = 20;
    }

    uint16_t raw_len = (uint16_t)(*rx_len + 2);
    uint8_t raw[ST25R_MAX_FRAME];
    if (raw_len > sizeof(raw)) {
        raw_len = sizeof(raw);
    }

    st25r_lock(h);
    const esp_err_t err = st25r_pcd_transceive(h, tx, tx_len, raw, &raw_len, timeout_ms);
    st25r_unlock(h);
    if (err != ESP_OK) {
        return err;
    }

    /* A 4 bit ACK/NAK stays as it is, everything else carries a 2 byte CRC. */
    uint16_t len = raw_len;
    if (len > 2) {
        len = (uint16_t)(len - 2);
    }
    if (len > *rx_len) {
        len = *rx_len;
    }
    memcpy(rx, raw, len);
    *rx_len = len;
    return ESP_OK;
}

esp_err_t st25r_reader_set_tune(st25r_handle_t h, uint8_t tune_a, uint8_t tune_b)
{
    if (!h || !h->ready) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!h->reader_active) {
        return ESP_ERR_INVALID_STATE;
    }
    st25r_lock(h);
    /* 关掉 AAT，否则芯片会用自己的测量结果覆盖写入值 */
    const bool ok = st25r_reg_clear(h, ST25R_REG_IO_CONF2, ST25R_IO2_AAT_EN) &&
                    st25r_reg_write8(h, ST25R_REG_ANT_TUNE1, tune_a) &&
                    st25r_reg_write8(h, ST25R_REG_ANT_TUNE2, tune_b);
    st25r_unlock(h);
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t st25r_reader_probe_short(st25r_handle_t h, uint8_t byte, uint8_t bits, uint8_t iso_flags,
                                   uint16_t *atqa)
{
    if (!h || !h->ready || !atqa || bits < 1 || bits > 7) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!h->reader_active) {
        return ESP_ERR_INVALID_STATE;
    }

    st25r_lock(h);
    write_fwt(h, ST25R_TIMEOUT_WAKE_MS);
    esp_err_t err = ESP_FAIL;
    if (st25r_reg_write8(h, ST25R_REG_ISO14443A, iso_flags) &&
        st25r_reg_set(h, ST25R_REG_AUX_DEF, ST25R_AUX_NO_CRC_RX) && st25r_irq_clear(h) &&
        st25r_cmd(h, ST25R_CMD_CLEAR_FIFO) && st25r_fifo_write(h, &byte, 1) &&
        st25r_tx_bytes(h, 0, bits) && st25r_cmd(h, ST25R_CMD_TRANSMIT_WITHOUT_CRC)) {
        bool timed_out = false;
        uint32_t irq = st25r_wait_irq_ex(h, ST25R_IRQ_TXE | ST25R_IRQ_RXE | ST25R_IRQ_RXS | ST25R_IRQ_COL,
                                         ST25R_TIMEOUT_WAKE_MS, &timed_out);
        if (irq & ST25R_IRQ_TXE) {
            /* TXE 只是“发完了”，应答要单独等；合在一个等待里会提前返回 */
            irq |= st25r_wait_irq_ex(h, ST25R_IRQ_RXE | ST25R_IRQ_COL, ST25R_TIMEOUT_WAKE_MS,
                                     &timed_out);
        }
        if ((irq & ST25R_IRQ_TXE) && (irq & ST25R_IRQ_RXE)) {
            uint8_t rbuf[2] = {0, 0};
            if (st25r_fifo_read(h, rbuf, sizeof(rbuf))) {
                *atqa = (uint16_t)(((uint16_t)rbuf[1] << 8) | rbuf[0]);
                err = ESP_OK;
            }
        } else {
            err = ESP_ERR_TIMEOUT;
        }
    }
    st25r_unlock(h);
    return err;
}

esp_err_t st25r_reader_set_tx_level(st25r_handle_t h, uint8_t level)
{
    if (!h || !h->ready) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!h->reader_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (level > 3) {
        return ESP_ERR_INVALID_ARG;
    }
    /* TX_DRIVER: 高 4 位是 AM 调制深度，低 2 位是驱动内阻档位（0=1Ω 最强） */
    st25r_lock(h);
    const bool ok = st25r_reg_write8(h, ST25R_REG_TX_DRIVER, (uint8_t)(0xD0u | level));
    st25r_unlock(h);
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t st25r_reader_halt(st25r_handle_t h)
{
    if (!h || !h->ready) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t hlt[2] = {ST25R_AC_HLTA, 0x00};

    st25r_lock(h);
    write_fwt(h, ST25R_TIMEOUT_HALT_MS);
    bool ok = st25r_reg_write8(h, ST25R_REG_ISO14443A, 0x00) &&
              st25r_reg_clear(h, ST25R_REG_AUX_DEF, ST25R_AUX_NO_CRC_RX) && st25r_irq_clear(h) &&
              st25r_cmd(h, ST25R_CMD_CLEAR_FIFO) && st25r_fifo_write(h, hlt, sizeof(hlt)) &&
              st25r_tx_bytes(h, sizeof(hlt), 0) && st25r_cmd(h, ST25R_CMD_TRANSMIT_WITH_CRC);
    if (ok) {
        const uint32_t irq = st25r_wait_irq(h, ST25R_IRQ_TXE, ST25R_TIMEOUT_HALT_MS);
        ok = (irq & ST25R_IRQ_TXE) != 0;
    }
    st25r_unlock(h);
    return ok ? ESP_OK : ESP_FAIL;
}

const char *st25r_card_type_name(st25r_card_type_t type)
{
    switch (type) {
        case ST25R_CARD_MIFARE_CLASSIC_1K:
            return "MIFARE Classic 1K";
        case ST25R_CARD_MIFARE_CLASSIC_2K:
            return "MIFARE Classic 2K";
        case ST25R_CARD_MIFARE_CLASSIC_4K:
            return "MIFARE Classic 4K";
        case ST25R_CARD_MIFARE_ULTRALIGHT:
            return "MIFARE Ultralight / NTAG";
        case ST25R_CARD_MIFARE_PLUS:
            return "MIFARE Plus";
        case ST25R_CARD_MIFARE_DESFIRE:
            return "MIFARE DESFire";
        case ST25R_CARD_ISO14443_4:
            return "ISO14443-4";
        default:
            return "unknown";
    }
}
