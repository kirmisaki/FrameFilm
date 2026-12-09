#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wallet_ndef.h"
#include "wallet_ntag_writer.h"

static uint8_t image[924], snapshot[924];
static wallet_card_t target;
static size_t area_size, tlv_pos, writes, fail_at, cancel_at, corrupt_at;
static uint8_t first_page, last_page;
static atomic_bool cancelled;

esp_err_t hal_nfc_reader_transceive(const uint8_t *tx, uint16_t tx_len,
                                    uint8_t *rx, uint16_t *rx_len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    assert(tx_len == 2 && tx[0] == 0x30 && *rx_len == 16);
    assert(tx[1] >= 4 && (size_t)(tx[1] + 4) * 4 <= 16 + area_size);
    memcpy(rx, image + tx[1] * 4, 16);
    return ESP_OK;
}

esp_err_t hal_nfc_reader_ntag_write_page(uint8_t page, const uint8_t data[4])
{
    assert(page >= 4 && (size_t)(page + 1) * 4 <= 16 + area_size);
    assert(image[16 + tlv_pos] != 0x03 || writes == 0);
    if (++writes == fail_at) return -1;
    if (writes == 1) first_page = page;
    last_page = page;
    memcpy(image + page * 4, data, 4);
    if (writes == corrupt_at) image[page * 4 + 1] ^= 0x80;
    if (writes == cancel_at) atomic_store(&cancelled, true);
    return ESP_OK;
}

static void reset(uint8_t kind, uint8_t lock_page)
{
    writes = fail_at = cancel_at = corrupt_at = first_page = last_page = tlv_pos = 0;
    atomic_store(&cancelled, false);
    memset(image, 0, sizeof(image));
    area_size = wallet_ndef_area_size(kind);
    image[12] = 0xE1;
    image[13] = 0x10;
    image[14] = area_size / 8;
    image[(lock_page + 1) * 4 + 3] = 0xFF;
    target = (wallet_card_t){
        .kind = kind,
        .data_format = HAL_NFC_DATA_NTAG_PAGES,
        .mem_len = (lock_page + 2) * 4,
        .mem = snapshot,
    };
}

static wallet_ntag_write_result_t check(const uint8_t *message, size_t len)
{
    memcpy(snapshot, image, sizeof(snapshot));
    return wallet_ntag_check_blank(&target, message, len);
}

static wallet_ntag_write_result_t write(const uint8_t *message, size_t len)
{
    memcpy(snapshot, image, sizeof(snapshot));
    return wallet_ntag_write_blank(&target, message, len, &cancelled);
}

static void assert_message(const uint8_t *message, size_t size)
{
    const uint8_t *actual;
    size_t len;
    assert(wallet_ndef_find(image + 16, area_size, &actual, &len) == WALLET_NDEF_OK);
    assert(len == size && memcmp(actual, message, len) == 0);
}

static const uint8_t text[] = {0xD1, 1, 8, 'T', 2, 'e', 'n', 'H', 'e', 'l', 'l', 'o'};

static void test_213_factory_layout(void)
{
    reset(HAL_NFC_KIND_NTAG213, 0x28);
    const uint8_t factory[] = {0x01, 3, 0xA0, 0x0C, 0x34, 3, 0, 0xFE};
    memcpy(image + 16, factory, sizeof(factory));
    tlv_pos = 5;
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_OK && writes == 0);
    assert(write(text, sizeof(text)) == WALLET_NTAG_WRITE_OK);
    assert(first_page == 5 && last_page == 5);
    assert(memcmp(image + 16, factory, tlv_pos) == 0);
    assert_message(text, sizeof(text));
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_OCCUPIED);
}

static void test_interruption_and_retry(void)
{
    reset(HAL_NFC_KIND_NTAG213, 0x28);
    fail_at = 3;
    assert(write(text, sizeof(text)) == WALLET_NTAG_WRITE_IO_ERROR);
    assert(image[16] == 0xFE);
    uint8_t different[sizeof(text)];
    memcpy(different, text, sizeof(text));
    different[5] = 'd';
    assert(check(different, sizeof(different)) == WALLET_NTAG_WRITE_OCCUPIED);
    fail_at = 0;
    writes = 0;
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_OK);
    assert(write(text, sizeof(text)) == WALLET_NTAG_WRITE_OK);
    assert_message(text, sizeof(text));

    reset(HAL_NFC_KIND_NTAG213, 0x28);
    cancel_at = 2;
    assert(write(text, sizeof(text)) == WALLET_NTAG_WRITE_CANCELLED);
    assert(writes == 2 && image[16] == 0xFE);

    reset(HAL_NFC_KIND_NTAG213, 0x28);
    corrupt_at = 2;
    assert(write(text, sizeof(text)) == WALLET_NTAG_WRITE_IO_ERROR);
    assert(writes == 4 && image[16] == 0xFE);

    reset(HAL_NFC_KIND_NTAG213, 0x28);
    cancel_at = 5; /* The final write has already published the TLV. */
    assert(write(text, sizeof(text)) == WALLET_NTAG_WRITE_OK);
    assert(atomic_load(&cancelled));
    assert_message(text, sizeof(text));

    reset(HAL_NFC_KIND_NTAG213, 0x28);
    corrupt_at = 5;
    assert(write(text, sizeof(text)) == WALLET_NTAG_WRITE_IO_ERROR);
}

static void test_long_header_and_last_page(void)
{
    reset(HAL_NFC_KIND_NTAG216, 0xE2);
    uint8_t message[865] = {0xC2, 1, 0, 0, 3, 0x5A, 'x'};
    memset(message + 7, 'a', sizeof(message) - 7);
    /* Seven-byte NDEF prefix and 858-byte payload. */
    tlv_pos = 3;
    image[16 + tlv_pos] = 0xFE;
    assert(write(message, sizeof(message)) == WALLET_NTAG_WRITE_OK);
    assert(last_page == 4 && image[19] == 0x03 && image[20] == 0xFF);
    assert_message(message, sizeof(message));
}

static void test_preflight_rejections(void)
{
    reset(HAL_NFC_KIND_NTAG215, 0x82);
    image[15] = 0x0F;
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_READ_ONLY);
    image[15] = 0;
    image[10] = 0x10;
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_READ_ONLY);
    image[10] = 0x04; /* Static block-lock bit does not lock user pages. */
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_OK);
    image[0x82 * 4] = 0x01;
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_OK);
    uint8_t long_text[64] = {0xD1, 1, 60, 'T', 2, 'e', 'n'};
    memset(long_text + 7, 'x', sizeof(long_text) - 7);
    assert(check(long_text, sizeof(long_text)) == WALLET_NTAG_WRITE_READ_ONLY);
    image[0x83 * 4 + 3] = 0x86;
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_READ_ONLY);
    image[0x83 * 4 + 3] = 0xFF;
    image[0x83 * 4] = 0x80;
    assert(check(text, sizeof(text)) == WALLET_NTAG_WRITE_UNSUPPORTED);
    image[0x83 * 4] = 0;
    image[14] = 2; /* 16-byte CC area. */
    assert(check(long_text, sizeof(long_text)) == WALLET_NTAG_WRITE_NO_SPACE);
    assert(writes == 0);
}

int main(void)
{
    test_213_factory_layout();
    test_interruption_and_retry();
    test_long_header_and_last_page();
    test_preflight_rejections();
    puts("Physical NTAG writer tests passed");
    return 0;
}
