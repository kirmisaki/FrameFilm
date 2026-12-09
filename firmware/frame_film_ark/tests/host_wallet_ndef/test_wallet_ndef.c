#include "wallet_ndef.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void assert_found(const uint8_t *area, size_t area_size, size_t offset, size_t len)
{
    const uint8_t *message = NULL;
    size_t message_len = 0;
    assert(wallet_ndef_find(area, area_size, &message, &message_len) == WALLET_NDEF_OK);
    assert(message == area + offset);
    assert(message_len == len);
}

static void assert_find_error(const uint8_t *area, size_t area_size, wallet_ndef_result_t result)
{
    const uint8_t *message = area;
    size_t message_len = 1;
    assert(wallet_ndef_find(area, area_size, &message, &message_len) == result);
    assert(!message);
    assert(message_len == 0);
}

static void test_text(void)
{
    uint8_t area[872];
    const uint8_t text[] = { 'A', 0xE7, 0x94, 0xB5 };
    const uint8_t golden[] = {
        0x03, 11, 0xD1, 1, 7, 'T', 2, 'e', 'n', 'A', 0xE7, 0x94, 0xB5, 0xFE,
    };
    assert(wallet_ndef_write_text(area, sizeof(area), text, sizeof(text)));
    assert(memcmp(area, golden, sizeof(golden)) == 0);
    assert_found(area, sizeof(area), 2, 11);

    const uint8_t empty[] = { 0x03, 7, 0xD1, 1, 3, 'T', 2, 'e', 'n' };
    assert(!wallet_ndef_write_text(area, sizeof(empty) - 1, NULL, 0));
    assert(wallet_ndef_write_text(area, sizeof(empty), NULL, 0));
    assert(memcmp(area, empty, sizeof(empty)) == 0);
    assert_found(area, sizeof(empty), 2, 7);

    const uint8_t invalid_utf8[][4] = {
        { 0xC0, 0x80, 0, 0 }, { 0xED, 0xA0, 0x80, 0 },
        { 0xF4, 0x90, 0x80, 0x80 }, { 0xF0, 0x80, 0x80, 0x80 },
    };
    for (size_t i = 0; i < sizeof(invalid_utf8) / sizeof(invalid_utf8[0]); ++i) {
        assert(!wallet_ndef_write_text(area, sizeof(area), invalid_utf8[i], sizeof(invalid_utf8[i])));
    }
    assert(!wallet_ndef_write_text(area, sizeof(area), text, sizeof(text) - 1));
    assert(memcmp(area, empty, sizeof(empty)) == 0);
}

static void test_boundaries(void)
{
    uint8_t area[873], text[872];
    memset(text, 'x', sizeof(text));
    const size_t model_sizes[] = { 144, 496, 872 };
    const size_t text_caps[] = { 135, 482, 858 };
    const size_t message_caps[] = { 142, 492, 868 };
    assert(wallet_ndef_area_size(0) == 0);
    for (size_t i = 0; i < sizeof(model_sizes) / sizeof(model_sizes[0]); ++i) {
        size_t area_size = wallet_ndef_area_size((uint8_t)(i + 1));
        assert(area_size == model_sizes[i]);
        assert(wallet_ndef_text_capacity(area_size) == text_caps[i]);
        assert(wallet_ndef_message_capacity(area_size) == message_caps[i]);
        area[area_size] = 0xA5;
        assert(wallet_ndef_write_text(area, area_size, text, text_caps[i]));
        assert(!wallet_ndef_write_text(area, area_size, text, text_caps[i] + 1));
        assert(area[area_size - 1] == 'x');
        assert(area[area_size] == 0xA5);
        assert_found(area, area_size, area_size - message_caps[i], message_caps[i]);
    }

    assert(wallet_ndef_text_capacity(258) == 247);
    assert(wallet_ndef_text_capacity(265) == 252);
    assert(wallet_ndef_write_text(area, 256, text, 247));
    assert(area[1] == 254 && area[2] == 0xD1);
    assert(wallet_ndef_write_text(area, 259, text, 248));
    assert(area[1] == 0xFF && area[2] == 0 && area[3] == 255 && area[4] == 0xD1);
    assert(wallet_ndef_write_text(area, 263, text, 252));
    assert(area[4] == 0xD1 && area[6] == 255);
    assert(wallet_ndef_text_capacity(267) == 253);
    assert(wallet_ndef_write_text(area, 267, text, 253));
    assert(area[1] == 0xFF && area[2] == 1 && area[3] == 7 && area[4] == 0xC1);
    const uint8_t long_header[] = { 0xC1, 1, 0, 0, 1, 0, 'T', 2, 'e', 'n' };
    assert(memcmp(area + 4, long_header, sizeof(long_header)) == 0);
    assert_found(area, 267, 4, 263);
    assert(wallet_ndef_write_message(area, 267, area + 4, 263));
    assert(memcmp(area + 4, long_header, sizeof(long_header)) == 0);
    assert_found(area, 267, 4, 263);
}

