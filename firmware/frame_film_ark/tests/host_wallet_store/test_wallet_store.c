#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

typedef int esp_err_t;
static bool fail_alloc, fail_close, fail_commit, fail_restore;

/* Keep all card data inside the runner's temporary working directory. */
static const char *host_path(const char *path)
{
    assert(strncmp(path, "/sdcard/", 8) == 0);
    return path + 8;
}

static int host_mkdir(const char *path, int mode)
{
#ifdef _WIN32
    (void)mode;
    return _mkdir(host_path(path));
#else
    return mkdir(host_path(path), mode);
#endif
}

static FILE *host_fopen(const char *path, const char *mode)
{
    return fopen(host_path(path), mode);
}

static int host_fclose(FILE *file)
{
    int rc = fclose(file);
    if(fail_close)
    {
        fail_close = false;
        errno = EIO;
        return EOF;
    }
    return rc;
}

static int host_remove(const char *path)
{
    return remove(host_path(path));
}

static int host_rename(const char *from, const char *to)
{
    if((fail_commit && strstr(from, ".tmp")) || (fail_restore && strstr(from, ".bak")))
    {
        errno = EIO;
        return -1;
    }
    return rename(host_path(from), host_path(to));
}

static void *host_malloc(size_t size)
{
    return fail_alloc ? NULL : malloc(size);
}

#define MALLOC_CAP_SPIRAM 1
#define heap_caps_malloc(size, flags) host_malloc(size)
#define heap_caps_free free
#define malloc host_malloc
#define mkdir host_mkdir
#define fopen host_fopen
#define fclose host_fclose
#define remove host_remove
#define rename host_rename
#define sys_logi(...) ((void)0)
#define sys_logw(...) ((void)0)
#define sys_loge(...) ((void)0)
#include "app_wallet_store.c"
#undef fclose

static wallet_card_t sample(uint8_t uid, uint8_t *image)
{
    wallet_card_t card = {
        .kind = HAL_NFC_KIND_NTAG213, .data_format = HAL_NFC_DATA_NTAG_PAGES,
        .uid_len = 7, .uid = {4, 0, 0, 0, 0, 0, uid},
        .mem = image, .mem_len = 180, .flags = WALLET_FLAG_COVER,
    };
    return card;
}

static void read_back(hal_nfc_write_mode_t first, hal_nfc_write_mode_t second)
{
    wallet_store_unload();
    assert(wallet_store_load() == 0);
    assert(wallet_store_count() == 3);
    assert(wallet_card_write_mode(wallet_store_get(0)) == first);
    assert(wallet_card_write_mode(wallet_store_get(1)) == second);
    assert(wallet_store_get(0)->flags & WALLET_FLAG_COVER);
    assert(wallet_store_get(0)->mem[16] == 0xA5);
}

static void test_card_id_wrap(uint8_t *image)
{
    assert(wallet_store_count() == 2);
    assert(wallet_store_get(0)->id == 2 && wallet_store_get(1)->id == 3);
    int idx = -1;
    wallet_card_t rotating = sample(4, image);
    for(int id = 4; id <= UINT8_MAX; id++)
    {
        assert(wallet_store_upsert(&rotating, &idx) == 0);
        assert(wallet_store_get(idx)->id == id);
        if(id != UINT8_MAX) assert(wallet_store_delete(idx) == 0);
    }
    assert(wallet_store_save() == 0);
    wallet_store_unload();
    assert(wallet_store_load() == 0);

    wallet_card_t first_free = sample(5, image);
    assert(wallet_store_upsert(&first_free, &idx) == 0);
    assert(wallet_store_get(idx)->id == 1);

    uint8_t new_image[180] = { [16] = 0x3C };
    wallet_card_t wrapped = sample(6, new_image);
    assert(wallet_store_upsert(&wrapped, &idx) == 0);
    assert(wallet_store_get(idx)->id == 4);
    assert(wallet_store_set_write_mode(idx, HAL_NFC_WRITE_PERSISTENT) == 0);
    wallet_store_unload();
    assert(wallet_store_load() == 0);
    assert(wallet_store_count() == 5);
    assert(wallet_store_get(0)->id == 2 && wallet_store_get(0)->mem[16] == 0xA5);
    assert(wallet_card_write_mode(wallet_store_get(0)) == HAL_NFC_WRITE_TEMPORARY);
    assert(wallet_store_get(idx)->id == 4 && wallet_store_get(idx)->mem[16] == 0x3C);
    assert(wallet_card_write_mode(wallet_store_get(idx)) == HAL_NFC_WRITE_PERSISTENT);
}

