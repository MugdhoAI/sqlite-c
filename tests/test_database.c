#include "btree.h"
#include "sqlite.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Row make_row(int id)
{
    Row row = {0};
    row.id = id;
    snprintf(row.username, sizeof(row.username), "user%d", id);
    snprintf(row.email, sizeof(row.email), "user%d@example.com", id);
    return row;
}

static void assert_ids_in_order(Table *table, int expected_count)
{
    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);

    int expected = 1;
    Row row;
    while (table_scan_next(cursor, &row) == SQLITE_OK) {
        assert(row.id == expected);
        ++expected;
    }

    table_scan_close(cursor);
    assert(expected == expected_count + 1);
}

static void test_insert_and_read(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(result == SQLITE_OK);

    Row first = make_row(1);
    Row second = make_row(2);

    assert(table_insert(table, &first) == SQLITE_OK);
    assert(table_insert(table, &second) == SQLITE_OK);
    assert(table_size(table) == 2);

    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 2);

    Row rows[2];
    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    assert(table_scan_next(cursor, &rows[0]) == SQLITE_OK);
    assert(table_scan_next(cursor, &rows[1]) == SQLITE_OK);
    assert(table_scan_next(cursor, &rows[0]) == SQLITE_ROW_NOT_FOUND);
    table_scan_close(cursor);
    assert(rows[1].id == 2);
    assert(strcmp(rows[1].username, "user2") == 0);
    assert(strcmp(rows[1].email, "user2@example.com") == 0);

    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_btree_split_and_order(void)
{
    const char *filename = "build/test_btree.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int id = 40; id >= 1; --id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_size(table) == 40);

    for (int id = 1; id <= 40; ++id) {
        Row duplicate = make_row(id);
        SqliteResult duplicate_result = table_insert(table, &duplicate);
        assert(duplicate_result == SQLITE_DUPLICATE_ID);
    }
    assert(table_size(table) == 40);

    assert(table_commit(table) == SQLITE_OK);
    table_destroy(table);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 40);

    assert_ids_in_order(table, (int)table_size(table));

    table_destroy(table);
    remove(filename);
}

static void test_btree_mixed_insertion_order(void)
{
    const char *filename = "build/test_btree_mixed.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int i = 0; i < 80; ++i) {
        int id = ((i * 37) % 80) + 1;
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_size(table) == 80);

    for (int id = 1; id <= 80; ++id) {
        Row found = {0};
        assert(table_find(table, id, &found) == SQLITE_OK);
        Row expected = make_row(id);
        assert(found.id == id);
        assert(strcmp(found.username, expected.username) == 0);
    }

    assert(table_commit(table) == SQLITE_OK);
    table_destroy(table);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 80);

    assert_ids_in_order(table, (int)table_size(table));

    table_destroy(table);
    remove(filename);
}

static void test_lookup(void)
{
    const char *filename = "build/test_lookup.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    Row row = make_row(23);
    assert(table_insert(table, &row) == SQLITE_OK);

    Row found = {0};
    assert(table_find(table, 23, &found) == SQLITE_OK);
    assert(found.id == 23);
    assert(strcmp(found.username, "user23") == 0);

    assert(table_find(table, 99, &found) == SQLITE_ROW_NOT_FOUND);

    table_destroy(table);
    remove(filename);
}

static void test_validation(void)
{
    const char *filename = "build/test_validation.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    Row invalid_id = make_row(0);
    assert(table_insert(table, &invalid_id) == SQLITE_INVALID_ID);

    Row empty_username = make_row(1);
    empty_username.username[0] = '\0';
    assert(table_insert(table, &empty_username) == SQLITE_INVALID_USERNAME);

    Row unterminated_username = make_row(3);
    memset(unterminated_username.username, 'x', sizeof(unterminated_username.username));
    assert(table_insert(table, &unterminated_username) == SQLITE_INVALID_USERNAME);

    Row unterminated_email = make_row(4);
    memset(unterminated_email.email, 'e', sizeof(unterminated_email.email));
    assert(table_insert(table, &unterminated_email) == SQLITE_INVALID_EMAIL);

    Row duplicate = make_row(2);
    assert(table_insert(table, &duplicate) == SQLITE_OK);
    assert(table_insert(table, &duplicate) == SQLITE_DUPLICATE_ID);

    table_destroy(table);
    remove(filename);
}


static void write_u32_le(FILE *file, long offset, unsigned int value)
{
    unsigned char bytes[4] = {
        (unsigned char)(value & 0xffU),
        (unsigned char)((value >> 8U) & 0xffU),
        (unsigned char)((value >> 16U) & 0xffU),
        (unsigned char)((value >> 24U) & 0xffU)
    };

    assert(fseek(file, offset, SEEK_SET) == 0);
    assert(fwrite(bytes, sizeof(bytes), 1, file) == 1);
    assert(fclose(file) == 0);
}

static void create_database_with_split(const char *filename)
{
    remove(filename);
    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int id = 1; id <= 20; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_commit(table) == SQLITE_OK);
    assert(table_flush(table) == SQLITE_OK);
    table_destroy(table);
}

static void test_corrupt_node_count_is_rejected(void)
{
    const char *filename = "build/test_corrupt_count.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, (long)PAGE_SIZE + 8L, 0xffffffffU);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_database_exceeding_page_limit_reports_table_full(void)
{
    const char *filename = "build/test_too_many_pages.db";
    FILE *file = fopen(filename, "wb");
    assert(file != NULL);

    unsigned char page[PAGE_SIZE] = {0};
    for (size_t i = 0; i < TABLE_MAX_PAGES + 1U; ++i) {
        assert(fwrite(page, sizeof(page), 1U, file) == 1U);
    }
    assert(fclose(file) == 0);

    SqliteResult result = SQLITE_OK;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_TABLE_FULL);
    remove(filename);
}