static void test_extract(void)
{
    uint8_t area[144] = {
        0x00, 0x01, 3, 0xA0, 0x0C, 0x34,   /* Dynamic lock bytes start at 160. */
        0xFD, 1, 0x03,                        /* Proprietary TLV with a fake NDEF tag. */
        0x03, 7, 0xD1, 1, 3, 'U', 4, 'a', 'b', 0xFE,
    };
    assert_found(area, sizeof(area), 11, 7);
    area[3] = 0x90;
    assert_find_error(area, sizeof(area), WALLET_NDEF_UNSUPPORTED);
    area[1] = 0x02;
    assert_find_error(area, sizeof(area), WALLET_NDEF_UNSUPPORTED);
    area[2] = 2;
    assert_find_error(area, sizeof(area), WALLET_NDEF_INVALID);

    const uint8_t empty[] = { 0x03, 0, 0xFE };
    const uint8_t terminator[] = { 0, 0xFE, 0x03, 3, 0xD0, 0, 0 };
    const uint8_t truncated[] = { 0x03, 0xFF, 0 };
    const uint8_t overstated[] = { 0x03, 4, 0xD0, 0, 0 };
    const uint8_t noncanonical[] = { 0x03, 0xFF, 0, 3, 0xD0, 0, 0 };
    assert_find_error(empty, sizeof(empty), WALLET_NDEF_EMPTY);
    assert_find_error(terminator, sizeof(terminator), WALLET_NDEF_EMPTY);
    assert_find_error(truncated, sizeof(truncated), WALLET_NDEF_INVALID);
    assert_find_error(overstated, sizeof(overstated), WALLET_NDEF_INVALID);
    assert_find_error(noncanonical, sizeof(noncanonical), WALLET_NDEF_INVALID);
}