static void test_ntag_restore(void)
{
    uint8_t image[180] = { [16] = 0x03, [17] = 0x03, [18] = 0xD0, [21] = 0xFE };
    wallet_card_t backup = sample(7, image);
    backup.flags = 0;
    backup.name_len = 6;
    memcpy(backup.name, "Backup", 7);
    int count = wallet_store_count();
    int current = wallet_store_current();
    int next_id = m_next_id;
    int idx = -1;

    assert(wallet_store_restore_ntag(&backup, 3, &idx) == -2);
    fail_close = true;
    assert(wallet_store_restore_ntag(&backup, HAL_NFC_WRITE_PERSISTENT, &idx) == -1);
    assert(idx == -1 && wallet_store_count() == count);
    assert(wallet_store_current() == current && m_next_id == next_id);
    assert(wallet_store_restore_ntag(&backup, HAL_NFC_WRITE_PERSISTENT, &idx) == 0);
    assert(idx == count && wallet_store_current() == idx);
    assert(wallet_store_get(idx)->id == next_id);
    wallet_store_unload();
    assert(wallet_store_load() == 0 && wallet_store_current() == idx);
    assert(wallet_store_count() == count + 1);
    wallet_card_t *restored = wallet_store_get(idx);
    assert(restored->kind == backup.kind && strcmp(restored->name, backup.name) == 0);
    assert(memcmp(restored->uid, backup.uid, backup.uid_len) == 0);
    assert(wallet_card_write_mode(restored) == HAL_NFC_WRITE_PERSISTENT);
    assert(memcmp(restored->mem, image, sizeof(image)) == 0);

    assert(wallet_store_restore_ntag(&backup, HAL_NFC_WRITE_PERSISTENT, &idx) == 0);
    assert(wallet_store_count() == count + 1 && wallet_store_get(idx)->id == next_id);
    assert(wallet_store_upsert(&backup, &idx) == 0);
    assert(wallet_card_write_mode(wallet_store_get(idx)) == HAL_NFC_WRITE_PERSISTENT);

    image[21] = 0;
    backup.name[0] = 'P';
    fail_commit = true;
    assert(wallet_store_restore_ntag(&backup, HAL_NFC_WRITE_READ_ONLY, &idx) == -1);
    fail_commit = false;
    restored = wallet_store_get(idx);
    assert(restored->mem[21] == 0xFE && strcmp(restored->name, "Backup") == 0);
    assert(wallet_card_write_mode(restored) == HAL_NFC_WRITE_PERSISTENT);
    assert(wallet_store_restore_ntag(&backup, HAL_NFC_WRITE_READ_ONLY, &idx) == 0);
    wallet_store_unload();
    assert(wallet_store_load() == 0 && wallet_store_count() == count + 1);
    restored = wallet_store_get(idx);
    assert(restored->id == next_id && restored->mem[21] == 0);
    assert(strcmp(restored->name, "Packup") == 0);
    assert(wallet_card_write_mode(restored) == HAL_NFC_WRITE_READ_ONLY);
}

static void test_replace_ntag_image(void)
{
    int current = wallet_store_current();
    wallet_card_t *card = wallet_store_get(0);
    wallet_card_t before = *card;
    uint8_t *image = malloc(card->mem_len);
    assert(image);
    memcpy(image, card->mem, card->mem_len);
    image[17] ^= 1;
    uint8_t expected = image[17];

    fail_close = true;
    assert(wallet_store_replace_ntag_image(0, image) == -1);
    assert(card->mem == before.mem && wallet_store_current() == current);
    assert(wallet_store_replace_ntag_image(0, image) == 0);
    assert(card->mem == image);
    wallet_store_unload();
    assert(wallet_store_load() == 0 && wallet_store_current() == current);
    card = wallet_store_get(0);
    assert(card->id == before.id && card->flags == before.flags && card->mem[17] == expected);
    assert(memcmp(card->uid, before.uid, before.uid_len) == 0 && strcmp(card->name, before.name) == 0);
    assert(card->cover_len == before.cover_len && card->cover_crc32 == before.cover_crc32);
}

