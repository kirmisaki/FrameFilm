#include "wallet_ntag_writer.h"

#include <stdlib.h>
#include <string.h>

#include "wallet_ndef.h"

#define PAGE_BYTES          4u
#define DATA_PAGE           4u
#define DYNAMIC_LOCK_START  16u
#define READ_PAGES          4u
#define READ_COMMAND        0x30u
#define TLV_TERMINATOR      0xFEu

typedef struct {
    uint8_t *area;
    size_t size;
    size_t offset;
    size_t end;
} WalletNtagPlan_t;

static size_t model_lock_page(uint8_t kind)
{
    switch (kind) {
        case HAL_NFC_KIND_NTAG213: return 0x28;
        case HAL_NFC_KIND_NTAG215: return 0x82;
        case HAL_NFC_KIND_NTAG216: return 0xE2;
        default: return 0;
    }
}

static bool page_locked(const wallet_card_t *target, size_t lock_page, size_t page)
{
    /* NXP NTAG21x datasheet sections 8.5.2–8.5.3. Block-lock bits only freeze lock bits. */
    if (page < DYNAMIC_LOCK_START) {
        return (target->mem[10 + page / 8] & (1u << (page % 8))) != 0;
    }
    size_t pages_per_bit = target->kind == HAL_NFC_KIND_NTAG213 ? 2 : 16;
    size_t bit = (page - DYNAMIC_LOCK_START) / pages_per_bit;
    return (target->mem[lock_page * PAGE_BYTES + bit / 8] & (1u << (bit % 8))) != 0;
}

static size_t page_end(size_t pos)
{
    return (pos + PAGE_BYTES - 1) / PAGE_BYTES * PAGE_BYTES;
}

static bool all_zero(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        if (data[i] != 0) return false;
    }
    return true;
}

static bool staged_pages_match(const uint8_t *current, const WalletNtagPlan_t *plan)
{
    size_t first = page_end(plan->offset + 1);
    size_t end = page_end(plan->end);
    for (size_t pos = first; pos < end; pos += PAGE_BYTES) {
        if (!all_zero(current + pos, PAGE_BYTES) &&
            memcmp(current + pos, plan->area + pos, PAGE_BYTES) != 0) return false;
    }
    return all_zero(current + end, plan->size - end);
}

static bool resume_staged(const uint8_t *current, WalletNtagPlan_t *plan,
                          const uint8_t *message, size_t message_len)
{
    /* Reconstruct the plan only when the prefix still parses and every hidden page
       is either blank or exactly what this message would have staged. */
    for (size_t offset = 0; offset < plan->size; ++offset) {
        if (current[offset] != TLV_TERMINATOR) continue;
        if (!all_zero(current + offset + 1, page_end(offset + 1) - offset - 1)) continue;
        memcpy(plan->area, current, offset + 1);
        memset(plan->area + offset + 1, 0, plan->size - offset - 1);
        if (wallet_ndef_prepare_blank(plan->area, plan->size, message, message_len,
                                      &plan->offset, &plan->end) == WALLET_NDEF_OK &&
            plan->offset == offset && staged_pages_match(current, plan)) return true;
    }
    return false;
}

static wallet_ntag_write_result_t make_plan(const wallet_card_t *target, WalletNtagPlan_t *plan,
                                            const uint8_t *message, size_t message_len)
{
    if (!target || !target->mem || target->data_format != HAL_NFC_DATA_NTAG_PAGES) {
        return WALLET_NTAG_WRITE_UNSUPPORTED;
    }
    size_t lock_page = model_lock_page(target->kind);
    if (!lock_page || target->mem_len < (lock_page + 2) * PAGE_BYTES ||
        target->mem_len > (lock_page + 5) * PAGE_BYTES) return WALLET_NTAG_WRITE_UNSUPPORTED;

    const uint8_t *cc = target->mem + (DATA_PAGE - 1) * PAGE_BYTES;
    plan->size = (size_t)cc[2] * 8;
    if (cc[0] != 0xE1 || cc[1] != 0x10 || plan->size < READ_PAGES * PAGE_BYTES ||
        plan->size > wallet_ndef_area_size(target->kind)) return WALLET_NTAG_WRITE_UNSUPPORTED;

    const uint8_t *cfg0 = target->mem + (lock_page + 1) * PAGE_BYTES;
    if (cc[3] != 0 || cfg0[3] <= lock_page + 4) return WALLET_NTAG_WRITE_READ_ONLY;
    if ((cfg0[0] & 0xC0) != 0) return WALLET_NTAG_WRITE_UNSUPPORTED; /* ASCII mirrors */

    const uint8_t *current = target->mem + DATA_PAGE * PAGE_BYTES;
    plan->area = malloc(plan->size);
    if (!plan->area) return WALLET_NTAG_WRITE_IO_ERROR;
    memcpy(plan->area, current, plan->size);
    wallet_ndef_result_t status = wallet_ndef_prepare_blank(plan->area, plan->size,
                                                           message, message_len,
                                                           &plan->offset, &plan->end);
    if (status == WALLET_NDEF_OCCUPIED && !resume_staged(current, plan, message, message_len)) {
        return WALLET_NTAG_WRITE_OCCUPIED;
    }
    if (status == WALLET_NDEF_NO_SPACE) return WALLET_NTAG_WRITE_NO_SPACE;
    if (status != WALLET_NDEF_OK && status != WALLET_NDEF_OCCUPIED) {
        return WALLET_NTAG_WRITE_UNSUPPORTED;
    }

    for (size_t page = plan->offset / PAGE_BYTES; page < page_end(plan->end) / PAGE_BYTES; ++page) {
        if (page_locked(target, lock_page, DATA_PAGE + page)) return WALLET_NTAG_WRITE_READ_ONLY;
    }
    return WALLET_NTAG_WRITE_OK;
}