static void test_message(void)
{
    uint8_t area[144];
    const uint8_t uri[] = { 0xD1, 1, 3, 'U', 4, 'a', 'b' };
    assert(wallet_ndef_write_message(area, sizeof(area), uri, sizeof(uri)));
    assert_found(area, sizeof(area), 2, sizeof(uri));
    assert(memcmp(area + 2, uri, sizeof(uri)) == 0 && area[9] == 0xFE);

    const uint8_t empty[] = { 0xD0, 0, 0 };
    assert(wallet_ndef_write_message(area, 5, empty, sizeof(empty)));
    assert_found(area, 5, 2, sizeof(empty));
    assert(!wallet_ndef_write_message(area, 4, empty, sizeof(empty)));
    const uint8_t android_empty[] = { 0xD8, 0, 0, 0 };
    assert(wallet_ndef_write_message(area, 6, android_empty, sizeof(android_empty)));
    assert_found(area, 6, 2, sizeof(android_empty));

    const uint8_t multi[] = {
        0x99, 1, 1, 1, 'U', 'i', 4, 0x55, 0, 1, 5,
    };
    const uint8_t chunked[] = {
        0xB1, 1, 1, 'U', 4, 0x56, 0, 2, 'a', 'b',
    };
    assert(wallet_ndef_write_message(area, sizeof(area), multi, sizeof(multi)));
    assert_found(area, sizeof(area), 2, sizeof(multi));
    assert(wallet_ndef_write_message(area, sizeof(area), chunked, sizeof(chunked)));
    assert_found(area, sizeof(area), 2, sizeof(chunked));

    const uint8_t invalid[][6] = {
        { 0x50, 0, 0 }, { 0x90, 0, 0 }, { 0xD6, 0, 0 }, { 0xD7, 0, 0 },
        { 0xD5, 1, 0 }, { 0xD1, 0, 0 }, { 0xD0, 0, 1 }, { 0xD1, 1, 5 },
        { 0xD9, 1, 0, 4 }, { 0xF1, 1, 1, 'T' }, { 0xC1, 1, 0xFF, 0xFF, 0xFF, 0xFF },
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        uint8_t wrapped[2 + sizeof(invalid[i])] = { 0x03, sizeof(invalid[i]) };
        memcpy(wrapped + 2, invalid[i], sizeof(invalid[i]));
        assert(!wallet_ndef_write_message(area, sizeof(area), invalid[i], sizeof(invalid[i])));
        assert_find_error(wrapped, sizeof(wrapped), WALLET_NDEF_INVALID);
    }
    const uint8_t duplicate_mb[] = { 0x90, 0, 0, 0xD0, 0, 0 };
    const uint8_t trailing[] = { 0xD0, 0, 0, 0 };
    assert(!wallet_ndef_write_message(area, sizeof(area), duplicate_mb, sizeof(duplicate_mb)));
    assert(!wallet_ndef_write_message(area, sizeof(area), trailing, sizeof(trailing)));
    assert(!wallet_ndef_write_message(area, sizeof(area), trailing, 0));
}

static void test_preview_text(void)
{
    char out[32];
    const uint8_t text[] = {
        0x91, 1, 11, 'T', 2, 'e', 'n',
        'A', 0xE7, 0x94, 0xB5, '\n', 0, 0xC2, 0x85,
        0x50, 0, 0,
    };
    assert(wallet_ndef_preview(text, sizeof(text), out, sizeof(out)) == WALLET_NDEF_PREVIEW_TEXT);
    assert(strcmp(out, "A\xE7\x94\xB5   ") == 0);
    assert(wallet_ndef_preview(text, sizeof(text), out, 7) == WALLET_NDEF_PREVIEW_TEXT);
    assert(strcmp(out, "A...") == 0);
    assert(wallet_ndef_preview(text, sizeof(text), out, 5) == WALLET_NDEF_PREVIEW_TEXT);
    assert(strcmp(out, "A...") == 0);
    assert(wallet_ndef_preview(text, sizeof(text), out, 3) == WALLET_NDEF_PREVIEW_TEXT);
    assert(strcmp(out, "A") == 0);
    assert(wallet_ndef_preview(text, sizeof(text), NULL, 0) == WALLET_NDEF_PREVIEW_TEXT);

    const uint8_t empty[] = { 0xD1, 1, 3, 'T', 2, 'e', 'n' };
    assert(wallet_ndef_preview(empty, sizeof(empty), out, sizeof(out)) == WALLET_NDEF_PREVIEW_TEXT);
    assert(out[0] == '\0');
    const uint8_t utf16[] = { 0xD1, 1, 4, 'T', 0x82, 'e', 'n', 'A' };
    assert(wallet_ndef_preview(utf16, sizeof(utf16), out, sizeof(out)) == WALLET_NDEF_PREVIEW_OTHER);
    const uint8_t invalid[] = { 0xD1, 1, 5, 'T', 2, 'e', 'n', 'A', 0xFF };
    assert(wallet_ndef_preview(invalid, sizeof(invalid), out, 1) == WALLET_NDEF_PREVIEW_OTHER);
    const uint8_t wrong_lang_len[] = { 0xD1, 1, 2, 'T', 2, 'e' };
    assert(wallet_ndef_preview(wrong_lang_len, sizeof(wrong_lang_len), out, sizeof(out)) == WALLET_NDEF_PREVIEW_OTHER);

    uint8_t area[496], body[300];
    memset(body, 'z', sizeof(body));
    assert(wallet_ndef_write_text(area, sizeof(area), body, sizeof(body)));
    const uint8_t *message;
    size_t len;
    assert(wallet_ndef_find(area, sizeof(area), &message, &len) == WALLET_NDEF_OK);
    assert(wallet_ndef_preview(message, len, out, 6) == WALLET_NDEF_PREVIEW_TEXT);
    assert(strcmp(out, "zz...") == 0);
}

