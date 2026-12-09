#ifndef __WALLET_NDEF_H__
#define __WALLET_NDEF_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    WALLET_NDEF_OK,
    WALLET_NDEF_EMPTY,
    WALLET_NDEF_INVALID,
    WALLET_NDEF_UNSUPPORTED,
    WALLET_NDEF_OCCUPIED,
    WALLET_NDEF_NO_SPACE,
} wallet_ndef_result_t;

typedef enum {
    WALLET_NDEF_PREVIEW_OTHER = 0,
    WALLET_NDEF_PREVIEW_TEXT,
    WALLET_NDEF_PREVIEW_URI,
} wallet_ndef_preview_t;

/* The area starts at Type 2 Tag page 4 and has the CC-advertised size. */
size_t wallet_ndef_area_size(uint8_t kind);
size_t wallet_ndef_text_capacity(size_t area_size);
size_t wallet_ndef_message_capacity(size_t area_size);
bool wallet_ndef_write_text(uint8_t *area, size_t area_size,
                            const uint8_t *text, size_t text_len);
bool wallet_ndef_write_message(uint8_t *area, size_t area_size,
                               const uint8_t *message, size_t message_len);

/* On success the returned message is a borrowed slice of area. */
wallet_ndef_result_t wallet_ndef_find(const uint8_t *area, size_t area_size,
                                     const uint8_t **message, size_t *message_len);

/* Replace a blank layout. A failure leaves area and the output offsets unchanged. */
wallet_ndef_result_t wallet_ndef_prepare_blank(uint8_t *area, size_t area_size,
                                              const uint8_t *message, size_t message_len,
                                              size_t *tlv_offset, size_t *write_end);

/* Replace a single valid NDEF or initialize a blank layout, preserving the TLV prefix.
 * Clears the old message tail on success. A failure leaves area unchanged. */
wallet_ndef_result_t wallet_ndef_replace_message(uint8_t *area, size_t area_size,
                                                const uint8_t *message, size_t message_len);

/* Preview only the first record. Output is NUL-terminated when space is available. */
wallet_ndef_preview_t wallet_ndef_preview(const uint8_t *message, size_t message_len,
                                        char *out, size_t out_size);

#endif
