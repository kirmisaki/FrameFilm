#include "wallet_ndef.h"

#include <string.h>

enum {
    TLV_NULL = 0x00,
    TLV_LOCK_CONTROL = 0x01,
    TLV_MEMORY_CONTROL = 0x02,
    TLV_NDEF = 0x03,
    TLV_TERMINATOR = 0xFE,
    TLV_EXTENDED_LENGTH = 0xFF,
    TLV_MAX_LENGTH = 0xFFFE,
    TYPE2_DATA_OFFSET = 16,

    RECORD_MB = 0x80,
    RECORD_ME = 0x40,
    RECORD_CF = 0x20,
    RECORD_SR = 0x10,
    RECORD_IL = 0x08,
    RECORD_TNF_MASK = 0x07,
    TNF_EMPTY = 0,
    TNF_WELL_KNOWN = 1,
    TNF_UNKNOWN = 5,
    TNF_UNCHANGED = 6,
    TNF_RESERVED = 7,

    TEXT_LANG_SIZE = 2,
    TEXT_PAYLOAD_PREFIX_SIZE = 1 + TEXT_LANG_SIZE,
    TEXT_SHORT_OVERHEAD = 4 + TEXT_PAYLOAD_PREFIX_SIZE,
    TEXT_LONG_OVERHEAD = 7 + TEXT_PAYLOAD_PREFIX_SIZE,
    TEXT_SHORT_MAX = UINT8_MAX - TEXT_PAYLOAD_PREFIX_SIZE,
};

size_t wallet_ndef_area_size(uint8_t kind)
{
    switch (kind) {
        case 1: return 144;
        case 2: return 496;
        case 3: return 872;
        default: return 0;
    }
}

static size_t tlv_header_size(size_t message_len)
{
    return message_len < TLV_EXTENDED_LENGTH ? 2 : 4;
}

size_t wallet_ndef_message_capacity(size_t area_size)
{
    if (area_size >= 4 + TLV_MAX_LENGTH) {
        return TLV_MAX_LENGTH;
    }
    if (area_size >= 4 + TLV_EXTENDED_LENGTH) {
        return area_size - 4;
    }
    if (area_size >= 2 + TLV_EXTENDED_LENGTH - 1) {
        return TLV_EXTENDED_LENGTH - 1;
    }
    return area_size > 2 ? area_size - 2 : 0;
}

size_t wallet_ndef_text_capacity(size_t area_size)
{
    size_t message_capacity = wallet_ndef_message_capacity(area_size);
    if (message_capacity > TEXT_LONG_OVERHEAD + TEXT_SHORT_MAX) {
        return message_capacity - TEXT_LONG_OVERHEAD;
    }
    if (message_capacity >= TEXT_SHORT_OVERHEAD + TEXT_SHORT_MAX) {
        return TEXT_SHORT_MAX;
    }
    return message_capacity > TEXT_SHORT_OVERHEAD ? message_capacity - TEXT_SHORT_OVERHEAD : 0;
}