static void test_preview_uri(void)
{
    char out[32];
    uint8_t uri[] = { 0xD1, 1, 2, 'U', 1, 'a' };
    const char *expected[] = { "http://www.a", "https://www.a", "http://a", "https://a" };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        uri[4] = (uint8_t)(i + 1);
        assert(wallet_ndef_preview(uri, sizeof(uri), out, sizeof(out)) == WALLET_NDEF_PREVIEW_URI);
        assert(strcmp(out, expected[i]) == 0);
    }
    assert(wallet_ndef_preview(uri, sizeof(uri), out, 8) == WALLET_NDEF_PREVIEW_URI);
    assert(strcmp(out, "http...") == 0);
    uri[4] = 5;
    assert(wallet_ndef_preview(uri, sizeof(uri), out, sizeof(out)) == WALLET_NDEF_PREVIEW_OTHER);
    assert(out[0] == '\0');

    const uint8_t literal[] = { 0xD1, 1, 10, 'U', 0, 'H', 't', 't', 'p', 's', ':', '/', '/', 'a' };
    assert(wallet_ndef_preview(literal, sizeof(literal), out, sizeof(out)) == WALLET_NDEF_PREVIEW_URI);
    assert(strcmp(out, "Https://a") == 0);
    const uint8_t not_http[] = { 0xD1, 1, 7, 'U', 0, 'f', 't', 'p', ':', '/', '/' };
    assert(wallet_ndef_preview(not_http, sizeof(not_http), out, sizeof(out)) == WALLET_NDEF_PREVIEW_OTHER);
    const uint8_t chunked[] = { 0xB1, 1, 1, 'U', 4, 0x56, 0, 1, 'a' };
    assert(wallet_ndef_preview(chunked, sizeof(chunked), out, sizeof(out)) == WALLET_NDEF_PREVIEW_OTHER);
    const uint8_t other_first[] = { 0x90, 0, 0, 0x51, 1, 2, 'U', 4, 'a' };
    assert(wallet_ndef_preview(other_first, sizeof(other_first), out, sizeof(out)) == WALLET_NDEF_PREVIEW_OTHER);
    assert(wallet_ndef_preview(literal, sizeof(literal) - 1, out, sizeof(out)) == WALLET_NDEF_PREVIEW_OTHER);
}

