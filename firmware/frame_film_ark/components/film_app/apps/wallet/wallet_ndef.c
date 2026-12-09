#include "wallet_ndef.h"

#include <string.h>

enum {
    TLV_NULL = 0x00,
    TLV_LOCK_CONTROL = 0x01,
    TLV_MEMORY_CONTROL = 0x02,
    TLV_NDEF = 0x03,
    TLV_PROPRIETARY = 0xFD,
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

static size_t utf8_scalar(const uint8_t *text, size_t len, uint32_t *scalar)
{
    uint8_t lead = text[0];
    if (lead < 0x80) {
        *scalar = lead;
        return 1;
    }
    if (lead < 0xC2 || lead > 0xF4) {
        return 0;
    }
    size_t width = lead < 0xE0 ? 2 : (lead < 0xF0 ? 3 : 4);
    if (width > len) {
        return 0;
    }
    uint32_t value = lead & (0x7F >> width);
    for (size_t i = 1; i < width; ++i) {
        if ((text[i] & 0xC0) != 0x80) {
            return 0;
        }
        value = (value << 6) | (text[i] & 0x3F);
    }
    const uint32_t minimum[] = { 0, 0, 0x80, 0x800, 0x10000 };
    if (value < minimum[width] || (value >= 0xD800 && value <= 0xDFFF) || value > 0x10FFFF) {
        return 0;
    }
    *scalar = value;
    return width;
}

static bool utf8_valid(const uint8_t *text, size_t len)
{
    for (size_t pos = 0; pos < len;) {
        uint32_t scalar;
        size_t width = utf8_scalar(text + pos, len - pos, &scalar);
        if (!width) {
            return false;
        }
        pos += width;
    }
    return true;
}

typedef struct {
    uint8_t flags;
    size_t type_len;
    const uint8_t *type;
    size_t payload_len;
    const uint8_t *payload;
} WalletNdefRecord_t;

static bool message_valid(const uint8_t *message, size_t message_len, WalletNdefRecord_t *first_record)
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