wallet_ntag_write_result_t wallet_ntag_check_blank(const wallet_card_t *target,
                                                  const uint8_t *message, size_t message_len)
{
    WalletNtagPlan_t plan = {0};
    wallet_ntag_write_result_t result = make_plan(target, &plan, message, message_len);
    free(plan.area);
    return result;
}

static bool verify_pages(const WalletNtagPlan_t *plan, size_t pos, size_t end)
{
    while (pos < end) {
        uint8_t data[READ_PAGES * PAGE_BYTES];
        size_t start = pos;
        if (start + sizeof(data) > plan->size) start = plan->size - sizeof(data);
        uint8_t cmd[2] = {READ_COMMAND, DATA_PAGE + start / PAGE_BYTES};
        uint16_t len = sizeof(data);
        if (hal_nfc_reader_transceive(cmd, sizeof(cmd), data, &len, 50) != ESP_OK ||
            len != sizeof(data)) return false;
        size_t next = start + sizeof(data);
        if (next > end) next = end;
        if (memcmp(plan->area + pos, data + pos - start, next - pos) != 0) return false;
        pos = next;
    }
    return true;
}

static bool is_cancelled(const atomic_bool *cancel)
{
    return cancel && atomic_load(cancel);
}

static wallet_ntag_write_result_t write_plan(const wallet_card_t *target, WalletNtagPlan_t *plan,
                                             const atomic_bool *cancel)
{
    const uint8_t *current = target->mem + DATA_PAGE * PAGE_BYTES;
    size_t first = plan->offset / PAGE_BYTES * PAGE_BYTES;
    size_t end = page_end(plan->end);
    uint8_t page = DATA_PAGE + first / PAGE_BYTES;
    uint8_t *activation = plan->area + first;
    uint8_t final_page[PAGE_BYTES];
    memcpy(final_page, activation, sizeof(final_page));

    /* Hide the whole TLV until the last WRITE, even when its header spans two pages. */
    activation[plan->offset - first] = TLV_TERMINATOR;
    memset(plan->area + plan->offset + 1, 0, first + PAGE_BYTES - plan->offset - 1);
    if (is_cancelled(cancel)) return WALLET_NTAG_WRITE_CANCELLED;
    if (memcmp(current + first, activation, PAGE_BYTES) != 0) {
        if (hal_nfc_reader_ntag_write_page(page, activation) != ESP_OK ||
            !verify_pages(plan, first, first + PAGE_BYTES)) return WALLET_NTAG_WRITE_IO_ERROR;
    }

    for (size_t pos = first + PAGE_BYTES; pos < end; pos += PAGE_BYTES) {
        if (is_cancelled(cancel)) return WALLET_NTAG_WRITE_CANCELLED;
        if (memcmp(current + pos, plan->area + pos, PAGE_BYTES) != 0 &&
            hal_nfc_reader_ntag_write_page(DATA_PAGE + pos / PAGE_BYTES, plan->area + pos) != ESP_OK) {
            return WALLET_NTAG_WRITE_IO_ERROR;
        }
    }
    if (is_cancelled(cancel)) return WALLET_NTAG_WRITE_CANCELLED;
    if (!verify_pages(plan, first, end)) return WALLET_NTAG_WRITE_IO_ERROR;
    if (is_cancelled(cancel)) return WALLET_NTAG_WRITE_CANCELLED;
    if (hal_nfc_reader_ntag_write_page(page, final_page) != ESP_OK) return WALLET_NTAG_WRITE_IO_ERROR;
    memcpy(activation, final_page, sizeof(final_page));
    return verify_pages(plan, first, end) ? WALLET_NTAG_WRITE_OK : WALLET_NTAG_WRITE_IO_ERROR;
}

wallet_ntag_write_result_t wallet_ntag_write_blank(const wallet_card_t *target,
                                                  const uint8_t *message, size_t message_len,
                                                  const atomic_bool *cancel)
{
    if (is_cancelled(cancel)) return WALLET_NTAG_WRITE_CANCELLED;
    WalletNtagPlan_t plan = {0};
    wallet_ntag_write_result_t result = make_plan(target, &plan, message, message_len);
    if (result == WALLET_NTAG_WRITE_OK) result = write_plan(target, &plan, cancel);
    free(plan.area);
    return result;
}
