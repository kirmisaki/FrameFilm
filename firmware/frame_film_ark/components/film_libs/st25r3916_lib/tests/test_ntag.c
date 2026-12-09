#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "st25r3916_priv.h"

static bool locked;
static unsigned locks_taken;
static uint8_t tx[16];
static uint8_t bits;

void st25r_lock(st25r_handle_t h)
{
    (void)h;
    assert(!locked);
    locked = true;
    ++locks_taken;
}

void st25r_unlock(st25r_handle_t h)
{
    (void)h;
    assert(locked);
    locked = false;
}

esp_err_t st25r_picc_begin(st25r_handle_t h, const st25r_picc_config_t *cfg)
{
    /* This is where the PICC first sees the initialized image. */
    assert(h->ntag.mem[16] == 0x55);
    assert(h->ntag.mem[h->ntag.last_user * 4 + 3] == 0x55);
    h->emu.cb = cfg->callback;
    h->emu.running = true;
    return ESP_OK;
}

esp_err_t st25r_picc_end(st25r_handle_t h)
{
    h->emu.running = false;
    return ESP_OK;
}

bool st25r_reg_write8(st25r_handle_t h, uint16_t reg, uint8_t value)
{
    (void)h;
    (void)reg;
    (void)value;
    assert(locked);
    return true;
}

bool st25r_cmd(st25r_handle_t h, uint8_t cmd)
{
    (void)h;
    assert(locked);
    if (cmd == ST25R_CMD_CLEAR_FIFO) {
        memset(tx, 0, sizeof(tx));
    }
    return true;
}

bool st25r_fifo_write(st25r_handle_t h, const uint8_t *data, uint16_t len)
{
    (void)h;
    assert(locked && len <= sizeof(tx));
    memcpy(tx, data, len);
    return true;
}

bool st25r_tx_bytes(st25r_handle_t h, uint16_t bytes, uint8_t trailing_bits)
{
    (void)h;
    (void)bytes;
    assert(locked);
    bits = trailing_bits;
    return true;
}

static void rf_frame(st25r_handle_t h, const uint8_t *data, uint16_t len)
{
    st25r_lock(h);
    assert(h->emu.cb(h, ST25R_PICC_EVT_FRAME, data, len, NULL));
    st25r_unlock(h);
}

static void rf_write(st25r_handle_t h, uint8_t page, uint8_t ack)
{
    const uint8_t command[] = {0xA2, page, 0x12, 0x34, 0x56, 0x78};
    rf_frame(h, command, sizeof(command));
    assert(bits == 4 && tx[0] == ack);
}