int main(void)
{
    uint8_t image[180] = {0};
    image[16] = 0xA5;
    assert(wallet_store_load() == 0 && wallet_store_count() == 0);
    wallet_card_t first = sample(1, image);
    wallet_card_t second = sample(2, image);
    second.flags |= WALLET_FLAG_WRITE_MODE;
    wallet_card_t m1 = { .kind = HAL_NFC_KIND_M1_UID, .uid_len = 4 };
    assert(wallet_store_upsert(&first, NULL) == 0);
    assert(wallet_store_upsert(&second, NULL) == 0);
    assert(wallet_store_upsert(&m1, NULL) == 0);
    assert(wallet_store_get(0)->flags == WALLET_FLAG_COVER);
    assert(wallet_store_get(1)->flags == WALLET_FLAG_COVER);
    assert(wallet_store_save() == 0);
    read_back(HAL_NFC_WRITE_READ_ONLY, HAL_NFC_WRITE_READ_ONLY);

    assert(wallet_store_set_write_mode(2, HAL_NFC_WRITE_READ_ONLY) == -1);
    assert(wallet_store_set_write_mode(1, 3) == -1);
    assert(wallet_store_set_write_mode(0, HAL_NFC_WRITE_PERSISTENT) == 0);
    assert(wallet_store_set_write_mode(1, HAL_NFC_WRITE_TEMPORARY) == 0);
    read_back(HAL_NFC_WRITE_PERSISTENT, HAL_NFC_WRITE_TEMPORARY);

    uint8_t *previous_image = wallet_store_get(0)->mem;
    image[16] = 0x5A;
    fail_alloc = true;
    assert(wallet_store_upsert(&first, NULL) == -3);
    assert(wallet_store_get(0)->mem == previous_image);
    assert(wallet_store_get(0)->mem[16] == 0xA5);
    first.uid[6]++;
    assert(wallet_store_upsert(&first, NULL) == -3);
    assert(wallet_store_count() == 3);
    fail_alloc = false;

    fail_close = true;
    assert(wallet_store_set_write_mode(0, HAL_NFC_WRITE_READ_ONLY) == -2);
    assert(wallet_card_write_mode(wallet_store_get(0)) == HAL_NFC_WRITE_PERSISTENT);
    read_back(HAL_NFC_WRITE_PERSISTENT, HAL_NFC_WRITE_TEMPORARY);

    fail_commit = true;
    assert(wallet_store_set_write_mode(0, HAL_NFC_WRITE_READ_ONLY) == -2);
    assert(wallet_card_write_mode(wallet_store_get(0)) == HAL_NFC_WRITE_PERSISTENT);
    read_back(HAL_NFC_WRITE_PERSISTENT, HAL_NFC_WRITE_TEMPORARY);

    fail_restore = true;
    assert(wallet_store_set_write_mode(0, HAL_NFC_WRITE_READ_ONLY) == -2);
    assert(wallet_card_write_mode(wallet_store_get(0)) == HAL_NFC_WRITE_PERSISTENT);
    assert(fopen(WALLET_FILE, "rb") == NULL);
    read_back(HAL_NFC_WRITE_PERSISTENT, HAL_NFC_WRITE_TEMPORARY);
    assert(wallet_store_set_write_mode(0, HAL_NFC_WRITE_READ_ONLY) == -2);
    read_back(HAL_NFC_WRITE_PERSISTENT, HAL_NFC_WRITE_TEMPORARY);
    fail_commit = fail_restore = false;

    FILE *corrupt = fopen(WALLET_FILE, "wb");
    assert(corrupt != NULL && fwrite("bad", 1, 3, corrupt) == 3 && fclose(corrupt) == 0);
    read_back(HAL_NFC_WRITE_PERSISTENT, HAL_NFC_WRITE_TEMPORARY);
    assert(wallet_store_set_write_mode(0, HAL_NFC_WRITE_READ_ONLY) == 0);
    read_back(HAL_NFC_WRITE_READ_ONLY, HAL_NFC_WRITE_TEMPORARY);

    assert(wallet_store_select(1) == 0);
    uint8_t active = wallet_store_get(1)->id;
    assert(wallet_store_delete(0) == 0);
    assert(wallet_store_get(wallet_store_current())->id == active);
    test_card_id_wrap(image);
    test_ntag_restore();
    test_replace_ntag_image();
    wallet_store_unload();
    puts("wallet modes, failed saves, backup recovery, allocation rollback, stable selection, card ID wrap and NTAG restore PASS");
    return 0;
}