static void test_prepare_blank(void)
{
    const uint8_t message[] = { 0xD1, 1, 3, 'U', 4, 'a', 'b' };
    uint8_t area[144] = { 0x01, 3, 0xA0, 0x0C, 0x34, 0x03, 0, 0xFE };
    const uint8_t control_prefix[] = { 0x01, 3, 0xA0, 0x0C, 0x34 };
    size_t offset, end;
    assert(wallet_ndef_prepare_blank(area, sizeof(area), message, sizeof(message), &offset, &end) ==
           WALLET_NDEF_OK);
    assert(offset == sizeof(control_prefix) && end == offset + 2 + sizeof(message) + 1);
    assert(memcmp(area, control_prefix, sizeof(control_prefix)) == 0);
    assert(area[end - 1] == 0xFE && area[end] == 0);
    assert_found(area, sizeof(area), offset + 2, sizeof(message));

    uint8_t exact[2 + sizeof(message)] = { 0xFE };
    assert(wallet_ndef_prepare_blank(exact, sizeof(exact), message, sizeof(message), &offset, &end) ==
           WALLET_NDEF_OK);
    assert(offset == 0 && end == sizeof(exact));
    assert(memcmp(exact + 2, message, sizeof(message)) == 0);

    memset(area, 0, sizeof(area));
    area[3] = 0xFE;
    assert(wallet_ndef_prepare_blank(area, sizeof(area), message, sizeof(message), &offset, &end) ==
           WALLET_NDEF_OK);
    assert(offset == 3 && area[0] == 0 && area[1] == 0 && area[2] == 0);
    assert_found(area, sizeof(area), offset + 2, sizeof(message));

    memset(area, 0, sizeof(area));
    assert(wallet_ndef_prepare_blank(area, sizeof(area), message, sizeof(message), &offset, &end) ==
           WALLET_NDEF_OK);
    assert(offset == 0 && end == 10 && area[9] == 0xFE);

    uint8_t extended[259] = { 0x03, 0 }, long_message[255] = { 0xD5, 0, 252 };
    assert(wallet_ndef_prepare_blank(extended, sizeof(extended), long_message, sizeof(long_message),
                                     &offset, &end) == WALLET_NDEF_OK);
    assert(offset == 0 && end == sizeof(extended));
    assert(memcmp(extended, (const uint8_t[]){ 0x03, 0xFF, 0, 0xFF }, 4) == 0);
    assert_found(extended, sizeof(extended), 4, 255);
}

static void test_prepare_blank_errors(void)
{
    const uint8_t message[] = { 0xD0, 0, 0 };
    const struct {
        uint8_t area[8];
        size_t area_size;
        wallet_ndef_result_t status;
    } cases[] = {
        { { 0x03, 3, 0xD0, 0, 0, 0xFE }, 8, WALLET_NDEF_OCCUPIED },
        { { 0xFD, 1, 1, 0xFE }, 8, WALLET_NDEF_OCCUPIED },
        { { 0x03, 0, 0xFD, 1, 1, 0xFE }, 8, WALLET_NDEF_OCCUPIED },
        { { 0xFE, 0, 1 }, 8, WALLET_NDEF_OCCUPIED },
        { { 0x03, 0, 0xFE, 0, 1 }, 8, WALLET_NDEF_OCCUPIED },
        { { 0x03, 3, 0x50, 0, 0 }, 8, WALLET_NDEF_INVALID },
        { { 0x03, 0xFF, 0, 0, 0xFE }, 8, WALLET_NDEF_INVALID },
        { { 0xFD, 7 }, 8, WALLET_NDEF_INVALID },
        { { 0x03, 0, 0x03, 0 }, 8, WALLET_NDEF_INVALID },
        { { 0x02, 3, 0x40, 4, 2, 0xFE }, 8, WALLET_NDEF_UNSUPPORTED },
        { { 0x00, 0xFE, 0x00, 0x00 }, 4, WALLET_NDEF_NO_SPACE },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t area[sizeof(cases[i].area)];
        memcpy(area, cases[i].area, sizeof(area));
        size_t offset = 111, end = 222;
        assert(wallet_ndef_prepare_blank(area, cases[i].area_size, message, sizeof(message),
                                         &offset, &end) == cases[i].status);
        assert(memcmp(area, cases[i].area, sizeof(area)) == 0);
        assert(offset == 111 && end == 222);
    }
}