        if (first && first_record) {
            *first_record = (WalletNdefRecord_t){
                .flags = flags,
                .type_len = type_len,
                .type = message + pos,
                .payload_len = payload_len,
                .payload = message + pos + metadata_len,
            };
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

static void write_message_tlv(uint8_t *area, size_t area_size,
                              const uint8_t *message, size_t message_len)
{
    memmove(area + tlv_header_size(message_len), message, message_len);
    write_tlv(area, area_size, message_len);
}

bool wallet_ndef_write_message(uint8_t *area, size_t area_size,
                               const uint8_t *message, size_t message_len)
{
    if (!area || !message || message_len > wallet_ndef_message_capacity(area_size) ||
        !message_valid(message, message_len, NULL)) {
        return false;
    }
    write_message_tlv(area, area_size, message, message_len);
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

static bool read_tlv_length(const uint8_t *area, size_t area_size, size_t *pos, size_t *len)
{
    if (*pos == area_size) {
        return false;
    }
    *len = area[(*pos)++];
    if (*len == TLV_EXTENDED_LENGTH) {
        if (area_size - *pos < 2) {
            return false;
        }
        *len = ((size_t)area[*pos] << 8) | area[*pos + 1];
        *pos += 2;
        if (*len < TLV_EXTENDED_LENGTH || *len > TLV_MAX_LENGTH) {
            return false;
        }
    }
    return *len <= area_size - *pos;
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
        size_t len;
        if (!read_tlv_length(area, area_size, &pos, &len)) {
            return WALLET_NDEF_INVALID;
        }
        if (type == TLV_NDEF) {
            if (len == 0) {
                return WALLET_NDEF_EMPTY;
            }
            if (!message_valid(area + pos, len, NULL)) {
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

static wallet_ndef_result_t find_write_offset(const uint8_t *area, size_t area_size,
                                              bool allow_existing, size_t *tlv_offset)
{
    size_t offset = 0;
    bool found_ndef = false;
    for (size_t pos = 0; pos < area_size;) {
        size_t start = pos;
        uint8_t type = area[pos++];
        if (type == TLV_NULL) {
            continue;
        }
        if (type == TLV_TERMINATOR) {
            if (!found_ndef) {
                offset = start;
            }
            for (; pos < area_size; ++pos) {
                if (area[pos] != 0) {
                    return WALLET_NDEF_OCCUPIED;
                }
            }
            break;
        }

        size_t len;
        if (!read_tlv_length(area, area_size, &pos, &len)) {
            return WALLET_NDEF_INVALID;
        }
        if (type == TLV_NDEF) {
            if (len && !message_valid(area + pos, len, NULL)) {
                return WALLET_NDEF_INVALID;
            }
            if (len && !allow_existing) {
                return WALLET_NDEF_OCCUPIED;
            }
            if (found_ndef) {
                return WALLET_NDEF_INVALID;
            }
            found_ndef = true;
            offset = start;
        } else if (type == TLV_PROPRIETARY) {
            return WALLET_NDEF_OCCUPIED;
        } else if (type == TLV_LOCK_CONTROL || type == TLV_MEMORY_CONTROL) {
            if (found_ndef) {
                return WALLET_NDEF_INVALID;
            }
            wallet_ndef_result_t result = check_control_tlv(type, area + pos, len, area_size);
            if (result != WALLET_NDEF_OK) {
                return result;
            }
            offset = pos + len;
        } else {
            return WALLET_NDEF_UNSUPPORTED;
        }
        pos += len;
    }
    *tlv_offset = offset;
    return WALLET_NDEF_OK;
}

wallet_ndef_result_t wallet_ndef_replace_message(uint8_t *area, size_t area_size,
                                                const uint8_t *message, size_t message_len)
{
    if (!area || !message || !message_valid(message, message_len, NULL)) {
        return WALLET_NDEF_INVALID;
    }

    size_t offset;
    wallet_ndef_result_t result = find_write_offset(area, area_size, true, &offset);
    if (result != WALLET_NDEF_OK) {
        return result;
    }
    size_t remaining = area_size - offset;
    if (message_len > wallet_ndef_message_capacity(remaining)) {
        return WALLET_NDEF_NO_SPACE;
    }
    write_message_tlv(area + offset, remaining, message, message_len);
    return WALLET_NDEF_OK;
}

wallet_ndef_result_t wallet_ndef_prepare_blank(uint8_t *area, size_t area_size,
                                              const uint8_t *message, size_t message_len,
                                              size_t *tlv_offset, size_t *write_end)
{
    if (!area || !message || !tlv_offset || !write_end || !message_valid(message, message_len, NULL)) {
        return WALLET_NDEF_INVALID;
    }

    size_t offset;
    wallet_ndef_result_t result = find_write_offset(area, area_size, false, &offset);
    if (result != WALLET_NDEF_OK) {
        return result;
    }

    size_t remaining = area_size - offset;
    if (message_len > wallet_ndef_message_capacity(remaining)) {
        return WALLET_NDEF_NO_SPACE;
    }
    size_t span = tlv_header_size(message_len) + message_len;
    if (span < remaining) {
        ++span;
    }
    write_message_tlv(area + offset, span, message, message_len);
    *tlv_offset = offset;
    *write_end = offset + span;
    return WALLET_NDEF_OK;
}

static bool display_control(uint32_t scalar)
{
    return scalar < 0x20 || (scalar >= 0x7F && scalar <= 0x9F) ||
           scalar == 0x2028 || scalar == 0x2029;
}

static bool append_preview(char *out, size_t cap, size_t *used, const uint8_t *text, size_t len)
{
    for (size_t pos = 0; pos < len;) {
        uint32_t scalar;
        size_t width = utf8_scalar(text + pos, len - pos, &scalar);
        if (!width) {
            return false;
        }
        bool control = display_control(scalar);
        size_t display_width = control ? 1 : width;
        if (display_width > cap - *used) {
            return false;
        }
        if (control) {
            out[*used] = ' ';
        } else {
            memcpy(out + *used, text + pos, width);
        }
        *used += display_width;
        pos += width;
    }
    return true;
}

static void format_preview(char *out, size_t out_size, const char *prefix,
                           const uint8_t *text, size_t len)
{
    if (!out_size) {
        return;
    }
    size_t cap = out_size - 1;
    size_t used = 0;
    bool complete = append_preview(out, cap, &used, (const uint8_t *)prefix, strlen(prefix)) &&
                    append_preview(out, cap, &used, text, len);
    if (!complete && cap >= 3) {
        while (used > cap - 3) {
            do {
                --used;
            } while (((uint8_t)out[used] & 0xC0) == 0x80);
        }
        memcpy(out + used, "...", 3);
        used += 3;
    }
    out[used] = '\0';
}

static bool ascii_prefix(const uint8_t *data, size_t len, const char *prefix)
{
    size_t prefix_len = strlen(prefix);
    if (len <= prefix_len) {
        return false;
    }
    for (size_t i = 0; i < prefix_len; ++i) {
        uint8_t c = data[i];
        if (c >= 'A' && c <= 'Z') {
            c += 'a' - 'A';
        }
        if (c != (uint8_t)prefix[i]) {
            return false;
        }
    }
    return true;
}

wallet_ndef_preview_t wallet_ndef_preview(const uint8_t *message, size_t message_len,
                                        char *out, size_t out_size)
{
    if (!out) {
        out_size = 0;
    }
    if (out_size) {
        out[0] = '\0';
    }
    WalletNdefRecord_t record;
    if (!message || !message_valid(message, message_len, &record) ||
        (record.flags & (RECORD_CF | RECORD_TNF_MASK)) != TNF_WELL_KNOWN ||
        record.type_len != 1 || !record.payload_len) {
        return WALLET_NDEF_PREVIEW_OTHER;
    }

    uint8_t code = record.payload[0];
    const uint8_t *text = record.payload + 1;
    size_t len = record.payload_len - 1;
    if (record.type[0] == 'T') {
        size_t lang_len = code & 0x3F;
        if ((code & 0x80) || !lang_len || lang_len > len) {
            return WALLET_NDEF_PREVIEW_OTHER;
        }
        for (size_t i = 0; i < lang_len; ++i) {
            if (text[i] <= 0x20 || text[i] >= 0x7F) {
                return WALLET_NDEF_PREVIEW_OTHER;
            }
        }
        text += lang_len;
        len -= lang_len;
        if (!utf8_valid(text, len)) {
            return WALLET_NDEF_PREVIEW_OTHER;
        }
        format_preview(out, out_size, "", text, len);
        return WALLET_NDEF_PREVIEW_TEXT;
    }

    static const char *const prefixes[] = { "", "http://www.", "https://www.", "http://", "https://" };
    if (record.type[0] != 'U' || !len || code >= sizeof(prefixes) / sizeof(prefixes[0]) ||
        !utf8_valid(text, len)) {
        return WALLET_NDEF_PREVIEW_OTHER;
    }
    if (code == 0 && !ascii_prefix(text, len, "http://") && !ascii_prefix(text, len, "https://")) {
        return WALLET_NDEF_PREVIEW_OTHER;
    }
    format_preview(out, out_size, prefixes[code], text, len);
    return WALLET_NDEF_PREVIEW_URI;
}