static bool utf8_valid(const uint8_t *text, size_t text_len)
{
    for (size_t pos = 0; pos < text_len;) {
        uint8_t lead = text[pos++];
        if (lead < 0x80) {
            continue;
        }
        if (lead < 0xC2 || lead > 0xF4) {
            return false;
        }
        size_t trailing = lead < 0xE0 ? 1 : (lead < 0xF0 ? 2 : 3);
        if (trailing > text_len - pos) {
            return false;
        }
        uint8_t first = text[pos];
        if ((lead == 0xE0 && first < 0xA0) || (lead == 0xED && first >= 0xA0) ||
            (lead == 0xF0 && first < 0x90) || (lead == 0xF4 && first >= 0x90)) {
            return false;
        }
        while (trailing-- > 0) {
            if ((text[pos++] & 0xC0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

static bool message_valid(const uint8_t *message, size_t message_len)
{
    size_t pos = 0;
    bool first = true;
    bool in_chunk = false;

    while (pos < message_len) {
        uint8_t flags = message[pos++];
        bool more_chunks = (flags & RECORD_CF) != 0;
        bool has_id = (flags & RECORD_IL) != 0;
        size_t payload_size_bytes = (flags & RECORD_SR) ? 1 : 4;
        if (((flags & RECORD_MB) != 0) != first ||
            ((flags & RECORD_ME) && more_chunks) ||
            message_len - pos < 1 + payload_size_bytes + has_id) {
            return false;
        }

        size_t type_len = message[pos++];
        uint32_t payload_len = 0;
        for (size_t i = 0; i < payload_size_bytes; ++i) {
            payload_len = (payload_len << 8) | message[pos++];
        }
        size_t id_len = has_id ? message[pos++] : 0;
        size_t metadata_len = type_len + id_len;
        if (metadata_len > message_len - pos || payload_len > message_len - pos - metadata_len) {
            return false;
        }

        uint8_t tnf = flags & RECORD_TNF_MASK;
        if (tnf == TNF_RESERVED ||
            (in_chunk && (tnf != TNF_UNCHANGED || type_len || has_id)) ||
            (!in_chunk && tnf == TNF_UNCHANGED) ||
            (tnf == TNF_EMPTY && (metadata_len || payload_len || more_chunks)) ||
            (tnf == TNF_UNKNOWN && type_len) ||
            (tnf >= TNF_WELL_KNOWN && tnf < TNF_UNKNOWN && !type_len)) {
            return false;
        }

        pos += metadata_len + payload_len;
        if (flags & RECORD_ME) {
            return pos == message_len;
        }
        in_chunk = more_chunks;
        first = false;
    }
    return false;
}

static void write_tlv(uint8_t *area, size_t area_size, size_t message_len)
{
    size_t header_size = tlv_header_size(message_len);
    area[0] = TLV_NDEF;
    if (header_size == 2) {
        area[1] = (uint8_t)message_len;
    } else {
        area[1] = TLV_EXTENDED_LENGTH;
        area[2] = (uint8_t)(message_len >> 8);
        area[3] = (uint8_t)message_len;
    }

    size_t end = header_size + message_len;
    if (end < area_size) {
        area[end++] = TLV_TERMINATOR;
        memset(area + end, 0, area_size - end);
    }
}

bool wallet_ndef_write_text(uint8_t *area, size_t area_size,
                            const uint8_t *text, size_t text_len)
{
    if (!area || (text_len && !text) || text_len > wallet_ndef_text_capacity(area_size)) {
        return false;
    }
    bool short_record = text_len <= TEXT_SHORT_MAX;
    size_t overhead = short_record ? TEXT_SHORT_OVERHEAD : TEXT_LONG_OVERHEAD;
    size_t message_len = overhead + text_len;
    if (message_len > wallet_ndef_message_capacity(area_size) || !utf8_valid(text, text_len)) {
        return false;
    }

    size_t payload_len = TEXT_PAYLOAD_PREFIX_SIZE + text_len;
    uint8_t *record = area + tlv_header_size(message_len);
    if (text_len) {
        memmove(record + overhead, text, text_len);
    }
    *record++ = RECORD_MB | RECORD_ME | (short_record ? RECORD_SR : 0) | TNF_WELL_KNOWN;
    *record++ = 1;
    if (!short_record) {
        *record++ = 0;
        *record++ = 0;
        *record++ = (uint8_t)(payload_len >> 8);
    }
    *record++ = (uint8_t)payload_len;
    *record++ = 'T';
    *record++ = TEXT_LANG_SIZE;
    *record++ = 'e';
    *record = 'n';
    write_tlv(area, area_size, message_len);
    return true;
}

bool wallet_ndef_write_message(uint8_t *area, size_t area_size,
                               const uint8_t *message, size_t message_len)
{
    if (!area || !message || message_len > wallet_ndef_message_capacity(area_size) ||
        !message_valid(message, message_len)) {
        return false;
    }
    memmove(area + tlv_header_size(message_len), message, message_len);
    write_tlv(area, area_size, message_len);
    return true;
}

static wallet_ndef_result_t check_control_tlv(uint8_t type, const uint8_t *value,
                                              size_t len, size_t area_size)
{
    if (len != 3) {
        return WALLET_NDEF_INVALID;
    }
    uint8_t offset = value[0] & 0x0F;
    size_t page_size = (size_t)1 << (value[2] & 0x0F);
    if (offset >= page_size) {
        return WALLET_NDEF_INVALID;
    }
    size_t start = (value[0] >> 4) * page_size + offset;
    size_t size = value[1] ? value[1] : 256;
    if (type == TLV_LOCK_CONTROL) {
        size = (size + 7) / 8;
    }
    /* NTAG21x dynamic lock bytes are beyond the CC-advertised data area. */
    if (start + size > TYPE2_DATA_OFFSET &&
        (start < TYPE2_DATA_OFFSET || start - TYPE2_DATA_OFFSET < area_size)) {
        return WALLET_NDEF_UNSUPPORTED;
    }
    return WALLET_NDEF_OK;
}

wallet_ndef_result_t wallet_ndef_find(const uint8_t *area, size_t area_size,
                                     const uint8_t **message, size_t *message_len)
{
    if (!message || !message_len) {
        return WALLET_NDEF_INVALID;
    }
    *message = NULL;
    *message_len = 0;
    if (!area) {
        return WALLET_NDEF_INVALID;
    }

    for (size_t pos = 0; pos < area_size;) {
        uint8_t type = area[pos++];
        if (type == TLV_NULL) {
            continue;
        }
        if (type == TLV_TERMINATOR) {
            break;
        }
        if (pos == area_size) {
            return WALLET_NDEF_INVALID;
        }
        size_t len = area[pos++];
        if (len == TLV_EXTENDED_LENGTH) {
            if (area_size - pos < 2) {
                return WALLET_NDEF_INVALID;
            }
            len = ((size_t)area[pos] << 8) | area[pos + 1];
            pos += 2;
            if (len < TLV_EXTENDED_LENGTH || len > TLV_MAX_LENGTH) {
                return WALLET_NDEF_INVALID;
            }
        }
        if (len > area_size - pos) {
            return WALLET_NDEF_INVALID;
        }
        if (type == TLV_NDEF) {
            if (len == 0) {
                return WALLET_NDEF_EMPTY;
            }
            if (!message_valid(area + pos, len)) {
                return WALLET_NDEF_INVALID;
            }
            *message = area + pos;
            *message_len = len;
            return WALLET_NDEF_OK;
        }
        if (type == TLV_LOCK_CONTROL || type == TLV_MEMORY_CONTROL) {
            wallet_ndef_result_t result = check_control_tlv(type, area + pos, len, area_size);
            if (result != WALLET_NDEF_OK) {
                return result;
            }
        }
        pos += len;
    }
    return WALLET_NDEF_EMPTY;
}