static void test_replace_message(void)
{
    const uint8_t prefix[] = { 0x00, 0x01, 3, 0xE0, 0x0C, 0x35, 0x00 };
    const uint8_t uri[] = { 0xD1, 1, 3, 'U', 4, 'a', 'b' };
    const uint8_t clean[] = { 0xD0, 0, 0 };
    uint8_t long_message[255] = { 0xD5, 0, 252 };
    memset(long_message + 3, 0xAA, sizeof(long_message) - 3);

    uint8_t area[sizeof(prefix) + 4 + sizeof(long_message)] = { 0 };
    memcpy(area, prefix, sizeof(prefix));
    area[sizeof(prefix)] = 0xFE;
    assert(wallet_ndef_replace_message(area, sizeof(area), uri, sizeof(uri)) == WALLET_NDEF_OK);
    assert_found(area, sizeof(area), sizeof(prefix) + 2, sizeof(uri));

    assert(wallet_ndef_replace_message(area, sizeof(area) - 1, long_message, sizeof(long_message)) ==
           WALLET_NDEF_NO_SPACE);
    assert(memcmp(area + sizeof(prefix) + 2, uri, sizeof(uri)) == 0);
    assert(wallet_ndef_replace_message(area, sizeof(area), long_message, sizeof(long_message)) ==
           WALLET_NDEF_OK);
    assert_found(area, sizeof(area), sizeof(prefix) + 4, sizeof(long_message));
    assert(memcmp(area + sizeof(prefix) + 4, long_message, sizeof(long_message)) == 0);
    assert(area[sizeof(area) - 1] == 0xAA);

    assert(wallet_ndef_replace_message(area, sizeof(area), clean, sizeof(clean)) == WALLET_NDEF_OK);
    assert(memcmp(area, prefix, sizeof(prefix)) == 0);
    assert_found(area, sizeof(area), sizeof(prefix) + 2, sizeof(clean));
    assert(memcmp(area + sizeof(prefix) + 2, clean, sizeof(clean)) == 0);
    size_t end = sizeof(prefix) + 2 + sizeof(clean);
    assert(area[end++] == 0xFE);
    for (; end < sizeof(area); ++end) {
        assert(area[end] == 0);
    }
}

static void test_replace_message_errors(void)
{
    const uint8_t clean[] = { 0xD0, 0, 0 };
    const struct {
        uint8_t area[12];
        wallet_ndef_result_t status;
    } cases[] = {
        { { 0x03, 3, 0x50, 0, 0, 0xFE }, WALLET_NDEF_INVALID },
        { { 0x03, 3, 0xD0, 0, 0, 0x03, 0, 0xFE }, WALLET_NDEF_INVALID },
        { { 0x03, 3, 0xD0, 0, 0, 0x01, 3, 0xA0, 0x0C, 0x34, 0xFE }, WALLET_NDEF_INVALID },
        { { 0x02, 3, 0x40, 4, 2, 0xFE }, WALLET_NDEF_UNSUPPORTED },
        { { 0x03, 3, 0xD0, 0, 0, 0x04, 0 }, WALLET_NDEF_UNSUPPORTED },
        { { 0xFD, 1, 1, 0x03, 3, 0xD0, 0, 0, 0xFE }, WALLET_NDEF_OCCUPIED },
        { { 0x03, 3, 0xD0, 0, 0, 0xFD, 1, 1, 0xFE }, WALLET_NDEF_OCCUPIED },
        { { 0x03, 3, 0xD0, 0, 0, 0xFE, 0, 1 }, WALLET_NDEF_OCCUPIED },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t area[sizeof(cases[i].area)];
        memcpy(area, cases[i].area, sizeof(area));
        assert(wallet_ndef_replace_message(area, sizeof(area), clean, sizeof(clean)) == cases[i].status);
        assert(memcmp(area, cases[i].area, sizeof(area)) == 0);
    }

    uint8_t area[8] = { 0x03, 3, 0xD0, 0, 0, 0xFE };
    const uint8_t invalid[] = { 0x50, 0, 0 };
    assert(wallet_ndef_replace_message(area, sizeof(area), invalid, sizeof(invalid)) == WALLET_NDEF_INVALID);
    assert(memcmp(area, (const uint8_t[]){ 0x03, 3, 0xD0, 0, 0, 0xFE, 0, 0 }, sizeof(area)) == 0);
}

int main(void)
{
    test_text();
    test_boundaries();
    test_extract();
    test_message();
    test_preview_text();
    test_preview_uri();
    test_prepare_blank();
    test_prepare_blank_errors();
    test_replace_message();
    test_replace_message_errors();
    puts("wallet NDEF codec tests passed");
    return 0;
}
