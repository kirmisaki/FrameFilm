/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "st25r3916_priv.h"

static const uint8_t page_data[] = {1, 2, 3, 4};
static uint8_t frame[6];
static uint32_t first_irq;
static uint32_t trailing_irq;
static uint16_t fifo_bytes;
static uint8_t fifo_bits;
static uint8_t fifo_reply;
static bool locked;
static unsigned writes;
static bool rx_crc_enabled;

/* Satisfy other PCD paths when linking the production source. */
bool st25r_enable_osc(st25r_handle_t h)
{
    assert(h && false);
    return false;
}

bool st25r_reg_modify(st25r_handle_t h, uint16_t reg, uint8_t set, uint8_t clear)
{
    (void)h;
    (void)reg;
    (void)set;
    (void)clear;
    assert(false);
    return false;
}

bool st25r_irq_enable(st25r_handle_t h, uint32_t bits)
{
    return st25r_reg_modify(h, 0, 0, (uint8_t)bits);
}

bool st25r_irq_mask_all(st25r_handle_t h, uint32_t mask)
{
    return st25r_irq_enable(h, mask);
}

bool st25r_reg_set(st25r_handle_t h, uint16_t reg, uint8_t bits)
{
    return st25r_reg_modify(h, reg, bits, 0);
}

esp_err_t st25r_chip_init(st25r_handle_t h)
{
    assert(h && false);
    return ESP_FAIL;
}

bool st25r_field_off(st25r_handle_t h)
{
    assert(h && false);
    return false;
}

void vTaskDelay(unsigned ticks)
{
    (void)ticks;
    assert(false);
}

int64_t esp_timer_get_time(void)
{
    assert(false);
    return 0;
}

const char *esp_err_to_name(esp_err_t err)
{
    (void)err;
    return "";
}

void st25r_lock(st25r_handle_t h)
{
    assert(h && !locked);
    locked = true;
}

void st25r_unlock(st25r_handle_t h)
{
    assert(h && locked);
    locked = false;
}

bool st25r_reg_read8(st25r_handle_t h, uint16_t reg, uint8_t *value)
{
    assert(h && locked && reg == ST25R_REG_TIMER_EMV);
    *value = 0;
    return true;
}

bool st25r_reg_write16(st25r_handle_t h, uint16_t reg, uint16_t value)
{
    assert(h && locked && reg == ST25R_REG_NO_RESP_TIMER1 && value >= st25r_calc_nrt(10, false));
    return true;
}

bool st25r_reg_write8(st25r_handle_t h, uint16_t reg, uint8_t value)
{
    assert(h && locked && reg == ST25R_REG_ISO14443A && value == 0);
    return true;
}

bool st25r_reg_clear(st25r_handle_t h, uint16_t reg, uint8_t bits)
{
    assert(h && locked && reg == ST25R_REG_AUX_DEF && bits == ST25R_AUX_NO_CRC_RX);
    rx_crc_enabled = true;
    return true;
}

bool st25r_irq_clear(st25r_handle_t h)
{
    assert(h && locked);
    return true;
}

bool st25r_cmd(st25r_handle_t h, uint8_t cmd)
{
    assert(h && locked);
    assert(cmd == ST25R_CMD_CLEAR_FIFO || cmd == ST25R_CMD_TRANSMIT_WITH_CRC);
    if (cmd == ST25R_CMD_TRANSMIT_WITH_CRC) {
        assert(rx_crc_enabled);
        ++writes;
    }
    return true;
}

bool st25r_fifo_write(st25r_handle_t h, const uint8_t *data, uint16_t len)
{
    assert(h && locked && (len == sizeof(frame) || len == 2));
    memcpy(frame, data, len);
    return true;
}

bool st25r_tx_bytes(st25r_handle_t h, uint16_t bytes, uint8_t bits)
{
    assert(h && locked && (bytes == sizeof(frame) || bytes == 2) && bits == 0);
    return true;
}

uint32_t st25r_wait_irq(st25r_handle_t h, uint32_t bits, uint32_t timeout_ms)
{
    assert(h && locked && bits == (ST25R_IRQ_RXE | ST25R_IRQ_NRE) && timeout_ms >= 10);
    return first_irq; /* Includes flags accumulated before RXE or NRE. */
}