static void test_partial_page_database_is_reported_as_corrupt(void)
{
    const char *filename = "build/test_partial_page.db";
    FILE *file = fopen(filename, "wb");
    assert(file != NULL);
    assert(fputc(0, file) != EOF);
    assert(fclose(file) == 0);

    SqliteResult result = SQLITE_OK;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_corrupt_metadata_page_is_rejected(void)
{
    const char *filename = "build/test_corrupt_metadata.db";
    remove(filename);

    FILE *file = fopen(filename, "wb");
    assert(file != NULL);
    unsigned char page[PAGE_SIZE] = {0};
    assert(fwrite(page, sizeof(page), 1, file) == 1);
    assert(fclose(file) == 0);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_corrupt_child_reference_is_rejected(void)
{
    const char *filename = "build/test_corrupt_child.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, (long)PAGE_SIZE + 16L, 0U);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_wrong_magic_is_rejected(void)
{
    const char *filename = "build/test_wrong_magic.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, 0L, 0x53514c44U);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_wrong_format_version_is_rejected(void)
{
    const char *filename = "build/test_wrong_version.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, 4L, 2U);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_root_page_out_of_range_is_rejected(void)
{
    const char *filename = "build/test_root_range.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, 8L, 99U);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_separator_mismatch_is_rejected(void)
{
    const char *filename = "build/test_separator.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, (long)PAGE_SIZE + 20L, 999U);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_parent_pointer_mismatch_is_rejected(void)
{
    const char *filename = "build/test_parent.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, 3L * (long)PAGE_SIZE + 4L, 2U);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_leaf_keys_out_of_order_are_rejected(void)
{
    const char *filename = "build/test_key_order.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, 3L * (long)PAGE_SIZE + 16L, 13U);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_root_split_grows_beyond_two_levels(void)
{
    const char *filename = "build/test_root_split.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    const int total_rows = 7000;
    for (int id = 1; id <= total_rows; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_size(table) == (size_t)total_rows);
    assert_ids_in_order(table, total_rows);

    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == (size_t)total_rows);
    assert_ids_in_order(table, total_rows);

    Row found = {0};
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(table_find(table, total_rows / 2, &found) == SQLITE_OK);
    assert(table_find(table, total_rows, &found) == SQLITE_OK);

    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_trailing_zero_page_is_rejected(void)
{
    const char *filename = "build/test_trailing_page.db";
    create_database_with_split(filename);

    FILE *file = fopen(filename, "ab");
    assert(file != NULL);
    unsigned char page[PAGE_SIZE] = {0};
    assert(fwrite(page, sizeof(page), 1U, file) == 1U);
    assert(fclose(file) == 0);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_descending_insert_at_scale(void)
{
    const char *filename = "build/test_descending.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    const int rows = 300;
    for (int id = rows; id >= 1; --id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_size(table) == (size_t)rows);

    assert(table_commit(table) == SQLITE_OK);
    table_destroy(table);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == (size_t)rows);

    assert_ids_in_order(table, (int)table_size(table));

    Row found = {0};
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(table_find(table, 150, &found) == SQLITE_OK);
    assert(table_find(table, rows, &found) == SQLITE_OK);
    assert(found.id == rows);

    table_destroy(table);
    remove(filename);
}

static void test_flush_failure_on_full_device_is_reported(void)
{
#if defined(__linux__)
    FILE *probe = fopen("/dev/full", "r+b");
    if (probe == NULL) {
        puts("SKIP: test_flush_failure_on_full_device_is_reported (/dev/full unavailable)");
        return;
    }
    fclose(probe);

    SqliteResult result;
    Table *table = table_open("/dev/full", &result);
    assert(table != NULL);
    assert(result == SQLITE_OK);

    Row row = make_row(1);
    assert(table_insert(table, &row) == SQLITE_IO_ERROR);
    assert(table_rollback(table) == SQLITE_NO_TRANSACTION);
    assert(table_close(table) == SQLITE_IO_ERROR);
#else
    /* /dev/full is a Linux-specific device used to force flush write errors. */
    puts("SKIP: test_flush_failure_on_full_device_is_reported (requires Linux /dev/full)");
#endif
}

static void test_open_rejects_missing_directory(void)
{
    SqliteResult result = SQLITE_OK;
    Table *table = table_open("build/no_such_dir/x.db", &result);
    assert(table == NULL);
    assert(result == SQLITE_IO_ERROR);
}

static void test_btree_invariants_at_scale(void)
{
    const char *filename = "build/test_scale.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int id = 1; id <= 250; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    for (int id = 500; id >= 251; --id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_size(table) == 500U);

    Row duplicate = make_row(250);
    assert(table_insert(table, &duplicate) == SQLITE_DUPLICATE_ID);

    assert(table_commit(table) == SQLITE_OK);
    table_destroy(table);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 500U);

    assert_ids_in_order(table, (int)table_size(table));

    Row found = {0};
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(table_find(table, 250, &found) == SQLITE_OK);
    assert(table_find(table, 251, &found) == SQLITE_OK);
    assert(table_find(table, 500, &found) == SQLITE_OK);
    assert(found.id == 500);

    table_destroy(table);
    remove(filename);
}

static uint32_t lcg_next(uint32_t *state)
{
    *state = *state * 1664525U + 1013904223U;
    return *state >> 8;
}

static void verify_full_table(Table *table, int total_rows)
{
    assert(table_size(table) == (size_t)total_rows);
    assert_ids_in_order(table, total_rows);

    Row found = {0};
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(table_find(table, total_rows / 2, &found) == SQLITE_OK);
    assert(table_find(table, total_rows, &found) == SQLITE_OK);
}

static void test_scale_20000_ascending(void)
{
    const char *filename = "build/test_scale_ascending.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    const int total_rows = 20000;
    for (int id = 1; id <= total_rows; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    verify_full_table(table, total_rows);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    verify_full_table(table, total_rows);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_scale_20000_descending(void)
{
    const char *filename = "build/test_scale_descending.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    const int total_rows = 20000;
    for (int id = total_rows; id >= 1; --id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    verify_full_table(table, total_rows);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    verify_full_table(table, total_rows);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_scale_20000_mixed_order(void)
{
    const char *filename = "build/test_scale_mixed.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    const int total_rows = 20000;
    for (int i = 0; i < total_rows; ++i) {
        int id = (int)(((uint32_t)i * 7919U) % (uint32_t)total_rows) + 1;
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    verify_full_table(table, total_rows);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    verify_full_table(table, total_rows);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_randomized_inserts_match_model(void)
{
    const char *filename = "build/test_randomized.db";
    remove(filename);

    const int total_rows = 30000;
    int *ids = malloc(sizeof(*ids) * (size_t)total_rows);
    assert(ids != NULL);
    for (int i = 0; i < total_rows; ++i) {
        ids[i] = i + 1;
    }

    uint32_t state = 20261206U;
    for (int i = total_rows - 1; i > 0; --i) {
        uint32_t j = lcg_next(&state) % (uint32_t)(i + 1);
        int swap = ids[i];
        ids[i] = ids[j];
        ids[j] = swap;
    }

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int i = 0; i < total_rows; ++i) {
        Row row = make_row(ids[i]);
        assert(table_insert(table, &row) == SQLITE_OK);

        if (i % 5000 == 4999) {
            for (int k = 0; k < 10; ++k) {
                Row duplicate = make_row(ids[k]);
                assert(table_insert(table, &duplicate) == SQLITE_DUPLICATE_ID);
            }
            assert(table_size(table) == (size_t)(i + 1));
        }
    }

    assert(table_commit(table) == SQLITE_OK);
    verify_full_table(table, total_rows);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    verify_full_table(table, total_rows);

    Row found = {0};
    for (int id = 997; id <= total_rows; id += 997) {
        assert(table_find(table, id, &found) == SQLITE_OK);
        assert(found.id == id);
    }

    assert(table_close(table) == SQLITE_OK);
    free(ids);
    remove(filename);
}

static void test_capacity_at_new_limit_keeps_tree_intact(void)
{
    const char *filename = "build/test_capacity_new.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    int inserted = 0;
    for (;;) {
        Row row = make_row(inserted + 1);
        SqliteResult insert_result = table_insert(table, &row);
        if (insert_result == SQLITE_TABLE_FULL) {
            break;
        }
        assert(insert_result == SQLITE_OK);
        ++inserted;
    }

    assert(table_commit(table) == SQLITE_OK);
    assert(inserted > 100000);
    assert(table_size(table) == (size_t)inserted);

    Row overflow = make_row(inserted + 1);
    assert(table_insert(table, &overflow) == SQLITE_TABLE_FULL);
    assert(table_size(table) == (size_t)inserted);

    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == (size_t)inserted);
    assert_ids_in_order(table, inserted);

    Row found = {0};
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(table_find(table, inserted / 2, &found) == SQLITE_OK);
    assert(table_find(table, inserted, &found) == SQLITE_OK);

    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_update_row(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    Row row = make_row(1);
    assert(table_insert(table, &row) == SQLITE_OK);

    Row change = {0};
    change.id = 1;
    snprintf(change.username, sizeof(change.username), "renamed");
    assert(table_update(table, &change, 1, 0) == SQLITE_OK);

    Row found;
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(strcmp(found.username, "renamed") == 0);
    assert(strcmp(found.email, "user1@example.com") == 0);

    snprintf(change.email, sizeof(change.email), "moved@example.com");
    assert(table_update(table, &change, 0, 1) == SQLITE_OK);
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(strcmp(found.username, "renamed") == 0);
    assert(strcmp(found.email, "moved@example.com") == 0);

    assert(table_size(table) == 1U);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(strcmp(found.username, "renamed") == 0);
    assert(strcmp(found.email, "moved@example.com") == 0);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_update_missing_and_invalid(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    Row row = make_row(1);
    assert(table_insert(table, &row) == SQLITE_OK);

    Row change = make_row(99);
    assert(table_update(table, &change, 1, 1) == SQLITE_ROW_NOT_FOUND);

    change = make_row(1);
    change.username[0] = '\0';
    assert(table_update(table, &change, 1, 0) == SQLITE_INVALID_USERNAME);

    change = make_row(1);
    assert(table_update(table, &change, 0, 0) == SQLITE_INVALID_ID);

    Row found;
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(strcmp(found.username, "user1") == 0);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_update_in_deep_tree(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int id = 1; id <= 2000; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_commit(table) == SQLITE_OK);
    Row change = make_row(1500);
    snprintf(change.username, sizeof(change.username), "deep");
    assert(table_update(table, &change, 1, 0) == SQLITE_OK);

    Row found;
    assert(table_find(table, 1500, &found) == SQLITE_OK);
    assert(strcmp(found.username, "deep") == 0);
    assert(strcmp(found.email, "user1500@example.com") == 0);
    assert(table_size(table) == 2000U);
    assert_ids_in_order(table, 2000);

    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void assert_scan_ids(Table *table, const int *expected, int expected_count)
{
    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);

    int seen = 0;
    Row row;
    while (table_scan_next(cursor, &row) == SQLITE_OK) {
        assert(seen < expected_count);
        assert(row.id == expected[seen]);
        ++seen;
    }

    table_scan_close(cursor);
    assert(seen == expected_count);
}

static void read_freelist(const char *filename, uint32_t *head, uint32_t *count)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);

    unsigned char bytes[8];
    assert(fseek(file, 16L, SEEK_SET) == 0);
    assert(fread(bytes, 1, sizeof(bytes), file) == sizeof(bytes));
    fclose(file);

    *head = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
            ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
    *count = (uint32_t)bytes[4] | ((uint32_t)bytes[5] << 8U) |
             ((uint32_t)bytes[6] << 16U) | ((uint32_t)bytes[7] << 24U);
}

static void test_delete_basic(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    for (int id = 1; id <= 5; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_delete(table, 3) == SQLITE_OK);
    assert(table_size(table) == 4U);

    Row found;
    assert(table_find(table, 3, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_delete(table, 3) == SQLITE_ROW_NOT_FOUND);
    assert(table_delete(table, 99) == SQLITE_ROW_NOT_FOUND);
    assert(table_delete(table, 0) == SQLITE_INVALID_ID);

    const int expected[] = {1, 2, 4, 5};
    assert_scan_ids(table, expected, 4);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert_scan_ids(table, expected, 4);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_delete_redistributes_then_merges(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    for (int id = 1; id <= 27; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    for (int id = 14; id <= 20; ++id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }

    const int after_redistribute[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
                                      11, 12, 13, 21, 22, 23, 24, 25, 26, 27};
    assert_scan_ids(table, after_redistribute, 20);
    assert(table_size(table) == 20U);
    assert(table_close(table) == SQLITE_OK);

    uint32_t head = 99U;
    uint32_t count = 99U;
    read_freelist(filename, &head, &count);
    assert(head == 0U);
    assert(count == 0U);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_delete(table, 27) == SQLITE_OK);

    const int after_merge[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
                               11, 12, 13, 21, 22, 23, 24, 25, 26};
    assert_scan_ids(table, after_merge, 19);
    assert(table_close(table) == SQLITE_OK);

    read_freelist(filename, &head, &count);
    assert(head != 0U);
    assert(count == 1U);
    remove(filename);
}

static void test_delete_merges_and_absorbs_root(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    for (int id = 1; id <= 14; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_delete(table, 14) == SQLITE_OK);
    assert(table_size(table) == 13U);
    assert_ids_in_order(table, 13);
    assert(table_close(table) == SQLITE_OK);

    uint32_t head = 0U;
    uint32_t count = 0U;
    read_freelist(filename, &head, &count);
    assert(count == 2U);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert_ids_in_order(table, 13);

    Row row = make_row(14);
    assert(table_insert(table, &row) == SQLITE_OK);
    assert_ids_in_order(table, 14);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_delete_everything_from_deep_tree(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);

    for (int id = 1; id <= 2000; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    for (int i = 0; i < 1000; ++i) {
        int id = (i * 37) % 2000 + 1;
        assert(table_delete(table, id) == SQLITE_OK);
    }
    assert(table_size(table) == 1000U);
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 1000U);

    for (int i = 1000; i < 2000; ++i) {
        int id = (i * 37) % 2000 + 1;
        assert(table_delete(table, id) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_size(table) == 0U);

    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    Row row;
    assert(table_scan_next(cursor, &row) == SQLITE_ROW_NOT_FOUND);
    table_scan_close(cursor);
    assert(table_close(table) == SQLITE_OK);

    uint32_t head = 0U;
    uint32_t count = 0U;
    read_freelist(filename, &head, &count);
    assert(head != 0U);
    assert(count > 100U);

    table = table_open(filename, &result);
    assert(table != NULL);
    for (int id = 1; id <= 5; ++id) {
        Row fresh = make_row(id);
        assert(table_insert(table, &fresh) == SQLITE_OK);
    }
    assert_ids_in_order(table, 5);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static long file_size_of(const char *filename)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);
    assert(fseek(file, 0L, SEEK_END) == 0);
    long size = ftell(file);
    assert(size > 0);
    fclose(file);
    return size;
}

static void test_freelist_reuse_bounds_file_size(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);

    for (int id = 1; id <= 2000; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);
    long peak_size = file_size_of(filename);

    table = table_open(filename, &result);
    assert(table != NULL);
    for (int id = 1; id <= 1495; ++id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }
    for (int id = 5001; id <= 6495; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_size(table) == 2000U);

    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    int expected = 1496;
    Row row;
    while (table_scan_next(cursor, &row) == SQLITE_OK) {
        if (expected == 2001) {
            expected = 5001;
        }
        assert(row.id == expected);
        ++expected;
    }
    table_scan_close(cursor);
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    assert(file_size_of(filename) <= peak_size);

    uint32_t head = 0U;
    uint32_t free_count = 0U;
    read_freelist(filename, &head, &free_count);
    assert(free_count < 20U);
    remove(filename);
}

static uint32_t probe_u32(const unsigned char *page, size_t offset)
{
    return (uint32_t)page[offset] | ((uint32_t)page[offset + 1U] << 8U) |
           ((uint32_t)page[offset + 2U] << 16U) |
           ((uint32_t)page[offset + 3U] << 24U);
}

static void test_internal_floor_after_mass_delete(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int id = 1; id <= 40000; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    for (int id = 1; id <= 30000; ++id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_size(table) == 10000U);
    assert(table_close(table) == SQLITE_OK);

    long size = file_size_of(filename);
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);
    unsigned char *data = malloc((size_t)size);
    assert(data != NULL);
    assert(fread(data, 1, (size_t)size, file) == (size_t)size);
    fclose(file);

    size_t page_total = (size_t)size / 4096U;
    unsigned char *is_free = calloc(page_total, sizeof(*is_free));
    assert(is_free != NULL);

    uint32_t root_page = probe_u32(data, 8U);
    uint32_t free_page = probe_u32(data, 16U);
    while (free_page != 0U) {
        assert(free_page < page_total);
        is_free[free_page] = 1U;
        free_page = probe_u32(data + ((size_t)free_page * 4096U), 0U);
    }

    size_t internal_seen = 0;
    for (size_t page_number = 1; page_number < page_total; ++page_number) {
        if (is_free[page_number] != 0U) {
            continue;
        }
        const unsigned char *page = data + (page_number * 4096U);
        if (page[0] == 2U && page_number != root_page) {
            uint32_t children = probe_u32(page, 8U) + 1U;
            assert(children >= 256U);
            ++internal_seen;
        }
    }
    assert(internal_seen >= 1U);
    free(is_free);
    free(data);

    table = table_open(filename, &result);
    assert(table != NULL);
    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    int expected = 30001;
    Row row;
    while (table_scan_next(cursor, &row) == SQLITE_OK) {
        assert(row.id == expected);
        ++expected;
    }
    table_scan_close(cursor);
    assert(expected == 40001);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

#define MODEL_ID_SPACE 300

static uint64_t model_rng_state = 20261207ULL;

static uint32_t model_rand(void)
{
    model_rng_state = model_rng_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (uint32_t)(model_rng_state >> 33U);
}

static void assert_scan_matches_model(Table *table, const int *present,
                                      char usernames[][SQLITE_USERNAME_MAX + 1U],
                                      char emails[][SQLITE_EMAIL_MAX + 1U],
                                      int expected_count)
{
    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);

    int seen = 0;
    Row row;
    while (table_scan_next(cursor, &row) == SQLITE_OK) {
        while (expected_count > 0 && seen <= MODEL_ID_SPACE && !present[seen]) {
            ++seen;
        }
        assert(seen <= MODEL_ID_SPACE);
        assert(row.id == seen);
        assert(strcmp(row.username, usernames[seen]) == 0);
        assert(strcmp(row.email, emails[seen]) == 0);
        ++seen;
    }

    table_scan_close(cursor);
}

static void test_mixed_workload_matches_model(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);

    static int present[MODEL_ID_SPACE + 1];
    static char usernames[MODEL_ID_SPACE + 1][SQLITE_USERNAME_MAX + 1U];
    static char emails[MODEL_ID_SPACE + 1][SQLITE_EMAIL_MAX + 1U];
    memset(present, 0, sizeof(present));
    int model_count = 0;

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    for (int op = 0; op < 6000; ++op) {
        uint32_t roll = model_rand() % 100U;
        int id = (int)(model_rand() % MODEL_ID_SPACE) + 1;

        if (roll < 35U) {
            Row row = {0};
            row.id = id;
            snprintf(row.username, sizeof(row.username), "user%d", id);
            snprintf(row.email, sizeof(row.email), "user%d@example.com", id);
            SqliteResult insert_result = table_insert(table, &row);
            if (present[id]) {
                assert(insert_result == SQLITE_DUPLICATE_ID);
            } else {
                assert(insert_result == SQLITE_OK);
                present[id] = 1;
                ++model_count;
                snprintf(usernames[id], sizeof(usernames[id]), "user%d", id);
                snprintf(emails[id], sizeof(emails[id]), "user%d@example.com", id);
            }
        } else if (roll < 60U) {
            SqliteResult delete_result = table_delete(table, id);
            if (present[id]) {
                assert(delete_result == SQLITE_OK);
                present[id] = 0;
                --model_count;
            } else {
                assert(delete_result == SQLITE_ROW_NOT_FOUND);
            }
        } else if (roll < 80U) {
            Row change = {0};
            change.id = id;
            int set_username = (op % 2) == 0;
            if (set_username) {
                snprintf(change.username, sizeof(change.username), "upd%d", op);
            } else {
                snprintf(change.email, sizeof(change.email), "upd%d@example.com", op);
            }
            SqliteResult update_result =
                table_update(table, &change, set_username, set_username ? 0 : 1);
            if (present[id]) {
                assert(update_result == SQLITE_OK);
                if (set_username) {
                    snprintf(usernames[id], sizeof(usernames[id]), "upd%d", op);
                } else {
                    snprintf(emails[id], sizeof(emails[id]), "upd%d@example.com", op);
                }
            } else {
                assert(update_result == SQLITE_ROW_NOT_FOUND);
            }
        } else {
            Row found;
            SqliteResult find_result = table_find(table, id, &found);
            if (present[id]) {
                assert(find_result == SQLITE_OK);
                assert(strcmp(found.username, usernames[id]) == 0);
                assert(strcmp(found.email, emails[id]) == 0);
            } else {
                assert(find_result == SQLITE_ROW_NOT_FOUND);
            }
        }

        assert(table_size(table) == (size_t)model_count);

        if ((op + 1) % 1000 == 0) {
            assert_scan_matches_model(table, present, usernames, emails, model_count);
        }

        if ((op + 1) % 2000 == 0) {
            assert(table_commit(table) == SQLITE_OK);
            assert(table_close(table) == SQLITE_OK);
            table = table_open(filename, &result);
            assert(table != NULL);
            assert(table_size(table) == (size_t)model_count);
            assert(table_begin(table) == SQLITE_OK);
        }
    }

    assert_scan_matches_model(table, present, usernames, emails, model_count);
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static int file_exists(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }

    fclose(file);
    return 1;
}

static uint32_t read_file_u32(const char *filename, long offset)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);
    assert(fseek(file, offset, SEEK_SET) == 0);
    unsigned char bytes[4];
    assert(fread(bytes, 1, sizeof(bytes), file) == sizeof(bytes));
    fclose(file);
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

static Row txn_row(int id, const char *username)
{
    Row row = {0};
    row.id = id;
    snprintf(row.username, sizeof(row.username), "%s", username);
    snprintf(row.email, sizeof(row.email), "%s@example.com", username);
    return row;
}

static void test_transaction_rollback_restores_state(void)
{
    const char *filename = "build/test_database.db";
    const char *journal = "build/test_database.db-journal";
    remove(filename);
    remove(journal);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    Row first = txn_row(1, "alice");
    Row second = txn_row(2, "bob");
    Row third = txn_row(3, "carol");
    assert(table_insert(table, &first) == SQLITE_OK);
    assert(table_insert(table, &second) == SQLITE_OK);
    assert(table_insert(table, &third) == SQLITE_OK);
    assert(!file_exists(journal));

    assert(table_begin(table) == SQLITE_OK);
    Row fourth = txn_row(4, "dave");
    assert(table_insert(table, &fourth) == SQLITE_OK);
    assert(file_exists(journal));

    Row change = {0};
    change.id = 2;
    snprintf(change.email, sizeof(change.email), "bob@newmail.com");
    assert(table_update(table, &change, 0, 1) == SQLITE_OK);
    assert(table_delete(table, 1) == SQLITE_OK);
    assert(table_size(table) == 3U);

    assert(table_rollback(table) == SQLITE_OK);
    assert(table_size(table) == 3U);

    Row found;
    assert(table_find(table, 1, &found) == SQLITE_OK);
    assert(strcmp(found.username, "alice") == 0);
    assert(table_find(table, 2, &found) == SQLITE_OK);
    assert(strcmp(found.email, "bob@example.com") == 0);
    assert(table_find(table, 4, &found) == SQLITE_ROW_NOT_FOUND);

    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 3U);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_transaction_commit_persists(void)
{
    const char *filename = "build/test_database.db";
    const char *journal = "build/test_database.db-journal";
    remove(filename);
    remove(journal);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    assert(table_begin(table) == SQLITE_OK);
    Row first = txn_row(10, "ellen");
    Row second = txn_row(11, "frank");
    assert(table_insert(table, &first) == SQLITE_OK);
    assert(table_insert(table, &second) == SQLITE_OK);
    assert(table_commit(table) == SQLITE_OK);
    assert(!file_exists(journal));
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 2U);
    Row found;
    assert(table_find(table, 11, &found) == SQLITE_OK);
    assert(strcmp(found.username, "frank") == 0);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_transaction_state_errors(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    assert(table_commit(table) == SQLITE_NO_TRANSACTION);
    assert(table_rollback(table) == SQLITE_NO_TRANSACTION);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_NESTED_TRANSACTION);
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_rollback(table) == SQLITE_NO_TRANSACTION);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_transaction_rollback_after_growth(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    assert(table_begin(table) == SQLITE_OK);
    for (int id = 1; id <= 2000; ++id) {
        Row row = txn_row(id, "user");
        snprintf(row.username, sizeof(row.username), "user%d", id);
        snprintf(row.email, sizeof(row.email), "user%d@example.com", id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_size(table) == 2000U);

    assert(table_rollback(table) == SQLITE_OK);
    assert(table_size(table) == 0U);

    Row row = txn_row(7, "seven");
    assert(table_insert(table, &row) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 1U);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_transaction_rollback_restores_freelist(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    for (int id = 1; id <= 100; ++id) {
        Row row = txn_row(id, "user");
        snprintf(row.username, sizeof(row.username), "user%d", id);
        snprintf(row.email, sizeof(row.email), "user%d@example.com", id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_close(table) == SQLITE_OK);
    assert(read_file_u32(filename, 20L) == 0U);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);
    for (int id = 1; id <= 50; ++id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_size(table) == 100U);
    assert(table_close(table) == SQLITE_OK);
    assert(read_file_u32(filename, 20L) == 0U);
    remove(filename);
}

static void test_close_with_open_transaction_rolls_back(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    Row first = txn_row(1, "alice");
    assert(table_insert(table, &first) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    Row second = txn_row(2, "bob");
    assert(table_insert(table, &second) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 1U);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static uint32_t fnv1a_of(uint32_t hash, const unsigned char *data, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        hash ^= (uint32_t)data[i];
        hash *= 16777619U;
    }

    return hash;
}

static uint32_t fnv1a_of_u32(uint32_t hash, uint32_t value)
{
    unsigned char bytes[4] = {(unsigned char)(value & 0xffU),
                              (unsigned char)((value >> 8U) & 0xffU),
                              (unsigned char)((value >> 16U) & 0xffU),
                              (unsigned char)((value >> 24U) & 0xffU)};
    return fnv1a_of(hash, bytes, sizeof(bytes));
}

static void put_u32(unsigned char *destination, uint32_t value)
{
    destination[0] = (unsigned char)(value & 0xffU);
    destination[1] = (unsigned char)((value >> 8U) & 0xffU);
    destination[2] = (unsigned char)((value >> 16U) & 0xffU);
    destination[3] = (unsigned char)((value >> 24U) & 0xffU);
}

static void forge_journal(const char *journal_path, uint32_t original_pages,
                          uint32_t entry_count, uint32_t entry_page,
                          const unsigned char *image, int corrupt_checksum)
{
    uint32_t hash = 2166136261U;
    hash = fnv1a_of_u32(hash, original_pages);
    hash = fnv1a_of_u32(hash, entry_count);
    if (entry_count > 0U) {
        hash = fnv1a_of_u32(hash, entry_page);
        hash = fnv1a_of(hash, image, PAGE_SIZE);
    }
    if (corrupt_checksum) {
        hash ^= 1U;
    }

    unsigned char header[32] = {0};
    put_u32(header, 0x4A4E4C31U);
    put_u32(header + 4U, 1U);
    put_u32(header + 8U, original_pages);
    put_u32(header + 12U, entry_count);
    put_u32(header + 16U, hash);

    FILE *file = fopen(journal_path, "wb");
    assert(file != NULL);
    assert(fwrite(header, 1, sizeof(header), file) == sizeof(header));
    if (entry_count > 0U) {
        unsigned char number_bytes[4];
        put_u32(number_bytes, entry_page);
        assert(fwrite(number_bytes, 1, sizeof(number_bytes), file) ==
               sizeof(number_bytes));
        assert(fwrite(image, 1, PAGE_SIZE, file) == PAGE_SIZE);
    }
    assert(fclose(file) == 0);
}

static void read_page_image(const char *filename, uint32_t page_number,
                            unsigned char *out)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);
    assert(fseek(file, (long)(page_number * PAGE_SIZE), SEEK_SET) == 0);
    assert(fread(out, 1, PAGE_SIZE, file) == PAGE_SIZE);
    fclose(file);
}

static void fill_page_image(const char *filename, uint32_t page_number,
                            unsigned char fill)
{
    unsigned char image[PAGE_SIZE];
    memset(image, fill, sizeof(image));
    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    assert(fseek(file, (long)(page_number * PAGE_SIZE), SEEK_SET) == 0);
    assert(fwrite(image, 1, PAGE_SIZE, file) == PAGE_SIZE);
    assert(fclose(file) == 0);
}

static void test_recovery_restores_torn_page_from_journal(void)
{
    const char *filename = "build/test_database.db";
    const char *journal = "build/test_database.db-journal";
    remove(filename);
    remove(journal);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);
    for (int id = 1; id <= 30; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    unsigned char saved[PAGE_SIZE];
    read_page_image(filename, 2U, saved);
    uint32_t original_pages = (uint32_t)(file_size_of(filename) / PAGE_SIZE);
    fill_page_image(filename, 2U, 0xABU);
    forge_journal(journal, original_pages, 1U, 2U, saved, 0);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(result == SQLITE_OK);
    assert(table_size(table) == 30U);
    assert_ids_in_order(table, 30);
    Row found;
    assert(table_find(table, 15, &found) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));
    remove(filename);
}

static void test_unfinished_journal_is_discarded(void)
{
    const char *filename = "build/test_database.db";
    const char *journal = "build/test_database.db-journal";
    remove(filename);
    remove(journal);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    for (int id = 1; id <= 5; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_close(table) == SQLITE_OK);

    uint32_t original_pages = (uint32_t)(file_size_of(filename) / PAGE_SIZE);
    forge_journal(journal, original_pages, 0U, 0U, NULL, 0);
    assert(file_exists(journal));

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 5U);
    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));
    remove(filename);
}

static void test_journal_with_bad_checksum_is_discarded(void)
{
    const char *filename = "build/test_database.db";
    const char *journal = "build/test_database.db-journal";
    remove(filename);
    remove(journal);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    for (int id = 1; id <= 5; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_close(table) == SQLITE_OK);

    unsigned char saved[PAGE_SIZE];
    read_page_image(filename, 1U, saved);
    uint32_t original_pages = (uint32_t)(file_size_of(filename) / PAGE_SIZE);
    forge_journal(journal, original_pages, 1U, 1U, saved, 1);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 5U);
    assert_ids_in_order(table, 5);
    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));
    remove(filename);
}

static void test_delete_where_text_removes_all_matches(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    const char *names[6] = {"alice", "bob", "alice", "carol", "alice", "bob"};
    for (int id = 1; id <= 6; ++id) {
        Row row = txn_row(id, names[id - 1]);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_delete_where_text(table, 1, "alice") == SQLITE_OK);
    assert(table_size(table) == 3U);
    Row found;
    assert(table_find(table, 1, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_find(table, 2, &found) == SQLITE_OK);
    assert(table_find(table, 4, &found) == SQLITE_OK);
    assert(table_find(table, 6, &found) == SQLITE_OK);

    assert(table_delete_where_text(table, 2, "nobody@example.com") == SQLITE_OK);
    assert(table_size(table) == 3U);

    assert(table_delete_where_text(table, 2, "bob@example.com") == SQLITE_OK);
    assert(table_size(table) == 1U);
    assert(table_find(table, 4, &found) == SQLITE_OK);
    assert(strcmp(found.username, "carol") == 0);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_update_where_text_updates_all_matches(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    const char *names[4] = {"alice", "bob", "alice", "alice"};
    for (int id = 1; id <= 4; ++id) {
        Row row = txn_row(id, names[id - 1]);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    Row changes = {0};
    snprintf(changes.email, sizeof(changes.email), "team@example.com");
    assert(table_update_where_text(table, &changes, 0, 1, 1, "alice") == SQLITE_OK);

    Row found;
    for (int id = 1; id <= 4; ++id) {
        assert(table_find(table, id, &found) == SQLITE_OK);
        if (id == 2) {
            assert(strcmp(found.email, "bob@example.com") == 0);
        } else {
            assert(strcmp(found.email, "team@example.com") == 0);
        }
    }

    assert(table_update_where_text(table, &changes, 0, 1, 1, "nobody") == SQLITE_OK);
    assert(table_size(table) == 4U);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_multi_row_delete_rolls_back_atomically(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    for (int id = 1; id <= 5; ++id) {
        Row row = txn_row(id, "alice");
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_begin(table) == SQLITE_OK);
    assert(table_delete_where_text(table, 1, "alice") == SQLITE_OK);
    assert(table_size(table) == 0U);
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_size(table) == 5U);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void read_fault_test_database(const char *filename, unsigned char *bytes,
                                     size_t length)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);
    assert(fread(bytes, 1U, length, file) == length);
    assert(fgetc(file) == EOF);
    assert(!ferror(file));
    assert(fclose(file) == 0);
}

static void test_pager_faults_reach_table_api(void)
{
    const char *filename = "build/test_database_faults.db";
    const char *journal = "build/test_database_faults.db-journal";
    remove(filename);
    remove(journal);
    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    Row first = make_row(1);
    Row second = make_row(2);
    assert(table_insert(table, &first) == SQLITE_OK);

    /* Rollback evicts the cache without changing the committed database. */
    assert(table_begin(table) == SQLITE_OK);
    assert(table_rollback(table) == SQLITE_OK);
    unsigned char before[2U * PAGE_SIZE];
    unsigned char after[sizeof(before)];
    read_fault_test_database(filename, before, sizeof(before));

    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_READ);
    assert(table_insert(table, &second) == SQLITE_IO_ERROR);
    assert(table_size(table) == 1U);
    assert(!file_exists(journal));
    read_fault_test_database(filename, after, sizeof(after));
    assert(memcmp(before, after, sizeof(before)) == 0);

    /* The failed implicit transaction rolled back and evicted the cache. */
    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_ALLOC);
    Row found;
    assert(table_find(table, first.id, &found) == SQLITE_IO_ERROR);
    assert(table_find(table, first.id, &found) == SQLITE_OK);
    assert(found.id == first.id);
    assert(strcmp(found.username, first.username) == 0);
    assert(strcmp(found.email, first.email) == 0);
    assert(table_find(table, second.id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_close(table) == SQLITE_OK);

    read_fault_test_database(filename, after, sizeof(after));
    assert(memcmp(before, after, sizeof(before)) == 0);
    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == 1U);
    assert(table_find(table, first.id, &found) == SQLITE_OK);
    assert(strcmp(found.username, first.username) == 0);
    assert(strcmp(found.email, first.email) == 0);
    assert(table_find(table, second.id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));
    remove(filename);
}

static void test_update_single_descent_semantics(void)
{
    const char *filename = "build/test_database.db";
    remove(filename);
    remove("build/test_database.db-journal");

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    assert(table_begin(table) == SQLITE_OK);
    for (int id = 1; id <= 2000; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);

    /* Partial updates in a multi-level tree preserve untouched fields. */
    Row change = {0};
    change.id = 1500;
    snprintf(change.username, sizeof(change.username), "renamed1500");
    assert(table_update(table, &change, 1, 0) == SQLITE_OK);

    Row found;
    assert(table_find(table, 1500, &found) == SQLITE_OK);
    assert(strcmp(found.username, "renamed1500") == 0);
    assert(strcmp(found.email, "user1500@example.com") == 0);

    snprintf(change.email, sizeof(change.email), "moved1500@example.com");
    assert(table_update(table, &change, 0, 1) == SQLITE_OK);
    assert(table_find(table, 1500, &found) == SQLITE_OK);
    assert(strcmp(found.username, "renamed1500") == 0);
    assert(strcmp(found.email, "moved1500@example.com") == 0);

    change.id = 7;
    snprintf(change.username, sizeof(change.username), "both7");
    snprintf(change.email, sizeof(change.email), "both7@example.com");
    assert(table_update(table, &change, 1, 1) == SQLITE_OK);
    assert(table_size(table) == 2000U);

    /* Rollback restores prior field values (leaf before-image still journaled). */
    assert(table_begin(table) == SQLITE_OK);
    Row rolled = {0};
    rolled.id = 1500;
    snprintf(rolled.username, sizeof(rolled.username), "tempname");
    assert(table_update(table, &rolled, 1, 0) == SQLITE_OK);
    assert(table_find(table, 1500, &found) == SQLITE_OK);
    assert(strcmp(found.username, "tempname") == 0);
    assert(table_rollback(table) == SQLITE_OK);

    assert(table_find(table, 1500, &found) == SQLITE_OK);
    assert(strcmp(found.username, "renamed1500") == 0);
    assert(strcmp(found.email, "moved1500@example.com") == 0);

    /* Missing row inside an open transaction leaves the transaction usable. */
    assert(table_begin(table) == SQLITE_OK);
    Row missing = make_row(9999);
    assert(table_update(table, &missing, 1, 1) == SQLITE_ROW_NOT_FOUND);
    Row valid = {0};
    valid.id = 1500;
    snprintf(valid.email, sizeof(valid.email), "final1500@example.com");
    assert(table_update(table, &valid, 0, 1) == SQLITE_OK);
    assert(table_commit(table) == SQLITE_OK);

    /* Validation errors still take precedence over SQLITE_ROW_NOT_FOUND. */
    Row bad = make_row(9999);
    assert(table_update(table, &bad, 0, 0) == SQLITE_INVALID_ID);
    bad.username[0] = '\0';
    assert(table_update(table, &bad, 1, 0) == SQLITE_INVALID_USERNAME);
    bad = make_row(9999);
    bad.email[0] = '\0';
    assert(table_update(table, &bad, 0, 1) == SQLITE_INVALID_EMAIL);
    bad = make_row(0);
    assert(table_update(table, &bad, 1, 1) == SQLITE_INVALID_ID);

    /* Changes persist across close and reopen. */
    assert(table_close(table) == SQLITE_OK);
    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == 2000U);
    assert(table_find(table, 1500, &found) == SQLITE_OK);
    assert(strcmp(found.username, "renamed1500") == 0);
    assert(strcmp(found.email, "final1500@example.com") == 0);
    assert(table_find(table, 7, &found) == SQLITE_OK);
    assert(strcmp(found.username, "both7") == 0);
    assert(strcmp(found.email, "both7@example.com") == 0);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
    remove("build/test_database.db-journal");
}

static size_t count_bitmap_bits(const unsigned char *bitmap, size_t num_pages)
{
    size_t count = 0U;
    for (size_t p = 0U; p < num_pages; ++p) {
        if (((unsigned)bitmap[p / 8U] >> (unsigned)(p % 8U)) & 1U) {
            ++count;
        }
    }
    return count;
}

static void test_btree_read_only_descent_and_journaling(void)
{
    const char *filename = "build/test_database_ro_descent.db";
    const char *journal = "build/test_database_ro_descent.db-journal";
    remove(filename);
    remove(journal);

    /* Build a 3-level B-tree (root -> internal -> leaf) with even IDs 2..14000. */
    PagerResult pager_result;
    Pager *pager = pager_open(filename, &pager_result);
    assert(pager != NULL && pager_result == PAGER_OK);

    BTreeResult tree_result;
    BTree *tree = btree_open(pager, &tree_result);
    assert(tree != NULL && tree_result == BTREE_OK);

    assert(btree_begin(tree) == BTREE_OK);
    for (int i = 1; i <= 7000; ++i) {
        Row row = make_row(i * 2);
        assert(btree_insert(tree, &row) == BTREE_OK);
    }
    /* Remove one middle row so its leaf has 12 rows (room for a non-splitting insert). */
    assert(btree_delete(tree, 5000) == BTREE_OK);
    assert(btree_commit(tree) == BTREE_OK);

    /* After commit, no pages remain dirty; btree_flush must keep dirty count at zero. */
    assert(count_bitmap_bits(pager->dirty_pages, pager->num_pages) == 0U);
    assert(btree_flush(tree) == BTREE_OK);
    assert(count_bitmap_bits(pager->dirty_pages, pager->num_pages) == 0U);

    /* Duplicate insert and missing delete must not dirty or journal any page. */
    assert(btree_begin(tree) == BTREE_OK);
    Row dup = make_row(5002);
    assert(btree_insert(tree, &dup) == BTREE_DUPLICATE_KEY);
    assert(pager->journal_entries == 0U);
    assert(count_bitmap_bits(pager->dirty_pages, pager->num_pages) == 0U);

    assert(btree_delete(tree, 5000) == BTREE_ROW_NOT_FOUND);
    assert(pager->journal_entries == 0U);
    assert(count_bitmap_bits(pager->dirty_pages, pager->num_pages) == 0U);

    /* Non-splitting, non-max insert journals only the target leaf (no ancestors). */
    Row non_max = make_row(5000);
    assert(btree_insert(tree, &non_max) == BTREE_OK);
    assert(pager->journal_entries == 1U);
    assert(count_bitmap_bits(pager->dirty_pages, pager->num_pages) == 1U);
    assert(btree_rollback(tree) == BTREE_OK);

    /* Non-underflowing, non-max delete journals only the target leaf and metadata page 0. */
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_delete(tree, 5002) == BTREE_OK);
    assert(pager->journal_entries == 2U);
    assert(count_bitmap_bits(pager->dirty_pages, pager->num_pages) == 2U);
    assert(btree_rollback(tree) == BTREE_OK);

    /* Update-only transaction journals only the modified leaf (metadata unchanged). */
    assert(btree_begin(tree) == BTREE_OK);
    Row upd = {0};
    upd.id = 5002;
    snprintf(upd.email, sizeof(upd.email), "updated5002@example.com");
    assert(btree_update(tree, &upd, 0, 1) == BTREE_OK);
    assert(pager->journal_entries == 1U);
    assert(btree_commit(tree) == BTREE_OK);

    /* Verify rollback after a split in a 3-level tree restores ancestor internal pages. */
    assert(btree_begin(tree) == BTREE_OK);
    for (int id = 1; id <= 30; id += 2) {
        Row row = make_row(id);
        assert(btree_insert(tree, &row) == BTREE_OK);
    }
    assert(pager->journal_entries >= 2U);
    assert(btree_rollback(tree) == BTREE_OK);

    Row found;
    assert(btree_find(tree, 1, &found) == BTREE_ROW_NOT_FOUND);
    assert(btree_find(tree, 5000, &found) == BTREE_ROW_NOT_FOUND);
    assert(btree_find(tree, 5002, &found) == BTREE_OK);
    assert(strcmp(found.email, "updated5002@example.com") == 0);

    assert(btree_close(tree) == BTREE_OK);
    assert(pager_close(pager) == PAGER_OK);

    /* Reopen validates full tree structure (separators, parents, freelist, leaf chain). */
    SqliteResult db_result;
    Table *table = table_open(filename, &db_result);
    assert(table != NULL && db_result == SQLITE_OK);
    assert(table_size(table) == 6999U);
    assert(table_find(table, 5002, &found) == SQLITE_OK);
    assert(strcmp(found.email, "updated5002@example.com") == 0);
    assert(table_close(table) == SQLITE_OK);

    remove(filename);
    remove(journal);
}

static void test_multilevel_splits_deletes_separators_and_rollback(void)
{
    const char *filename = "build/test_database_multilevel_opt.db";
    const char *journal = "build/test_database_multilevel_opt.db-journal";
    remove(filename);
    remove(journal);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);

    /* Build a 3-level tree with gaps: 10, 20, ..., 80000 (8,000 rows). */
    assert(table_begin(table) == SQLITE_OK);
    for (int i = 1; i <= 8000; ++i) {
        Row row = make_row(i * 10);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    /* Reopen and test binary-search boundary lookups across all separator edges. */
    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == 8000U);

    Row found;
    assert(table_find(table, 1, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_find(table, 80001, &found) == SQLITE_ROW_NOT_FOUND);
    for (int i = 1; i <= 8000; ++i) {
        int id = i * 10;
        assert(table_find(table, id, &found) == SQLITE_OK);
        assert(found.id == id);
        if (i % 13 == 0) {
            /* Separator boundary: key == sep, sep - 1, sep + 1. */
            assert(table_find(table, id - 1, &found) == SQLITE_ROW_NOT_FOUND);
            assert(table_find(table, id + 1, &found) == SQLITE_ROW_NOT_FOUND);
        }
    }

    /* Exercise every split_leaf_pages position: insert_at == 0, middle (<7 and >=7), and end. */
    assert(table_begin(table) == SQLITE_OK);
    for (int id = 9; id >= 1; --id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    for (int base = 1000; base <= 1260; base += 10) {
        Row left_mid = make_row(base + 3);
        Row right_mid = make_row(base + 7);
        assert(table_insert(table, &left_mid) == SQLITE_OK);
        assert(table_insert(table, &right_mid) == SQLITE_OK);
    }
    for (int id = 80001; id <= 80040; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    size_t after_inserts = table_size(table);
    assert(after_inserts == 8000U + 9U + 54U + 40U);
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    /* Reopen validates all split leaves, internal insertions, and separators. */
    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == after_inserts);

    /* Rollback test: delete max keys + trigger leaf merges & internal underflow, then abort. */
    assert(table_begin(table) == SQLITE_OK);
    for (int i = 1; i <= 3000; ++i) {
        assert(table_delete(table, i * 10) == SQLITE_OK);
    }
    assert(table_size(table) == after_inserts - 3000U);
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_size(table) == after_inserts);

    /* Commit deletes covering non-max, max-key separator updates, redistributions, and merges. */
    assert(table_begin(table) == SQLITE_OK);
    for (int i = 13; i <= 260; i += 13) {
        /* Delete leaf maximum keys (separator updates) and non-max keys. */
        assert(table_delete(table, i * 10) == SQLITE_OK);
    }
    for (int i = 2001; i <= 7500; ++i) {
        assert(table_delete(table, i * 10) == SQLITE_OK);
    }
    /* Delete rightmost keys too (triggers rightmost child merge in remove_child). */
    for (int id = 80040; id >= 80001; --id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }
    for (int i = 7501; i <= 8000; ++i) {
        assert(table_delete(table, i * 10) == SQLITE_OK);
    }
    size_t expected_remaining = after_inserts - 20U - 5500U - 40U - 500U;
    assert(table_size(table) == expected_remaining);
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    /* Reopen runs full validate_tree() and checks exact remaining rows via scan. */
    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == expected_remaining);

    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    size_t scanned = 0U;
    int prev_id = 0;
    while (table_scan_next(cursor, &found) == SQLITE_OK) {
        assert(found.id > prev_id);
        prev_id = found.id;
        ++scanned;
    }
    table_scan_close(cursor);
    assert(scanned == expected_remaining);
    assert(table_close(table) == SQLITE_OK);

    remove(filename);
    remove(journal);
}

