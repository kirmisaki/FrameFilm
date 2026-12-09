#ifndef __WALLET_NTAG_WRITER_H__
#define __WALLET_NTAG_WRITER_H__

#include <stddef.h>
#include <stdatomic.h>

#include "app_wallet_store.h"

typedef enum {
    WALLET_NTAG_WRITE_OK,
    WALLET_NTAG_WRITE_UNSUPPORTED,
    WALLET_NTAG_WRITE_READ_ONLY,
    WALLET_NTAG_WRITE_OCCUPIED,
    WALLET_NTAG_WRITE_NO_SPACE,
    WALLET_NTAG_WRITE_CANCELLED,
    WALLET_NTAG_WRITE_IO_ERROR,
} wallet_ntag_write_result_t;

/* Inspect a live physical tag image through CFG0, without RF traffic. */
wallet_ntag_write_result_t wallet_ntag_check_blank(const wallet_card_t *target,
                                                  const uint8_t *message, size_t message_len);

/* The caller must have reselected and read the confirmed target in the current NFC-A session. */
wallet_ntag_write_result_t wallet_ntag_write_blank(const wallet_card_t *target,
                                                  const uint8_t *message, size_t message_len,
                                                  const atomic_bool *cancel);

#endif