uint32_t st25r_wait_irq_ex(st25r_handle_t h, uint32_t bits, uint32_t timeout_ms, bool *timed_out)
{
    assert(h && locked && (bits & ST25R_IRQ_CRC) && timeout_ms >= 10);
    *timed_out = false;
    return first_irq;
}

bool st25r_irq_read(st25r_handle_t h, uint32_t *irq)
{
    assert(h && locked && (first_irq & ST25R_IRQ_RXE));
    *irq = trailing_irq;
    return true;
}

bool st25r_fifo_size(st25r_handle_t h, uint16_t *bytes, uint8_t *bits)
{
    assert(h && locked && (first_irq & ST25R_IRQ_RXE));
    *bytes = fifo_bytes;
    *bits = fifo_bits;
    return true;
}

bool st25r_fifo_read(st25r_handle_t h, uint8_t *reply, uint16_t len)
{
    assert(h && locked && len == 1 && fifo_bytes == 1 && fifo_bits == 4);
    *reply = fifo_reply;
    return true;
}

int main(void)
{
    struct st25r_dev dev = {.ready = true};
    assert(st25r_reader_ntag_write_page(&dev, 4, page_data) == ESP_ERR_INVALID_STATE);
    dev.reader_active = true;
    assert(st25r_reader_ntag_write_page(&dev, 3, page_data) == ESP_ERR_INVALID_ARG);
    assert(st25r_reader_ntag_write_page(&dev, 0xDE, page_data) == ESP_ERR_INVALID_ARG);
    assert(st25r_reader_ntag_write_page(&dev, 4, NULL) == ESP_ERR_INVALID_ARG);
    assert(writes == 0);

    first_irq = ST25R_IRQ_RXS | ST25R_IRQ_RXE | ST25R_IRQ_PAR;
    trailing_irq = ST25R_IRQ_CRC;
    fifo_bytes = 1;
    fifo_bits = 4;
    fifo_reply = 0xFA; /* FIFO holds the four on-air bits in the low nibble. */
    assert(st25r_reader_ntag_write_page(&dev, 0xDD, page_data) == ESP_OK);
    assert(frame[0] == 0xA2 && frame[1] == 0xDD && !memcmp(frame + 2, page_data, 4));

    const uint8_t naks[] = {0, 1, 4, 5};
    for (size_t i = 0; i < sizeof(naks); ++i) {
        fifo_reply = naks[i];
        assert(st25r_reader_ntag_write_page(&dev, 4, page_data) == ESP_ERR_NOT_ALLOWED);
    }

    fifo_reply = 2;
    assert(st25r_reader_ntag_write_page(&dev, 4, page_data) == ESP_ERR_INVALID_RESPONSE);
    fifo_reply = 0x0A;
    fifo_bits = 0;
    assert(st25r_reader_ntag_write_page(&dev, 4, page_data) == ESP_ERR_INVALID_RESPONSE);
    fifo_bits = 4;
    fifo_bytes = 2;
    assert(st25r_reader_ntag_write_page(&dev, 4, page_data) == ESP_ERR_INVALID_RESPONSE);
    fifo_bytes = 1;
    trailing_irq = ST25R_IRQ_ERR1;
    assert(st25r_reader_ntag_write_page(&dev, 4, page_data) == ESP_ERR_INVALID_RESPONSE);
    first_irq = ST25R_IRQ_NRE;
    assert(st25r_reader_ntag_write_page(&dev, 4, page_data) == ESP_ERR_TIMEOUT);

    /* CRC error still rejects an ordinary READ response. */
    const uint8_t read[] = {0x30, 0x04};
    uint8_t data[16];
    uint16_t size = sizeof(data);
    first_irq = ST25R_IRQ_RXE | ST25R_IRQ_CRC;
    assert(st25r_reader_transceive(&dev, read, sizeof(read), data, &size, 20) == ESP_ERR_INVALID_RESPONSE);
    assert(!locked);
    puts("NTAG reader WRITE frame, short responses and user page bounds passed");
}