static void test_variant(st25r_ntag_type_t type, uint8_t last_user, size_t data_size, unsigned mode)
{
    struct st25r_dev h = {.ready = true};
    uint8_t image[ST25R_NTAG_MAX_MEMORY];
    uint8_t data[ST25R_NTAG_MAX_MEMORY] = {0};
    size_t len = 99;
    assert(st25r_ntag_read_data_area(NULL, data, sizeof(data), &len) == ESP_ERR_INVALID_STATE);
    assert(len == 0);
    assert(st25r_ntag_read_data_area(&h, data, sizeof(data), &len) == ESP_ERR_INVALID_STATE);
    assert(len == 0);
    memset(image, 0x55, sizeof(image));
    const uint16_t user_end = (uint16_t)((last_user + 1u) * 4u);
    st25r_ntag_config_t cfg = {
        .type = type, .initial_image = image, .initial_image_len = user_end - 1,
        .writable = mode != 0, .capture_writes = mode == 2,
    };
    assert(st25r_ntag_begin(&h, &cfg) == ESP_ERR_INVALID_SIZE);
    cfg.initial_image_len = user_end;
    assert(st25r_ntag_begin(&h, &cfg) == ESP_OK);

    const uint8_t read_cc[] = {0x30, 3};
    rf_frame(&h, read_cc, sizeof(read_cc));
    assert(bits == 0 && tx[3] == (mode == 0 ? 0x0F : 0));
    rf_write(&h, 3, 0x00);
    rf_write(&h, last_user + 1, 0x00);
    rf_write(&h, 4, mode == 0 ? 0x00 : 0x0A);
    rf_write(&h, last_user, mode == 0 ? 0x00 : 0x0A);
    const uint8_t read_last[] = {0x30, last_user};
    rf_frame(&h, read_last, sizeof(read_last));
    assert(tx[0] == (mode == 0 ? 0x55 : 0x12));

    assert(st25r_ntag_read_data_area(&h, data, data_size - 1, &len) == ESP_ERR_INVALID_SIZE);
    assert(len == 0 && data[0] == 0);
    unsigned before = locks_taken;
    assert(st25r_ntag_read_data_area(&h, data, sizeof(data), &len) == ESP_OK);
    assert(locks_taken == before + 1 && !locked);
    assert(len == data_size && data[0] == (mode == 0 ? 0x55 : 0x12));
    assert(data[data_size - 1] == ((mode != 0 && user_end == 16 + len) ? 0x78 : 0x55));
    assert(data[data_size] == 0);
    assert(h.ntag.dirty == (mode == 2) && h.ntag.writable == (mode != 0));

    bool changed;
    if (mode != 2) {
        assert(st25r_ntag_capture(&h, image, sizeof(image), true, &changed) == ESP_ERR_INVALID_STATE);
        assert(image[16] == 0x55 && image[user_end - 1] == 0x55);
    } else {
        assert(st25r_ntag_capture(&h, image, user_end - 1, true, &changed) == ESP_ERR_INVALID_SIZE);
        assert(st25r_ntag_capture(&h, image, user_end, false, &changed) == ESP_OK && changed);
        assert(image[15] == 0x55 && image[16] == 0x12);
        assert(image[user_end - 1] == 0x78 && image[user_end] == 0x55);
        const uint8_t compat[] = {0x3E, 5};
        const uint8_t compat_data[16] = {1, 2, 3, 4, 5};
        rf_frame(&h, compat, sizeof(compat));
        assert(bits == 4 && tx[0] == 0x0A);
        rf_frame(&h, compat_data, sizeof(compat_data));
        assert(bits == 4 && tx[0] == 0x0A);
        assert(st25r_ntag_capture(&h, image, user_end, false, &changed) == ESP_OK && changed);
        assert(image[20] == 1 && image[23] == 4 && image[24] == 0x55);
        rf_write(&h, 4, 0x0A); /* same data leaves dirty clear */
        rf_frame(&h, compat, sizeof(compat));
        assert(bits == 4 && tx[0] == 0x0A);
        assert(st25r_ntag_capture(&h, image, user_end, true, &changed) == ESP_OK && !changed);
        rf_frame(&h, compat_data, sizeof(compat_data));
        assert(bits == 4 && tx[0] == 0x00);
        rf_write(&h, 5, 0x00);
        rf_frame(&h, read_cc, sizeof(read_cc));
        assert(tx[3] == 0x0F);
        assert(st25r_ntag_read_data_area(&h, data, sizeof(data), &len) == ESP_OK);
        assert(len == data_size && !h.ntag.dirty && !h.ntag.writable);
    }
    if (mode == 1) {
        assert(st25r_ntag_capture(&h, image, user_end - 1, true, NULL) == ESP_ERR_INVALID_SIZE);
        assert(st25r_ntag_capture(&h, image, user_end, true, NULL) == ESP_OK);
        assert(image[15] == 0x55 && image[16] == 0x12);
        assert(image[user_end - 1] == 0x78 && image[user_end] == 0x55);
        rf_write(&h, 5, 0x00);
    }
    assert(st25r_ntag_end(&h) == ESP_OK);
    assert(st25r_ntag_read_data_area(&h, data, sizeof(data), &len) == ESP_ERR_INVALID_STATE);
    assert(len == 0);
}

int main(void)
{
    for (unsigned mode = 0; mode < 3; ++mode) {
        test_variant(ST25R_NTAG_213, 39, 144, mode);
        test_variant(ST25R_NTAG_215, 129, 496, mode);
        test_variant(ST25R_NTAG_216, 225, 872, mode);
    }
    puts("NTAG213/215/216 write modes and CC data area passed");
    return 0;
}