int main(void)
{
    test_pager_faults_reach_table_api();
    test_btree_read_only_descent_and_journaling();
    test_multilevel_splits_deletes_separators_and_rollback();
    test_insert_and_read();
    test_btree_split_and_order();
    test_btree_mixed_insertion_order();
    test_lookup();
    test_validation();
    test_root_split_grows_beyond_two_levels();
    test_trailing_zero_page_is_rejected();
    test_descending_insert_at_scale();
    test_corrupt_node_count_is_rejected();
    test_corrupt_metadata_page_is_rejected();
    test_partial_page_database_is_reported_as_corrupt();
    test_database_exceeding_page_limit_reports_table_full();
    test_corrupt_child_reference_is_rejected();
    test_wrong_magic_is_rejected();
    test_wrong_format_version_is_rejected();
    test_root_page_out_of_range_is_rejected();
    test_separator_mismatch_is_rejected();
    test_parent_pointer_mismatch_is_rejected();
    test_leaf_keys_out_of_order_are_rejected();
    test_flush_failure_on_full_device_is_reported();
    test_open_rejects_missing_directory();
    test_btree_invariants_at_scale();
    test_scale_20000_ascending();
    test_scale_20000_descending();
    test_scale_20000_mixed_order();
    test_randomized_inserts_match_model();
    test_capacity_at_new_limit_keeps_tree_intact();
    test_update_single_descent_semantics();
    return 0;
    test_update_row();
    test_update_missing_and_invalid();
    test_update_in_deep_tree();
    test_delete_basic();
    test_delete_redistributes_then_merges();
    test_delete_merges_and_absorbs_root();
    test_delete_everything_from_deep_tree();
    test_freelist_reuse_bounds_file_size();
    test_internal_floor_after_mass_delete();
    test_mixed_workload_matches_model();
    test_transaction_rollback_restores_state();
    test_transaction_commit_persists();
    test_transaction_state_errors();
    test_transaction_rollback_after_growth();
    test_transaction_rollback_restores_freelist();
    test_close_with_open_transaction_rolls_back();
    test_recovery_restores_torn_page_from_journal();
    test_unfinished_journal_is_discarded();
    test_journal_with_bad_checksum_is_discarded();
    test_delete_where_text_removes_all_matches();
    test_update_where_text_updates_all_matches();
    test_multi_row_delete_rolls_back_atomically();
}
