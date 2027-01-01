#include "btree.h"
#include "sqlite.h"

#include "test_paths.h"

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <direct.h>
#endif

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
    SqliteResult step;
    while ((step = table_scan_next(cursor, &row)) == SQLITE_OK) {
        assert(row.id == expected);
        ++expected;
    }
    assert(step == SQLITE_ROW_NOT_FOUND);
    table_scan_close(cursor);
    assert(expected == expected_count + 1);
}

static void test_insert_and_read(void)
{
    const char *filename = TEST_DB("test_database");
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
    const char *filename = TEST_DB("test_btree");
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
    const char *filename = TEST_DB("test_btree_mixed");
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
    const char *filename = TEST_DB("test_lookup");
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
    const char *filename = TEST_DB("test_validation");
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

    const int rows = (int)(BTREE_LEAF_MAX_CELLS + BTREE_LEAF_MIN_CELLS);
    for (int id = 1; id <= rows; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    assert(table_commit(table) == SQLITE_OK);
    assert(table_flush(table) == SQLITE_OK);
    table_destroy(table);
}

static void test_corrupt_node_count_is_rejected(void)
{
    const char *filename = TEST_DB("test_corrupt_count");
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
    const char *filename = TEST_DB("test_too_many_pages");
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
    const char *filename = TEST_DB("test_partial_page");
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
    const char *filename = TEST_DB("test_corrupt_metadata");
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
    const char *filename = TEST_DB("test_corrupt_child");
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
    const char *filename = TEST_DB("test_wrong_magic");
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
    const char *filename = TEST_DB("test_wrong_version");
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
    const char *filename = TEST_DB("test_root_range");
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
    const char *filename = TEST_DB("test_separator");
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
    const char *filename = TEST_DB("test_parent");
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
    const char *filename = TEST_DB("test_key_order");
    create_database_with_split(filename);

    FILE *file = fopen(filename, "r+b");
    assert(file != NULL);
    write_u32_le(file, 3L * (long)PAGE_SIZE + (long)BTREE_NODE_HEADER_SIZE,
                 (uint32_t)BTREE_LEAF_MAX_CELLS);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table == NULL);
    assert(result == SQLITE_CORRUPT);
    remove(filename);
}

static void test_root_split_grows_beyond_two_levels(void)
{
    const char *filename = TEST_DB("test_root_split");
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    /* Overflow a full root and continue inserting into the new level. */
    const int total_rows = (int)((BTREE_INTERNAL_MAX_CELLS + 2U) * BTREE_LEAF_MAX_CELLS);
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
    const char *filename = TEST_DB("test_trailing_page");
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
    const char *filename = TEST_DB("test_descending");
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
    Table *table = table_open(TEST_DB("no_such_dir/x"), &result);
    assert(table == NULL);
    assert(result == SQLITE_IO_ERROR);
}

static void test_btree_invariants_at_scale(void)
{
    const char *filename = TEST_DB("test_scale");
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
    const char *filename = TEST_DB("test_scale_ascending");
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
    const char *filename = TEST_DB("test_scale_descending");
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
    const char *filename = TEST_DB("test_scale_mixed");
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
    const char *filename = TEST_DB("test_randomized");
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

/* Ascending splits leave a full leaf behind. At each internal level,
 * completed nodes retain the left half of an overflowing child list. */
static size_t ascending_pages(size_t rows)
{
    const size_t fanout = BTREE_INTERNAL_MAX_CELLS + 1U;
    const size_t left = (fanout + 1U) / 2U;
    size_t nodes = (rows + BTREE_LEAF_MAX_CELLS - 1U) / BTREE_LEAF_MAX_CELLS;
    size_t pages = 1U + nodes; /* metadata and leaves */
    while (nodes > 1U) {
        nodes = nodes <= fanout ? 1U : 1U + (nodes - fanout + left - 1U) / left;
        pages += nodes;
    }
    return pages;
}

static void test_capacity_at_new_limit_keeps_tree_intact(void)
{
    const char *filename = TEST_DB("test_capacity_new");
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
    assert(ascending_pages((size_t)inserted) <= TABLE_MAX_PAGES);
    assert(ascending_pages((size_t)inserted + 1U) > TABLE_MAX_PAGES);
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
    const char *filename = TEST_DB("test_database");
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
    const char *filename = TEST_DB("test_database");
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
    const char *filename = TEST_DB("test_database");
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
    SqliteResult step;
    while ((step = table_scan_next(cursor, &row)) == SQLITE_OK) {
        assert(seen < expected_count);
        assert(row.id == expected[seen]);
        ++seen;
    }
    assert(step == SQLITE_ROW_NOT_FOUND);
    table_scan_close(cursor);
    assert(seen == expected_count);
}

/* Metadata contains magic, version, root, row count, free head and free count. */
enum {
    META_ROOT_OFFSET = 2U * sizeof(uint32_t),
    META_FREE_OFFSET = META_ROOT_OFFSET + 2U * sizeof(uint32_t)
};

static uint32_t probe_u32(const unsigned char *page, size_t offset)
{
    return (uint32_t)page[offset] | ((uint32_t)page[offset + 1U] << 8U) |
           ((uint32_t)page[offset + 2U] << 16U) |
           ((uint32_t)page[offset + 3U] << 24U);
}

static void read_freelist(const char *filename, uint32_t *head, uint32_t *count)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);

    unsigned char bytes[2U * sizeof(uint32_t)];
    assert(fseek(file, META_FREE_OFFSET, SEEK_SET) == 0);
    assert(fread(bytes, 1, sizeof(bytes), file) == sizeof(bytes));
    assert(fclose(file) == 0);

    *head = probe_u32(bytes, 0U);
    *count = probe_u32(bytes, sizeof(uint32_t));
}

static void test_delete_basic(void)
{
    const char *filename = TEST_DB("test_database");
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
    const char *filename = TEST_DB("test_database");
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    /* Fill two leaves and start a third. Leave the middle one a row short. */
    const int full = (int)BTREE_LEAF_MAX_CELLS;
    const int last = 2 * full + 1;
    const int deleted_through = 2 * full - (int)BTREE_LEAF_MIN_CELLS + 1;
    int expected[2U * BTREE_LEAF_MAX_CELLS + 1U];
    int kept = 0;
    for (int id = 1; id <= last; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
        if (id <= full || id > deleted_through) {
            expected[kept++] = id;
        }
    }

    for (int id = full + 1; id <= deleted_through; ++id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }

    assert_scan_ids(table, expected, kept);
    assert(table_size(table) == (size_t)kept);
    assert(table_close(table) == SQLITE_OK);

    uint32_t head = 99U;
    uint32_t count = 99U;
    read_freelist(filename, &head, &count);
    assert(head == 0U);
    assert(count == 0U);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_delete(table, last) == SQLITE_OK);
    assert_scan_ids(table, expected, kept - 1);
    assert(table_close(table) == SQLITE_OK);

    read_freelist(filename, &head, &count);
    assert(head != 0U);
    assert(count == 1U);
    remove(filename);
}

static void test_delete_merges_and_absorbs_root(void)
{
    const char *filename = TEST_DB("test_database");
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    const int split = (int)BTREE_LEAF_MAX_CELLS + 1;
    const int merged = 2 * (int)BTREE_LEAF_MIN_CELLS - 1;
    for (int id = 1; id <= split; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    for (int id = split; id > merged; --id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }
    assert(table_size(table) == (size_t)merged);
    assert_ids_in_order(table, merged);
    assert(table_close(table) == SQLITE_OK);

    uint32_t head = 0U;
    uint32_t count = 0U;
    read_freelist(filename, &head, &count);
    assert(count == 2U);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert_ids_in_order(table, merged);

    for (int id = merged + 1; id <= split; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert_ids_in_order(table, split);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static long file_size_of(const char *filename);

static void test_delete_everything_from_deep_tree(void)
{
    const char *filename = TEST_DB("test_database");
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);
    const int total = 2000;
    const int half = total / 2;

    for (int id = 1; id <= total; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }

    for (int i = 0; i < half; ++i) {
        int id = (i * 37) % total + 1;
        assert(table_delete(table, id) == SQLITE_OK);
    }
    assert(table_size(table) == (size_t)(total - half));
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_size(table) == (size_t)(total - half));
    assert(table_begin(table) == SQLITE_OK);

    for (int i = half; i < total; ++i) {
        int id = (i * 37) % total + 1;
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
    /* Only the metadata and empty root remain outside the freelist. */
    assert(((size_t)count + 2U) * PAGE_SIZE == (size_t)file_size_of(filename));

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
    assert(fclose(file) == 0);
    return size;
}

static void test_freelist_reuse_bounds_file_size(void)
{
    const char *filename = TEST_DB("test_database");
    remove(filename);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);

    const int total = 2000;
    const int replaced = 1495;
    const int first_new_id = 5001;
    for (int id = 1; id <= total; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);
    long peak_size = file_size_of(filename);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);
    for (int id = 1; id <= replaced; ++id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }
    for (int id = first_new_id; id < first_new_id + replaced; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_size(table) == (size_t)total);

    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    int expected = replaced + 1;
    Row row;
    for (int i = 0; i < total; ++i) {
        assert(table_scan_next(cursor, &row) == SQLITE_OK);
        if (expected == total + 1) {
            expected = first_new_id;
        }
        assert(row.id == expected);
        ++expected;
    }
    assert(table_scan_next(cursor, &row) == SQLITE_ROW_NOT_FOUND);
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

static void test_internal_floor_after_mass_delete(void)
{
    const char *filename = TEST_DB("test_database");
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

    assert((size_t)size % PAGE_SIZE == 0U);
    size_t page_total = (size_t)size / PAGE_SIZE;
    unsigned char *is_free = calloc(page_total, sizeof(*is_free));
    assert(is_free != NULL);

    uint32_t root_page = probe_u32(data, META_ROOT_OFFSET);
    uint32_t free_page = probe_u32(data, META_FREE_OFFSET);
    while (free_page != 0U) {
        assert(free_page < page_total);
        assert(!is_free[free_page]);
        is_free[free_page] = 1U;
        free_page = probe_u32(data + ((size_t)free_page * PAGE_SIZE), 0U);
    }

    size_t internal_seen = 0;
    for (size_t page_number = 1; page_number < page_total; ++page_number) {
        if (is_free[page_number] != 0U) {
            continue;
        }
        const unsigned char *page = data + (page_number * PAGE_SIZE);
        if (page[0] == 2U && page_number != root_page) {
            uint32_t children = probe_u32(page, 8U) + 1U;
            assert(children >= BTREE_INTERNAL_MIN_CHILDREN);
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
    while ((result = table_scan_next(cursor, &row)) == SQLITE_OK) {
        assert(row.id == expected);
        ++expected;
    }
    assert(result == SQLITE_ROW_NOT_FOUND);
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

    int expected_id = 1;
    Row row;
    for (int seen = 0; seen < expected_count; ++seen) {
        while (expected_id <= MODEL_ID_SPACE && !present[expected_id]) {
            ++expected_id;
        }
        assert(expected_id <= MODEL_ID_SPACE);
        assert(table_scan_next(cursor, &row) == SQLITE_OK);
        assert(row.id == expected_id);
        assert(strcmp(row.username, usernames[expected_id]) == 0);
        assert(strcmp(row.email, emails[expected_id]) == 0);
        ++expected_id;
    }
    assert(table_scan_next(cursor, &row) == SQLITE_ROW_NOT_FOUND);
    table_scan_close(cursor);
}

static void test_mixed_workload_matches_model(void)
{
    const char *filename = TEST_DB("test_database");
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
    const char *filename = TEST_DB("test_database");
    const char *journal = TEST_JOURNAL("test_database");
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
    const char *filename = TEST_DB("test_database");
    const char *journal = TEST_JOURNAL("test_database");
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
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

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

static void assert_table_savepoint_error(Table *table, const char *name, SqliteResult error)
{
    assert(table_savepoint(table, name) == error);
    assert(table_rollback_to(table, name) == error);
    assert(table_release(table, name) == error);
}

static void test_table_savepoint_result_codes(void)
{
    const char *filename = TEST_DB("test_savepoint_results");
    const char *journal = TEST_JOURNAL("test_savepoint_results");
    remove(filename);
    remove(journal);

    assert_table_savepoint_error(NULL, NULL, SQLITE_IO_ERROR);
    assert_table_savepoint_error(NULL, "v", SQLITE_IO_ERROR);
    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert_table_savepoint_error(table, NULL, SQLITE_NO_TRANSACTION);
    assert_table_savepoint_error(table, "", SQLITE_NO_TRANSACTION);
    assert_table_savepoint_error(table, "v", SQLITE_NO_TRANSACTION);
    assert(!file_exists(journal));

    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "_") == SQLITE_OK);
    Row row = txn_row(1, "alice");
    assert(table_insert(table, &row) == SQLITE_OK);
    char longest[SQLITE_SAVEPOINT_NAME_MAX + 1U];
    memset(longest, 'z', sizeof(longest) - 1U);
    longest[sizeof(longest) - 1U] = '\0';
    assert(table_savepoint(table, longest) == SQLITE_OK);
    assert(table_delete(table, row.id) == SQLITE_OK);

    /* The oversized name shares a prefix with a real mark. Never truncate it. */
    char too_long[SQLITE_SAVEPOINT_NAME_MAX + 2U];
    memset(too_long, 'z', sizeof(too_long) - 1U);
    too_long[sizeof(too_long) - 1U] = '\0';
    const char *invalid[] = {NULL, "", "1bad", "bad.name", "a b", "a@b", "a\x80", too_long};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert_table_savepoint_error(table, invalid[i], SQLITE_INVALID_SAVEPOINT_NAME);
    }
    assert(table_rollback_to(table, "a") == SQLITE_NO_SAVEPOINT);
    assert(table_release(table, "a") == SQLITE_NO_SAVEPOINT);
    assert(table_begin(table) == SQLITE_NESTED_TRANSACTION);
    assert(table_size(table) == 0U);
    assert(table_rollback_to(table, longest) == SQLITE_OK);
    Row found;
    assert(table_find(table, row.id, &found) == SQLITE_OK);
    assert(strcmp(found.email, row.email) == 0);
    assert(table_rollback_to(table, "_") == SQLITE_OK);
    assert(table_size(table) == 0U);
    assert(table_release(table, longest) == SQLITE_NO_SAVEPOINT);
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));
    remove(filename);

    assert(strcmp(sqlite_result_string(SQLITE_INVALID_SAVEPOINT_NAME),
                  "invalid savepoint name") == 0);
    assert(strcmp(sqlite_result_string(SQLITE_NO_SAVEPOINT), "no such savepoint") == 0);
}

static void test_table_savepoint_name_ownership(void)
{
    const char *filename = TEST_DB("test_savepoint_copy");
    const char *journal = TEST_JOURNAL("test_savepoint_copy");
    remove(filename);
    remove(journal);
    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    Row original = txn_row(1, "alice");
    Row edited = txn_row(original.id, "typo");
    Row found;
    assert(table_begin(table) == SQLITE_OK);
    assert(table_insert(table, &original) == SQLITE_OK);
    char name[SQLITE_SAVEPOINT_NAME_MAX + 1U];
    char key[sizeof(name)];
    memset(name, 'D', sizeof(name) - 1U);
    memset(key, 'd', sizeof(key) - 1U);
    for (size_t i = 1U; i < sizeof(name) - 1U; i += 3U) {
        name[i] = key[i] = '_';
        if (i + 1U < sizeof(name) - 1U) {
            name[i + 1U] = key[i + 1U] = '1';
        }
    }
    name[sizeof(name) - 1U] = key[sizeof(key) - 1U] = '\0';
    assert(table_savepoint(table, name) == SQLITE_OK);
    /* Change only the last character to catch a truncated key as well. */
    name[sizeof(name) - 2U] = 'X';
    assert(table_update(table, &edited, 0, 1) == SQLITE_OK);
    assert(table_rollback_to(table, name) == SQLITE_NO_SAVEPOINT);
    assert(table_find(table, original.id, &found) == SQLITE_OK);
    assert(strcmp(found.email, edited.email) == 0);
    assert(table_rollback_to(table, key) == SQLITE_OK);
    assert(table_release(table, key) == SQLITE_OK);
    assert(table_release(table, key) == SQLITE_NO_SAVEPOINT);
    assert(table_begin(table) == SQLITE_NESTED_TRANSACTION);
    assert(file_exists(journal));
    assert(table_commit(table) == SQLITE_OK);
    assert(!file_exists(journal));
    assert_table_savepoint_error(table, key, SQLITE_NO_TRANSACTION);
    assert(table_close(table) == SQLITE_OK);

    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == 1U);
    assert(table_find(table, original.id, &found) == SQLITE_OK);
    assert(strcmp(found.username, original.username) == 0);
    assert(strcmp(found.email, original.email) == 0);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_table_savepoint_io_errors(void)
{
    const char *filename = TEST_DB("test_savepoint_io");
    const char *journal = TEST_JOURNAL("test_savepoint_io");
    remove(filename);
    remove(journal);
    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    Row row = make_row(1);
    Row pending = make_row(2);
    Row found;
    assert(table_insert(table, &row) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "p") == SQLITE_OK);
    assert(table_insert(table, &pending) == SQLITE_OK);
    pager_test_fail_next(PAGER_TEST_FAULT_SNAPSHOT_ALLOC);
    assert(table_savepoint(table, "l") == SQLITE_IO_ERROR);
    assert(table_release(table, "l") == SQLITE_NO_SAVEPOINT);
    assert(table_find(table, pending.id, &found) == SQLITE_OK);
    assert(table_rollback_to(table, "p") == SQLITE_OK);
    assert(table_find(table, pending.id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_savepoint(table, "l") == SQLITE_OK);
    assert(table_delete(table, row.id) == SQLITE_OK);

    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    assert(table_commit(table) == SQLITE_IO_ERROR);
    assert_table_savepoint_error(table, "p", SQLITE_IO_ERROR);
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_find(table, row.id, &found) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_rollback_to(table, "p") == SQLITE_NO_SAVEPOINT);
    assert(table_release(table, "l") == SQLITE_NO_SAVEPOINT);
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_insert(table, &pending) == SQLITE_OK);
    assert(!file_exists(journal));
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static Table *open_test_table(const char *filename)
{
    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    return table;
}

static void assert_row_values(const Row *actual, const Row *expected)
{
    assert(actual->id == expected->id);
    assert(strcmp(actual->username, expected->username) == 0);
    assert(strcmp(actual->email, expected->email) == 0);
}

/* Compare both read paths. A restored count alone can hide a stale row version. */
static void assert_table_rows(const Table *table, const Row *expected, size_t count)
{
    assert(table_size(table) == count);
    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    Row found;
    for (size_t i = 0; i < count; ++i) {
        assert(i == 0U || expected[i - 1U].id < expected[i].id);
        assert(table_find(table, expected[i].id, &found) == SQLITE_OK);
        assert_row_values(&found, &expected[i]);
        Row scanned;
        assert(table_scan_next(cursor, &scanned) == SQLITE_OK);
        assert_row_values(&scanned, &expected[i]);
    }
    assert(table_scan_next(cursor, &found) == SQLITE_ROW_NOT_FOUND);
    table_scan_close(cursor);
}

#define ASSERT_ROWS(table, ...) do {                                               \
    const Row expected_rows[] = {__VA_ARGS__};                                     \
    assert_table_rows((table), expected_rows, sizeof(expected_rows) / sizeof(Row)); \
} while (0)

static Table *open_empty_table(const char *filename, const char *journal)
{
    assert(remove(filename) == 0 || errno == ENOENT);
    assert(remove(journal) == 0 || errno == ENOENT);
    Table *table = open_test_table(filename);
    assert_table_rows(table, NULL, 0U);
    return table;
}

static Table *reopen_test_table(Table *table, const char *filename)
{
    assert(table_close(table) == SQLITE_OK);
    /* Opening a missing file would silently create an empty database. */
    assert(file_exists(filename));
    return open_test_table(filename);
}

static void assert_missing_savepoint(Table *table, const char *name)
{
    assert(table_rollback_to(table, name) == SQLITE_NO_SAVEPOINT);
    assert(table_release(table, name) == SQLITE_NO_SAVEPOINT);
}

static void test_table_nested_savepoints(void)
{
    const char *filename = TEST_DB("test_table_nested");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_table_nested"));
    Row one = make_row(1);
    Row two = make_row(2);
    Row three = make_row(3);
    Row four = make_row(4);
    Row five = make_row(5);
    Row found;

    assert(table_begin(table) == SQLITE_OK);
    assert_table_rows(table, NULL, 0U);
    assert(table_insert(table, &one) == SQLITE_OK);
    ASSERT_ROWS(table, one);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, one);
    assert(table_insert(table, &two) == SQLITE_OK);
    ASSERT_ROWS(table, one, two);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    ASSERT_ROWS(table, one, two);
    assert(table_insert(table, &three) == SQLITE_OK);
    ASSERT_ROWS(table, one, two, three);
    assert(table_rollback_to(table, "B") == SQLITE_OK);
    ASSERT_ROWS(table, one, two);
    assert(table_find(table, three.id, &found) == SQLITE_ROW_NOT_FOUND);

    assert(table_insert(table, &four) == SQLITE_OK);
    ASSERT_ROWS(table, one, two, four);
    assert(table_rollback_to(table, "B") == SQLITE_OK);
    ASSERT_ROWS(table, one, two);
    assert(table_find(table, four.id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_rollback_to(table, "B") == SQLITE_OK);
    ASSERT_ROWS(table, one, two);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, one);
    assert(table_find(table, two.id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_release(table, "B") == SQLITE_NO_SAVEPOINT);
    assert(table_rollback_to(table, "B") == SQLITE_NO_SAVEPOINT);
    ASSERT_ROWS(table, one);

    assert(table_insert(table, &five) == SQLITE_OK);
    ASSERT_ROWS(table, one, five);
    assert(table_release(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, one, five);
    assert_missing_savepoint(table, "A");
    assert(table_begin(table) == SQLITE_NESTED_TRANSACTION);
    ASSERT_ROWS(table, one, five);
    assert(table_rollback(table) == SQLITE_OK);
    assert_table_rows(table, NULL, 0U);
    table = reopen_test_table(table, filename);
    assert_table_rows(table, NULL, 0U);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_table_duplicate_savepoint_names(void)
{
    const char *filename = TEST_DB("test_table_duplicates");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_table_duplicates"));
    Row original = txn_row(1, "alice");
    Row first = txn_row(original.id, "first");
    Row second = txn_row(original.id, "second");

    assert(table_begin(table) == SQLITE_OK);
    assert(table_insert(table, &original) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_update(table, &first, 1, 1) == SQLITE_OK);
    assert(table_savepoint(table, "a") == SQLITE_OK);
    assert(table_update(table, &second, 1, 1) == SQLITE_OK);
    ASSERT_ROWS(table, second);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, first);
    assert(table_release(table, "a") == SQLITE_OK);
    ASSERT_ROWS(table, first);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, original);
    assert(table_commit(table) == SQLITE_OK);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, original);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_table_release_ancestor(void)
{
    const char *filename = TEST_DB("test_release_ancestor");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_release_ancestor"));
    Row first = make_row(1);
    Row second = make_row(2);

    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_insert(table, &second) == SQLITE_OK);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    assert(table_insert(table, &first) == SQLITE_OK);
    assert(table_release(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, first, second);
    assert_missing_savepoint(table, "A");
    assert_missing_savepoint(table, "B");
    ASSERT_ROWS(table, first, second);
    assert(table_commit(table) == SQLITE_OK);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, first, second);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_table_release_preserves_older_savepoint(void)
{
    const char *filename = TEST_DB("test_release_inner");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_release_inner"));
    Row original = txn_row(1, "alice");
    Row edited = txn_row(original.id, "edited");
    Row extra = make_row(2);

    assert(table_begin(table) == SQLITE_OK);
    assert(table_insert(table, &original) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_update(table, &edited, 1, 1) == SQLITE_OK);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    assert(table_insert(table, &extra) == SQLITE_OK);
    assert(table_release(table, "B") == SQLITE_OK);
    assert_missing_savepoint(table, "B");
    ASSERT_ROWS(table, edited, extra);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, original);
    assert(table_commit(table) == SQLITE_OK);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, original);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_table_full_rollback_after_release(void)
{
    const char *filename = TEST_DB("test_full_rollback_after_release");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_full_rollback_after_release"));
    Row original = txn_row(1, "alice");
    Row edited = txn_row(original.id, "edited");
    Row extra = make_row(2);
    Row found;

    assert(table_insert(table, &original) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_update(table, &edited, 1, 1) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_insert(table, &extra) == SQLITE_OK);
    assert(table_release(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, edited, extra);
    assert(table_rollback(table) == SQLITE_OK);
    ASSERT_ROWS(table, original);
    assert(table_find(table, extra.id, &found) == SQLITE_ROW_NOT_FOUND);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, original);
    assert(table_find(table, extra.id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_table_savepoint_transaction_boundaries(void)
{
    const char *filename = TEST_DB("test_mark_boundaries");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_mark_boundaries"));
    Row first = make_row(1);
    Row second = make_row(2);

    /* Keep the same handle so reopening cannot hide stale transaction state. */
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_insert(table, &first) == SQLITE_OK);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    assert(table_insert(table, &second) == SQLITE_OK);
    assert(table_commit(table) == SQLITE_OK);
    ASSERT_ROWS(table, first, second);

    assert(table_begin(table) == SQLITE_OK);
    assert_missing_savepoint(table, "A");
    assert_missing_savepoint(table, "B");
    ASSERT_ROWS(table, first, second);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_delete(table, first.id) == SQLITE_OK);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    assert(table_delete(table, second.id) == SQLITE_OK);
    assert_table_rows(table, NULL, 0U);
    assert(table_rollback(table) == SQLITE_OK);
    ASSERT_ROWS(table, first, second);

    assert(table_begin(table) == SQLITE_OK);
    assert_missing_savepoint(table, "A");
    assert_missing_savepoint(table, "B");
    ASSERT_ROWS(table, first, second);
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_table_savepoints_are_per_database(void)
{
    const char *left_file = TEST_DB("test_table_left");
    const char *right_file = TEST_DB("test_table_right");
    Table *left = open_empty_table(left_file, TEST_JOURNAL("test_table_left"));
    Table *right = open_empty_table(right_file, TEST_JOURNAL("test_table_right"));
    Row left_row = txn_row(1, "left");
    Row right_row = txn_row(left_row.id, "right");
    Row extra = make_row(2);

    assert(table_begin(left) == SQLITE_OK);
    assert(table_begin(right) == SQLITE_OK);
    assert(table_insert(left, &left_row) == SQLITE_OK);
    assert(table_savepoint(left, "A") == SQLITE_OK);
    assert_missing_savepoint(right, "A");
    assert(table_insert(right, &right_row) == SQLITE_OK);
    assert(table_savepoint(right, "A") == SQLITE_OK);
    assert(table_insert(right, &extra) == SQLITE_OK);
    assert(table_delete(left, left_row.id) == SQLITE_OK);
    assert(table_rollback_to(left, "A") == SQLITE_OK);
    ASSERT_ROWS(left, left_row);
    ASSERT_ROWS(right, right_row, extra);
    assert(table_commit(left) == SQLITE_OK);
    assert(table_close(left) == SQLITE_OK);

    assert(table_rollback_to(right, "A") == SQLITE_OK);
    ASSERT_ROWS(right, right_row);
    assert(table_release(right, "A") == SQLITE_OK);
    assert(table_rollback(right) == SQLITE_OK);
    right = reopen_test_table(right, right_file);
    assert_table_rows(right, NULL, 0U);
    left = open_test_table(left_file);
    ASSERT_ROWS(left, left_row);
    assert(table_close(left) == SQLITE_OK);
    assert(table_close(right) == SQLITE_OK);
    assert(remove(left_file) == 0);
    assert(remove(right_file) == 0);
}

static void test_table_savepoint_errors_preserve_state(void)
{
    const char *filename = TEST_DB("test_mark_state");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_mark_state"));
    Row original = txn_row(1, "alice");
    Row edited = txn_row(original.id, "edited");
    Row extra = make_row(2);
    const char *invalid[] = {NULL, "", "1", "B!"};

    assert(table_insert(table, &original) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_NO_TRANSACTION);
    ASSERT_ROWS(table, original);
    assert(table_rollback_to(table, "A") == SQLITE_NO_TRANSACTION);
    ASSERT_ROWS(table, original);
    assert(table_release(table, "A") == SQLITE_NO_TRANSACTION);
    ASSERT_ROWS(table, original);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_update(table, &edited, 1, 1) == SQLITE_OK);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    assert(table_insert(table, &extra) == SQLITE_OK);
    ASSERT_ROWS(table, edited, extra);

    assert(table_rollback_to(table, "C") == SQLITE_NO_SAVEPOINT);
    ASSERT_ROWS(table, edited, extra);
    assert(table_release(table, "C") == SQLITE_NO_SAVEPOINT);
    ASSERT_ROWS(table, edited, extra);
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert(table_savepoint(table, invalid[i]) == SQLITE_INVALID_SAVEPOINT_NAME);
        ASSERT_ROWS(table, edited, extra);
        assert(table_rollback_to(table, invalid[i]) == SQLITE_INVALID_SAVEPOINT_NAME);
        ASSERT_ROWS(table, edited, extra);
        assert(table_release(table, invalid[i]) == SQLITE_INVALID_SAVEPOINT_NAME);
        ASSERT_ROWS(table, edited, extra);
    }
    assert(table_begin(table) == SQLITE_NESTED_TRANSACTION);
    ASSERT_ROWS(table, edited, extra);
    assert(table_rollback_to(table, "B") == SQLITE_OK);
    ASSERT_ROWS(table, edited);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, original);
    assert(table_commit(table) == SQLITE_OK);

    /* This insert must autocommit even after the rejected nested BEGIN. */
    assert(table_insert(table, &extra) == SQLITE_OK);
    assert(table_rollback(table) == SQLITE_NO_TRANSACTION);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, original, extra);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_failed_autocommit_does_not_leak_transaction(void)
{
    const char *filename = TEST_DB("test_auto_failure");
    const char *journal = TEST_JOURNAL("test_auto_failure");
    Table *table = open_empty_table(filename, journal);
    Row original = txn_row(1, "original");
    Row changed = txn_row(original.id, "changed");

    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    assert(table_insert(table, &original) == SQLITE_IO_ERROR);
    assert(!file_exists(journal));
    assert_table_rows(table, NULL, 0U);
    assert_table_savepoint_error(table, "o", SQLITE_NO_TRANSACTION);
    assert(table_insert(table, &original) == SQLITE_OK);

    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    assert(table_update_where_text(table, &changed, 1, 1, 1, original.username) ==
           SQLITE_IO_ERROR);
    assert(!file_exists(journal));
    ASSERT_ROWS(table, original);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "e") == SQLITE_OK);
    assert(table_rollback(table) == SQLITE_OK);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, original);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

#if defined(__unix__) || defined(__APPLE__) || defined(_WIN32)
static int make_test_directory(const char *path)
{
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0700);
#endif
}
#endif

static void test_relative_transaction_paths(void)
{
#if defined(__unix__) || defined(__APPLE__) || defined(_WIN32)
    /* Own both working directories. Never remove a caller's relative.db,
     * its journal, or a directory left behind by an earlier run. */
    const char *filename = "relative.db";
    const char *journal = "relative.db" PAGER_JOURNAL_SUFFIX;
#ifdef _WIN32
    char *start = _getcwd(NULL, 0);
    assert(start != NULL && _chdir(TEST_DB_DIR) == 0);
#else
    char *start = getcwd(NULL, 0);
    assert(start != NULL && chdir(TEST_DB_DIR) == 0);
#endif
    char scratch[sizeof("test-relative-") + sizeof(unsigned) * CHAR_BIT];
    for (unsigned attempt = 0U;; ++attempt) {
        int n = snprintf(scratch, sizeof(scratch), "test-relative-%u", attempt);
        assert(n > 0 && (size_t)n < sizeof(scratch));
        if (make_test_directory(scratch) == 0) {
            break;
        }
        assert(errno == EEXIST && attempt < UINT_MAX);
    }
#ifdef _WIN32
    assert(_chdir(scratch) == 0);
#else
    assert(chdir(scratch) == 0);
#endif
    assert(make_test_directory("other") == 0);
    Table *table = open_empty_table(filename, journal);
    Row row = make_row(1);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_insert(table, &row) == SQLITE_OK);
    assert(table_release(table, "A") == SQLITE_OK);
#ifdef _WIN32
    assert(_chdir("other") == 0);
#else
    assert(chdir("other") == 0);
#endif
    FILE *sentinel = fopen(journal, "wb");
    assert(sentinel != NULL && fputs("unrelated", sentinel) >= 0 && fclose(sentinel) == 0);
    assert(table_commit(table) == SQLITE_OK);
    assert(file_size_of(journal) == (long)strlen("unrelated"));

    /* A new BEGIN and a failed commit must still use the original pair. */
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    assert(table_delete(table, row.id) == SQLITE_OK);
    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    assert(table_commit(table) == SQLITE_IO_ERROR);
    assert(table_rollback(table) == SQLITE_OK);
    ASSERT_ROWS(table, row);
    assert(table_close(table) == SQLITE_OK);
    assert(file_size_of(journal) == (long)strlen("unrelated"));
    assert(remove(journal) == 0);
#ifdef _WIN32
    assert(_chdir("..") == 0 && _rmdir("other") == 0);
#else
    assert(chdir("..") == 0 && rmdir("other") == 0);
#endif
    assert(!file_exists(journal));
    table = open_test_table(filename);
    ASSERT_ROWS(table, row);
    assert(table_close(table) == SQLITE_OK && remove(filename) == 0);
#ifdef _WIN32
    assert(_chdir("..") == 0 && _rmdir(scratch) == 0);
    assert(_chdir(start) == 0);
#else
    assert(chdir("..") == 0 && rmdir(scratch) == 0);
    assert(chdir(start) == 0);
#endif
    free(start);
#endif
}

static void test_metadata_reload_failure_preserves_delete_target(void)
{
    const char *filename = TEST_DB("test_reload_meta");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_reload_meta"));
    Row row = make_row(1);
    assert(table_insert(table, &row) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "b") == SQLITE_OK);
    assert(table_delete(table, row.id) == SQLITE_OK);
    assert(table_rollback_to(table, "b") == SQLITE_OK);
    /* Reload the leaf only. The next read is the evicted metadata page. */
    ASSERT_ROWS(table, row);
    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_READ);
    assert(table_delete(table, row.id) == SQLITE_IO_ERROR);
    ASSERT_ROWS(table, row);
    assert(table_commit(table) == SQLITE_OK);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, row);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_commit_retry(PagerTestFault fault)
{
    const char *filename = TEST_DB("test_commit_retry");
    const char *journal = TEST_JOURNAL("test_commit_retry");
    Table *table = open_empty_table(filename, journal);
    Row row = make_row(1);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "a") == SQLITE_OK);
    assert(table_insert(table, &row) == SQLITE_OK);

    pager_test_fail_next(fault);
    assert(table_commit(table) == SQLITE_IO_ERROR);
    assert(file_exists(journal));
    assert(table_begin(table) == SQLITE_NESTED_TRANSACTION);
    assert_table_savepoint_error(table, "a", SQLITE_IO_ERROR);
    assert(table_delete(table, row.id) == SQLITE_IO_ERROR);
    ASSERT_ROWS(table, row);

    assert(table_commit(table) == SQLITE_OK);
    assert(!file_exists(journal));
    assert(table_commit(table) == SQLITE_NO_TRANSACTION);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, row);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_incomplete_journal_entry_requires_rollback(void)
{
    const char *filename = TEST_DB("test_journal_image");
    const char *journal = TEST_JOURNAL("test_journal_image");
    Table *table = open_empty_table(filename, journal);
    Row original = txn_row(1, "original");
    Row edited = txn_row(original.id, "edit");
    assert(table_insert(table, &original) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_IMAGE);
    assert(table_update(table, &edited, 1, 1) == SQLITE_IO_ERROR);
    ASSERT_ROWS(table, original);

    /* A savepoint cannot repair the incomplete entry in the outer journal. */
    assert(table_rollback_to(table, "A") == SQLITE_IO_ERROR);
    assert(table_release(table, "A") == SQLITE_IO_ERROR);
    assert(table_savepoint(table, "B") == SQLITE_IO_ERROR);
    assert(table_update(table, &edited, 1, 1) == SQLITE_IO_ERROR);
    assert(table_update_where_text(table, &edited, 1, 1, 1, "missing") == SQLITE_IO_ERROR);
    assert(table_delete_where_text(table, 1, "missing") == SQLITE_IO_ERROR);
    assert(table_commit(table) == SQLITE_IO_ERROR);
    assert(file_exists(journal));
    assert(table_rollback(table) == SQLITE_OK);
    assert(!file_exists(journal));
    assert(table_begin(table) == SQLITE_OK);
    assert(table_update_where_text(table, &edited, 1, 1, 1, "missing") == SQLITE_OK);
    assert(table_delete_where_text(table, 1, "missing") == SQLITE_OK);
    assert(table_commit(table) == SQLITE_OK);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, original);
    assert(table_update(table, &edited, 1, 1) == SQLITE_OK);
    table = reopen_test_table(table, filename);
    ASSERT_ROWS(table, edited);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_table_savepoint_retry_then_close(void)
{
    const char *filename = TEST_DB("test_mark_retry");
    const char *journal = TEST_JOURNAL("test_mark_retry");
    Table *table = open_empty_table(filename, journal);
    Row original = txn_row(1, "original");
    Row draft = txn_row(original.id, "draft");
    Row edited = txn_row(original.id, "edited");
    assert(table_insert(table, &original) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_update(table, &draft, 1, 1) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_update(table, &edited, 1, 1) == SQLITE_OK);

    pager_test_fail_next(PAGER_TEST_FAULT_SNAPSHOT_ALLOC);
    assert(table_savepoint(table, "B") == SQLITE_IO_ERROR);
    ASSERT_ROWS(table, edited);
    assert_missing_savepoint(table, "B");
    ASSERT_ROWS(table, edited);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    ASSERT_ROWS(table, draft);

    /* Keep both frames live at close. Only the pre-BEGIN version may survive. */
    assert(table_update(table, &edited, 1, 1) == SQLITE_OK);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    assert(table_delete(table, original.id) == SQLITE_OK);
    assert(table_rollback_to(table, "B") == SQLITE_OK);
    ASSERT_ROWS(table, edited);
    assert(file_exists(journal));
    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));
    table = open_test_table(filename);
    ASSERT_ROWS(table, original);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

#undef ASSERT_ROWS

static void test_transaction_rollback_after_growth(void)
{
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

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
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL);

    const int rows = 100;
    for (int id = 1; id <= rows; ++id) {
        Row row = txn_row(id, "user");
        snprintf(row.username, sizeof(row.username), "user%d", id);
        snprintf(row.email, sizeof(row.email), "user%d@example.com", id);
        assert(table_insert(table, &row) == SQLITE_OK);
    }
    assert(table_close(table) == SQLITE_OK);
    uint32_t original_head, original_count;
    read_freelist(filename, &original_head, &original_count);
    assert(original_head == 0U && original_count == 0U);

    table = table_open(filename, &result);
    assert(table != NULL);
    assert(table_begin(table) == SQLITE_OK);
    for (int id = 1; id <= rows / 2; ++id) {
        assert(table_delete(table, id) == SQLITE_OK);
    }
    assert(table_rollback(table) == SQLITE_OK);
    assert(table_size(table) == (size_t)rows);
    assert_ids_in_order(table, rows);
    assert(table_close(table) == SQLITE_OK);
    uint32_t head, count;
    read_freelist(filename, &head, &count);
    assert(head == original_head && count == original_count);
    remove(filename);
}

static void test_close_after_journal_removal_failure(void)
{
    const char *filename = TEST_DB("test_commit_cleanup");
    const char *journal = TEST_JOURNAL("test_commit_cleanup");
    remove(filename);
    remove(journal);
    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    Row original = make_row(1);
    Row pending = make_row(2);
    assert(table_insert(table, &original) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_insert(table, &pending) == SQLITE_OK);
    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    assert(table_commit(table) == SQLITE_IO_ERROR);
    assert(file_exists(journal));
    assert(table_close(table) == SQLITE_OK);
    assert(!file_exists(journal));

    table = table_open(filename, &result);
    assert(table != NULL && table_size(table) == 1U);
    Row found;
    assert(table_find(table, original.id, &found) == SQLITE_OK);
    assert(strcmp(found.email, original.email) == 0);
    assert(table_find(table, pending.id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_close(table) == SQLITE_OK);
    remove(filename);
}

static void test_close_with_open_transaction_rolls_back(void)
{
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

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
    assert(fclose(file) == 0);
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
    const char *filename = TEST_DB("test_database");
    const char *journal = TEST_JOURNAL("test_database");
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
    const char *filename = TEST_DB("test_database");
    const char *journal = TEST_JOURNAL("test_database");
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
    const char *filename = TEST_DB("test_database");
    const char *journal = TEST_JOURNAL("test_database");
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
    /* Replaying this invalid image must be observably different from discarding it. */
    memset(saved, 0, sizeof(saved));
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
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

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
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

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
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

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

static void read_file_image(const char *filename, unsigned char *bytes, size_t length)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);
    assert(fread(bytes, 1U, length, file) == length);
    assert(fgetc(file) == EOF);
    assert(!ferror(file));
    assert(fclose(file) == 0);
}

static void assert_file_prefix(const char *filename, const unsigned char *expected,
                               size_t length)
{
    FILE *file = fopen(filename, "rb");
    assert(file != NULL);
    for (size_t i = 0; i < length; ++i) {
        assert(fgetc(file) == expected[i]);
    }
    assert(fclose(file) == 0);
}

static void test_table_release_durability(void)
{
    const char *filename = TEST_DB("test_release_durability");
    const char *journal = TEST_JOURNAL("test_release_durability");
    const enum { ROLLBACK, CLOSE_RELEASED, CLOSE_WITH_MARKS, COMMIT } endings[] = {
        ROLLBACK, CLOSE_RELEASED, CLOSE_WITH_MARKS, COMMIT
    };
    Row original = txn_row(1, "base");
    Row edited = txn_row(original.id, "edited");
    Row inserted = txn_row(2, "inserted");
    Row discarded = txn_row(inserted.id, "discarded");
    const Row pending[] = {edited, inserted};
    const size_t count = sizeof(pending) / sizeof(pending[0]);

    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); ++i) {
        Table *table = open_empty_table(filename, journal);
        assert(table_insert(table, &original) == SQLITE_OK);
        size_t length = (size_t)file_size_of(filename);
        unsigned char *baseline = malloc(length);
        assert(baseline != NULL);
        read_file_image(filename, baseline, length);

        assert(table_begin(table) == SQLITE_OK);
        /* Before the first write the journal consists only of its header. */
        size_t header_length = (size_t)file_size_of(journal);
        unsigned char *header = malloc(header_length);
        assert(header != NULL);
        read_file_image(journal, header, header_length);

        assert(table_savepoint(table, "A") == SQLITE_OK);
        assert(table_update(table, &edited, 1, 1) == SQLITE_OK);
        assert(table_insert(table, &inserted) == SQLITE_OK);
        assert(table_savepoint(table, "B") == SQLITE_OK);
        assert(table_update(table, &discarded, 1, 1) == SQLITE_OK);
        Row found;
        assert(table_find(table, discarded.id, &found) == SQLITE_OK);
        assert_row_values(&found, &discarded);
        assert(table_rollback_to(table, "B") == SQLITE_OK);
        if (endings[i] != CLOSE_WITH_MARKS) {
            assert(table_release(table, "A") == SQLITE_OK);
            assert_missing_savepoint(table, "A");
            assert_missing_savepoint(table, "B");
        }
        assert_table_rows(table, pending, count);
        assert(table_flush(table) == SQLITE_OK);
        assert((size_t)file_size_of(filename) == length);
        assert_file_prefix(filename, baseline, length);
        assert_file_prefix(journal, header, header_length);
        assert_table_rows(table, pending, count);
        free(header);
        free(baseline);

        if (endings[i] == COMMIT) {
            /* A fresh mark must still work after the deferred flush. */
            assert(table_savepoint(table, "C") == SQLITE_OK);
            assert(table_commit(table) == SQLITE_OK);
            assert(!file_exists(journal));
            assert(table_begin(table) == SQLITE_OK);
            assert_missing_savepoint(table, "A");
            assert_missing_savepoint(table, "B");
            assert_missing_savepoint(table, "C");
            assert(table_rollback(table) == SQLITE_OK);
        } else if (endings[i] == ROLLBACK) {
            assert(table_rollback(table) == SQLITE_OK);
            assert(!file_exists(journal));
        }
        assert(table_close(table) == SQLITE_OK);
        /* Check before open, which would otherwise recover a leftover journal. */
        assert(!file_exists(journal));
        table = open_test_table(filename);
        if (endings[i] == COMMIT) {
            assert_table_rows(table, pending, count);
        } else {
            assert_table_rows(table, &original, 1U);
            assert(table_find(table, inserted.id, &found) == SQLITE_ROW_NOT_FOUND);
        }
        assert(table_close(table) == SQLITE_OK);
        assert(remove(filename) == 0);
    }
}

static void test_pager_faults_reach_table_api(void)
{
    const char *filename = TEST_DB("test_database_faults");
    const char *journal = TEST_JOURNAL("test_database_faults");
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
    read_file_image(filename, before, sizeof(before));

    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_READ);
    assert(table_insert(table, &second) == SQLITE_IO_ERROR);
    assert(table_size(table) == 1U);
    assert(!file_exists(journal));
    read_file_image(filename, after, sizeof(after));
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

    read_file_image(filename, after, sizeof(after));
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

static void test_tree_open_faults_are_retryable(void)
{
    const char *filename = TEST_DB("test_open_faults");
    remove(filename);
    remove(TEST_JOURNAL("test_open_faults"));
    PagerResult pr;
    BTreeResult br;
    Pager *pager = pager_open(filename, &pr);
    assert(pager != NULL && pager_get_page(pager, 0U, &pr) != NULL);
    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_ALLOC);
    assert(btree_open(pager, &br) == NULL && br == BTREE_IO_ERROR);
    assert(pager_close(pager) == PAGER_OK);
    FILE *empty = fopen(filename, "rb");
    assert(empty != NULL && fgetc(empty) == EOF && feof(empty));
    assert(fclose(empty) == 0);

    Table *table = open_test_table(filename);
    Row row = make_row(1);
    assert(table_insert(table, &row) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);
    pager = pager_open(filename, &pr);
    assert(pager != NULL && pager_get_page(pager, 0U, &pr) != NULL);
    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_READ);
    assert(btree_open(pager, &br) == NULL && br == BTREE_IO_ERROR);
    assert(pager_close(pager) == PAGER_OK);
    table = open_test_table(filename);
    assert_table_rows(table, &row, 1U);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_update_single_descent_semantics(void)
{
    const char *filename = TEST_DB("test_database");
    remove(filename);
    remove(TEST_JOURNAL("test_database"));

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
    remove(TEST_JOURNAL("test_database"));
}

static size_t count_bitmap_bits(const unsigned char *bitmap, size_t num_pages)
{
    size_t count = 0U;
    for (size_t p = 0U; p < num_pages; ++p) {
        if (((unsigned)bitmap[p / CHAR_BIT] >> (p % CHAR_BIT)) & 1U) {
            ++count;
        }
    }
    return count;
}

static BTree *open_test_tree(const char *filename, Pager **pager)
{
    PagerResult pager_result;
    *pager = pager_open(filename, &pager_result);
    assert(*pager != NULL && pager_result == PAGER_OK);
    BTreeResult result;
    BTree *tree = btree_open(*pager, &result);
    assert(tree != NULL && result == BTREE_OK);
    return tree;
}

static void close_test_tree(BTree *tree, Pager *pager)
{
    assert(btree_close(tree) == BTREE_OK);
    assert(pager_close(pager) == PAGER_OK);
}

static void assert_tree_row(BTree *tree, const Row *expected)
{
    Row found;
    assert(btree_find(tree, expected->id, &found) == BTREE_OK);
    assert(found.id == expected->id);
    assert(strcmp(found.username, expected->username) == 0);
    assert(strcmp(found.email, expected->email) == 0);
}

static void test_btree_nested_savepoints(void)
{
    const char *filename = TEST_DB("test_nested_marks");
    remove(filename);
    remove(TEST_JOURNAL("test_nested_marks"));
    Pager *pager;
    BTree *tree = open_test_tree(filename, &pager);
    Row original = txn_row(1, "alice");
    Row first = txn_row(original.id, "first");
    Row second = txn_row(original.id, "second");
    Row extra = make_row(2);
    Row found;

    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_insert(tree, &original) == BTREE_OK);
    char name[] = "D";
    assert(btree_savepoint(tree, name) == BTREE_OK);
    name[0] = 'X';
    assert(btree_update(tree, &first, 1, 1) == BTREE_OK);
    assert(btree_savepoint(tree, "D") == BTREE_OK);
    assert(btree_update(tree, &second, 1, 1) == BTREE_OK);
    assert(btree_savepoint(tree, "y") == BTREE_OK);
    assert(btree_insert(tree, &extra) == BTREE_OK);
    assert(btree_rollback_to(tree, "d") == BTREE_OK);
    assert(btree_size(tree) == 1U);
    assert_tree_row(tree, &first);
    assert(btree_find(tree, extra.id, &found) == BTREE_ROW_NOT_FOUND);
    assert(btree_release(tree, "y") == BTREE_NO_SAVEPOINT);
    assert(btree_update(tree, &second, 1, 1) == BTREE_OK);
    assert(btree_rollback_to(tree, "D") == BTREE_OK);
    assert_tree_row(tree, &first);
    assert(btree_release(tree, "d") == BTREE_OK);
    assert(btree_rollback_to(tree, "d") == BTREE_OK);
    assert_tree_row(tree, &original);

    /* The live count is ahead of page zero. Commit must synchronize it. */
    assert(btree_savepoint(tree, "t") == BTREE_OK);
    assert(btree_commit(tree) == BTREE_OK);
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_rollback_to(tree, "D") == BTREE_NO_SAVEPOINT);
    assert(btree_release(tree, "t") == BTREE_NO_SAVEPOINT);
    assert(btree_rollback(tree) == BTREE_OK);
    close_test_tree(tree, pager);
    tree = open_test_tree(filename, &pager);
    assert(btree_size(tree) == 1U);
    assert_tree_row(tree, &original);
    close_test_tree(tree, pager);
    remove(filename);
}

static void test_btree_release_and_full_rollback(void)
{
    const char *filename = TEST_DB("test_release");
    const char *journal = TEST_JOURNAL("test_release");
    remove(filename);
    remove(journal);
    Pager *pager;
    BTree *tree = open_test_tree(filename, &pager);
    Row original = txn_row(1, "original");
    Row edited = txn_row(original.id, "edited");
    Row extra = make_row(2);
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_insert(tree, &original) == BTREE_OK);
    assert(btree_commit(tree) == BTREE_OK);

    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_update(tree, &edited, 1, 1) == BTREE_OK);
    assert(btree_savepoint(tree, "p") == BTREE_OK);
    assert(btree_insert(tree, &extra) == BTREE_OK);
    assert(btree_savepoint(tree, "c") == BTREE_OK);
    size_t dirty = count_bitmap_bits(pager->dirty_pages, pager->num_pages);
    size_t entries = pager->journal_entries;
    long position = ftell(pager->journal_file);
    assert(dirty > 0U && entries > 0U && position >= 0);
    assert(btree_release(tree, "p") == BTREE_OK);
    assert(btree_rollback_to(tree, "c") == BTREE_NO_SAVEPOINT);
    assert(btree_release(tree, "p") == BTREE_NO_SAVEPOINT);
    assert(btree_flush(tree) == BTREE_OK);
    assert(btree_in_transaction(tree) && pager_in_transaction(pager));
    assert(btree_begin(tree) == BTREE_NESTED_TRANSACTION);
    assert(pager->journal_state == PAGER_JOURNAL_OPEN && file_exists(journal));
    assert(pager->journal_entries == entries && ftell(pager->journal_file) == position);
    assert(count_bitmap_bits(pager->dirty_pages, pager->num_pages) == dirty);
    assert_tree_row(tree, &edited);
    assert_tree_row(tree, &extra);
    assert(btree_rollback(tree) == BTREE_OK);
    assert(!file_exists(journal));
    assert(btree_size(tree) == 1U);
    assert_tree_row(tree, &original);

    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_savepoint(tree, "s") == BTREE_OK);
    assert(btree_rollback(tree) == BTREE_OK);
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_release(tree, "s") == BTREE_NO_SAVEPOINT);
    assert(btree_savepoint(tree, "a") == BTREE_OK);
    assert(btree_delete(tree, original.id) == BTREE_OK);
    assert(btree_savepoint(tree, "e") == BTREE_OK);
    close_test_tree(tree, pager);
    assert(!file_exists(journal));
    tree = open_test_tree(filename, &pager);
    assert(btree_size(tree) == 1U);
    assert_tree_row(tree, &original);
    close_test_tree(tree, pager);
    remove(filename);
}

static void assert_savepoint_error(BTree *tree, const char *name, BTreeResult error)
{
    assert(btree_savepoint(tree, name) == error);
    assert(btree_rollback_to(tree, name) == error);
    assert(btree_release(tree, name) == error);
}

static void test_btree_savepoint_names_and_errors(void)
{
    const char *filename = TEST_DB("test_mark_errors");
    remove(filename);
    remove(TEST_JOURNAL("test_mark_errors"));
    Pager *pager;
    BTree *tree = open_test_tree(filename, &pager);
    assert_savepoint_error(NULL, NULL, BTREE_INVALID_ARGUMENT);
    assert_savepoint_error(tree, NULL, BTREE_NO_TRANSACTION);
    assert_savepoint_error(tree, "v", BTREE_NO_TRANSACTION);
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_savepoint(tree, "_") == BTREE_OK);
    Row first = make_row(1);
    Row second = make_row(2);
    assert(btree_insert(tree, &first) == BTREE_OK);
    char longest[SQLITE_SAVEPOINT_NAME_MAX + 1U];
    memset(longest, 'Z', sizeof(longest) - 1U);
    longest[sizeof(longest) - 1U] = '\0';
    assert(btree_savepoint(tree, longest) == BTREE_OK);
    assert(btree_insert(tree, &second) == BTREE_OK);
    char over_limit[SQLITE_SAVEPOINT_NAME_MAX + 2U];
    memset(over_limit, 'Z', sizeof(over_limit) - 1U);
    over_limit[sizeof(over_limit) - 1U] = '\0';
    const char *invalid[] = {NULL, "", "0abc", "a-b", "a b", "abc\n", "\xC3\xA9", over_limit};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert_savepoint_error(tree, invalid[i], BTREE_INVALID_SAVEPOINT_NAME);
    }
    assert(btree_release(tree, "m") == BTREE_NO_SAVEPOINT);
    assert(btree_rollback_to(tree, "m") == BTREE_NO_SAVEPOINT);
    assert(btree_begin(tree) == BTREE_NESTED_TRANSACTION);
    pager_test_fail_next(PAGER_TEST_FAULT_SNAPSHOT_ALLOC);
    assert(btree_savepoint(tree, "n") == BTREE_IO_ERROR);
    assert(btree_release(tree, "n") == BTREE_NO_SAVEPOINT);
    assert(btree_size(tree) == 2U);
    assert_tree_row(tree, &first);
    assert_tree_row(tree, &second);
    assert(btree_savepoint(tree, "n") == BTREE_OK);

    /* A rejected pager restore must leave even the younger marks intact. */
    size_t capacity = pager->pages_capacity;
    pager->pages_capacity = pager->num_pages - 1U;
    assert(btree_rollback_to(tree, "_") == BTREE_IO_ERROR);
    pager->pages_capacity = capacity;
    assert(btree_size(tree) == 2U);
    assert_tree_row(tree, &second);
    assert(btree_release(tree, "n") == BTREE_OK);
    assert(btree_rollback_to(tree, longest) == BTREE_OK);
    assert(btree_size(tree) == 1U);
    assert_tree_row(tree, &first);
    assert(btree_rollback_to(tree, "_") == BTREE_OK);
    assert(btree_size(tree) == 0U);
    close_test_tree(tree, pager);
    remove(filename);
}

static void test_btree_savepoints_after_commit_failure(void)
{
    const char *filename = TEST_DB("test_mark_finalization");
    remove(filename);
    remove(TEST_JOURNAL("test_mark_finalization"));
    Pager *pager;
    BTree *tree = open_test_tree(filename, &pager);
    Row row = make_row(1);
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_savepoint(tree, "b") == BTREE_OK);
    assert(btree_insert(tree, &row) == BTREE_OK);
    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    assert(btree_commit(tree) == BTREE_IO_ERROR);
    assert(btree_in_transaction(tree));
    assert_savepoint_error(tree, "b", BTREE_IO_ERROR);
    assert_savepoint_error(tree, "a", BTREE_IO_ERROR);
    assert_tree_row(tree, &row);
    assert(btree_rollback(tree) == BTREE_OK);
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_size(tree) == 0U);
    assert(btree_release(tree, "b") == BTREE_NO_SAVEPOINT);
    assert(btree_savepoint(tree, "a") == BTREE_OK);
    assert(btree_insert(tree, &row) == BTREE_OK);
    assert(btree_rollback_to(tree, "a") == BTREE_OK);
    assert(btree_size(tree) == 0U);
    assert(btree_release(tree, "a") == BTREE_OK);
    /* The stream can still be open once finalization has started. */
    assert(btree_savepoint(tree, "f") == BTREE_OK);
    assert(pager_txn_finalize_journal(pager) == PAGER_OK);
    assert_savepoint_error(tree, "f", BTREE_IO_ERROR);
    assert(btree_rollback(tree) == BTREE_OK);
    close_test_tree(tree, pager);
    remove(filename);
}

static void test_btree_savepoints_are_per_tree(void)
{
    const char *left_path = TEST_DB("test_marks_left");
    const char *right_path = TEST_DB("test_marks_right");
    remove(left_path);
    remove(right_path);
    remove(TEST_JOURNAL("test_marks_left"));
    remove(TEST_JOURNAL("test_marks_right"));
    Pager *left_pager, *right_pager;
    BTree *left = open_test_tree(left_path, &left_pager);
    BTree *right = open_test_tree(right_path, &right_pager);
    Row row = make_row(1);

    assert(btree_begin(left) == BTREE_OK);
    assert(btree_begin(right) == BTREE_OK);
    assert(btree_savepoint(left, "s") == BTREE_OK);
    assert(btree_rollback_to(right, "s") == BTREE_NO_SAVEPOINT);
    assert(btree_insert(left, &row) == BTREE_OK);
    assert(btree_insert(right, &row) == BTREE_OK);
    assert(btree_savepoint(right, "s") == BTREE_OK);
    assert(btree_delete(right, row.id) == BTREE_OK);
    assert(btree_rollback_to(left, "s") == BTREE_OK);
    assert(btree_size(left) == 0U);
    close_test_tree(left, left_pager);
    assert(btree_rollback_to(right, "s") == BTREE_OK);
    assert_tree_row(right, &row);
    assert(btree_release(right, "s") == BTREE_OK);
    assert(btree_commit(right) == BTREE_OK);
    close_test_tree(right, right_pager);
    right = open_test_tree(right_path, &right_pager);
    assert_tree_row(right, &row);
    close_test_tree(right, right_pager);
    remove(left_path);
    remove(right_path);
}

static void test_btree_savepoint_close_preserves_prior_insert(void)
{
    const char *filename = TEST_DB("test_mark_prior_insert");
    remove(filename);
    remove(TEST_JOURNAL("test_mark_prior_insert"));
    Pager *pager;
    BTree *tree = open_test_tree(filename, &pager);
    Row prior = make_row(1);
    Row pending = make_row(2);
    /* A direct B-tree insert can leave the metadata page behind the live count. */
    assert(btree_insert(tree, &prior) == BTREE_OK);
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_savepoint(tree, "s") == BTREE_OK);
    assert(btree_insert(tree, &pending) == BTREE_OK);
    assert(btree_rollback_to(tree, "s") == BTREE_OK);
    assert(btree_size(tree) == 1U);
    close_test_tree(tree, pager);

    tree = open_test_tree(filename, &pager);
    assert(btree_size(tree) == 1U);
    assert_tree_row(tree, &prior);
    Row found;
    assert(btree_find(tree, pending.id, &found) == BTREE_ROW_NOT_FOUND);
    close_test_tree(tree, pager);
    remove(filename);
}

/* A root split keeps the root page and allocates a pair of leaf children.
 * With even leaf capacity, the first deletion can redistribute instead of
 * merging. Go one row below the minimum population of two leaves. */
enum {
    ROOT_ONLY_PAGES = 2, /* metadata and root */
    ROOT_CHILDREN = 2,
    FIRST_SPLIT_ROWS = BTREE_LEAF_MAX_CELLS + 1U,
    MERGED_ROWS = ROOT_CHILDREN * BTREE_LEAF_MIN_CELLS - 1U
};

typedef enum {
    SINGLE_LEAF,
    APPEND_SPLIT,
    INTERIOR_SPLIT,
    ABSORBED_CHILDREN
} RootShape;

/* The last two node header words hold the count and sibling/right child. */
static void assert_leaf_pair(const char *filename, size_t left_count, size_t right_count)
{
    const size_t pages = ROOT_ONLY_PAGES + ROOT_CHILDREN;
    const size_t link_offset = BTREE_NODE_HEADER_SIZE - sizeof(uint32_t);
    const size_t count_offset = link_offset - sizeof(uint32_t);
    unsigned char page[PAGE_SIZE];
    read_page_image(filename, 0U, page);
    uint32_t root = probe_u32(page, META_ROOT_OFFSET);
    assert(root > 0U && root < pages);
    read_page_image(filename, root, page);
    assert(probe_u32(page, count_offset) == ROOT_CHILDREN - 1U);
    uint32_t left = probe_u32(page, BTREE_NODE_HEADER_SIZE);
    uint32_t right = probe_u32(page, link_offset);
    assert(left > 0U && left < pages && right > 0U && right < pages);
    assert(left != root && right != root && left != right);

    read_page_image(filename, left, page);
    assert(probe_u32(page, count_offset) == left_count);
    assert(probe_u32(page, link_offset) == right);
    read_page_image(filename, right, page);
    assert(probe_u32(page, count_offset) == right_count);
    assert(probe_u32(page, link_offset) == 0U);
}

static Table *check_tree_on_reopen(Table *table, const char *filename,
                                   const Row *rows, size_t count, RootShape shape)
{
    assert_table_rows(table, rows, count);
    assert(table_close(table) == SQLITE_OK);

    size_t pages = ROOT_ONLY_PAGES;
    if (shape != SINGLE_LEAF) {
        pages += ROOT_CHILDREN;
    }
    assert((size_t)file_size_of(filename) == pages * PAGE_SIZE);
    uint32_t head, free_pages;
    read_freelist(filename, &head, &free_pages);
    if (shape == ABSORBED_CHILDREN) {
        assert(free_pages == ROOT_CHILDREN && head != 0U && head < pages);
    } else {
        assert(free_pages == 0U && head == 0U);
    }
    if (shape == APPEND_SPLIT || shape == INTERIOR_SPLIT) {
        size_t left = shape == APPEND_SPLIT ? BTREE_LEAF_MAX_CELLS : BTREE_LEAF_MIN_CELLS;
        assert(count > left);
        assert_leaf_pair(filename, left, count - left);
    }

    table = open_test_table(filename);
    assert_table_rows(table, rows, count);
    return table;
}

/* Prepare the overflow key as well, leaving its insertion to the caller. */
static void fill_root_leaf(Table *table, Row rows[static FIRST_SPLIT_ROWS])
{
    for (size_t i = 0; i < BTREE_LEAF_MAX_CELLS; ++i) {
        rows[i] = make_row((int)i + 1);
        assert(table_insert(table, &rows[i]) == SQLITE_OK);
    }
    rows[BTREE_LEAF_MAX_CELLS] = make_row(FIRST_SPLIT_ROWS);
}

static void delete_to_collapse(Table *table, const Row *rows)
{
    for (size_t i = FIRST_SPLIT_ROWS; i > MERGED_ROWS; --i) {
        assert(table_delete(table, rows[i - 1U].id) == SQLITE_OK);
    }
    assert_table_rows(table, rows, MERGED_ROWS);
}

/* Leave a gap where the deleted rows used to be so stale keys are visible. */
static void insert_replacements(Table *table, Row *rows)
{
    for (size_t i = MERGED_ROWS; i < FIRST_SPLIT_ROWS; ++i) {
        rows[i] = make_row(FIRST_SPLIT_ROWS + 1 + (int)(i - MERGED_ROWS));
        assert(table_insert(table, &rows[i]) == SQLITE_OK);
    }
    assert_table_rows(table, rows, FIRST_SPLIT_ROWS);
}

static void test_append_split_and_reuse_control(void)
{
    const char *filename = TEST_DB("test_append_control");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_append_control"));
    Row rows[FIRST_SPLIT_ROWS];
    fill_root_leaf(table, rows);
    table = check_tree_on_reopen(table, filename, rows, BTREE_LEAF_MAX_CELLS, SINGLE_LEAF);

    assert(table_insert(table, &rows[BTREE_LEAF_MAX_CELLS]) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    delete_to_collapse(table, rows);
    table = check_tree_on_reopen(table, filename, rows, MERGED_ROWS, ABSORBED_CHILDREN);
    insert_replacements(table, rows);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_interior_split_and_collapse_control(void)
{
    const char *filename = TEST_DB("test_interior_control");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_interior_control"));
    Row rows[FIRST_SPLIT_ROWS];
    /* Insert the penultimate key last to force a balanced split. */
    const size_t gap = BTREE_LEAF_MAX_CELLS - 1U;
    for (size_t i = 0; i < FIRST_SPLIT_ROWS; ++i) {
        rows[i] = make_row((int)i + 1);
        if (i != gap) {
            assert(table_insert(table, &rows[i]) == SQLITE_OK);
        }
    }
    assert(table_insert(table, &rows[gap]) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, INTERIOR_SPLIT);

    const size_t removed = FIRST_SPLIT_ROWS - MERGED_ROWS;
    for (size_t i = 0; i < removed; ++i) {
        assert(table_delete(table, rows[i].id) == SQLITE_OK);
    }
    table = check_tree_on_reopen(table, filename, rows + removed, MERGED_ROWS,
                                 ABSORBED_CHILDREN);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_stale_cursor_cannot_recreate_discarded_leaf(void)
{
    const char *filename = TEST_DB("test_cursor_rollback");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_cursor_rollback"));
    Row rows[FIRST_SPLIT_ROWS];
    fill_root_leaf(table, rows);
    for (int full = 0; full <= 1; ++full) {
        assert(table_begin(table) == SQLITE_OK);
        assert(table_savepoint(table, "s") == SQLITE_OK);
        assert(table_insert(table, &rows[BTREE_LEAF_MAX_CELLS]) == SQLITE_OK);
        TableCursor *cursor = table_scan_begin(table);
        Row row;
        assert(cursor != NULL && table_scan_next(cursor, &row) == SQLITE_OK);
        assert_row_values(&row, &rows[0]);
        assert((full ? table_rollback(table) : table_rollback_to(table, "s")) ==
               SQLITE_OK);
        /* Even a caller that kept a stale cursor must not grow the database. */
        assert(table_scan_next(cursor, &row) == SQLITE_IO_ERROR);
        table_scan_close(cursor);
        if (!full) {
            assert(table_commit(table) == SQLITE_OK);
        }
        table = check_tree_on_reopen(table, filename, rows, BTREE_LEAF_MAX_CELLS,
                                     SINGLE_LEAF);
    }
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_failed_leaf_repair_requires_restore(void)
{
    const char *filename = TEST_DB("test_repair_failure");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_repair_failure"));
    Row rows[FIRST_SPLIT_ROWS];
    fill_root_leaf(table, rows);
    Row *last = &rows[BTREE_LEAF_MAX_CELLS];
    assert(table_insert(table, last) == SQLITE_OK);
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "b") == SQLITE_OK);
    Row edited = txn_row(rows[0].id, "edited");
    assert(table_update(table, &edited, 1, 0) == SQLITE_OK);
    assert(table_rollback_to(table, "b") == SQLITE_OK);
    /* The left sibling was evicted. Its read fails during underflow repair. */
    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_READ);
    assert(table_delete(table, last->id) == SQLITE_IO_ERROR);
    assert(table_savepoint(table, "p") == SQLITE_IO_ERROR);
    assert(table_release(table, "b") == SQLITE_IO_ERROR);
    assert(table_insert(table, last) == SQLITE_IO_ERROR);
    assert(table_commit(table) == SQLITE_IO_ERROR);
    assert(table_rollback_to(table, "b") == SQLITE_OK);
    assert_table_rows(table, rows, FIRST_SPLIT_ROWS);
    assert(table_commit(table) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_failed_split_allocation_preserves_pending_work(void)
{
    const char *filename = TEST_DB("test_split_allocation");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_split_allocation"));
    Row rows[FIRST_SPLIT_ROWS];
    assert(table_begin(table) == SQLITE_OK);
    fill_root_leaf(table, rows);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    Row *last = &rows[BTREE_LEAF_MAX_CELLS];
    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_ALLOC);
    assert(table_insert(table, last) == SQLITE_IO_ERROR);
    assert_table_rows(table, rows, BTREE_LEAF_MAX_CELLS);
    assert(table_insert(table, last) == SQLITE_OK);
    assert(table_rollback_to(table, "a") == SQLITE_OK);
    assert(table_commit(table) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, BTREE_LEAF_MAX_CELLS, SINGLE_LEAF);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_savepoint_undo_appended_pages(void)
{
    const char *filename = TEST_DB("test_undo_append");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_undo_append"));
    Row rows[FIRST_SPLIT_ROWS];
    fill_root_leaf(table, rows);
    table = check_tree_on_reopen(table, filename, rows, BTREE_LEAF_MAX_CELLS, SINGLE_LEAF);
    Row *last = &rows[BTREE_LEAF_MAX_CELLS];

    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_insert(table, last) == SQLITE_OK);
    assert_table_rows(table, rows, FIRST_SPLIT_ROWS);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    assert_table_rows(table, rows, BTREE_LEAF_MAX_CELLS);
    Row found;
    assert(table_find(table, last->id, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_commit(table) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, BTREE_LEAF_MAX_CELLS, SINGLE_LEAF);
    assert(table_find(table, last->id, &found) == SQLITE_ROW_NOT_FOUND);

    assert(table_insert(table, last) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

/* Both rollback paths start from the same committed split. Return with B
 * restored and both marks still active. Keep the original row set for A. */
static Table *restore_after_page_reuse(const char *filename, const char *journal,
                                       Row rows[static FIRST_SPLIT_ROWS])
{
    Table *table = open_empty_table(filename, journal);
    fill_root_leaf(table, rows);
    assert(table_insert(table, &rows[BTREE_LEAF_MAX_CELLS]) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);

    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    delete_to_collapse(table, rows);
    assert(table_savepoint(table, "B") == SQLITE_OK);
    Row replacements[FIRST_SPLIT_ROWS];
    memcpy(replacements, rows, sizeof(replacements));
    insert_replacements(table, replacements);
    assert(table_rollback_to(table, "B") == SQLITE_OK);
    assert_table_rows(table, rows, MERGED_ROWS);
    Row found;
    for (size_t i = MERGED_ROWS; i < FIRST_SPLIT_ROWS; ++i) {
        assert(table_find(table, rows[i].id, &found) == SQLITE_ROW_NOT_FOUND);
        assert(table_find(table, replacements[i].id, &found) == SQLITE_ROW_NOT_FOUND);
    }
    return table;
}

static void test_savepoint_undo_page_reuse(void)
{
    const char *filename = TEST_DB("test_undo_reuse");
    Row rows[FIRST_SPLIT_ROWS];
    Table *table = restore_after_page_reuse(filename, TEST_JOURNAL("test_undo_reuse"), rows);
    assert(table_commit(table) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, MERGED_ROWS, ABSORBED_CHILDREN);

    insert_replacements(table, rows);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_savepoint_undo_root_collapse(void)
{
    const char *filename = TEST_DB("test_undo_collapse");
    Row rows[FIRST_SPLIT_ROWS];
    Table *table = restore_after_page_reuse(filename, TEST_JOURNAL("test_undo_collapse"), rows);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    assert_missing_savepoint(table, "B");
    assert_table_rows(table, rows, FIRST_SPLIT_ROWS);
    Row found;
    assert(table_find(table, FIRST_SPLIT_ROWS + 1, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_commit(table) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    assert(table_find(table, FIRST_SPLIT_ROWS + 1, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_batch_journal_failure_preserves_pending_rows(void)
{
    const char *filename = TEST_DB("test_batch_journal");
    const char *journal = TEST_JOURNAL("test_batch_journal");
    Table *table = open_empty_table(filename, journal);
    Row original[FIRST_SPLIT_ROWS];
    fill_root_leaf(table, original);
    Row *last = &original[BTREE_LEAF_MAX_CELLS];
    memcpy(last->username, original[0].username, sizeof(last->username));
    assert(table_insert(table, last) == SQLITE_OK);

    for (int deleting = 0; deleting <= 1; ++deleting) {
        Row pending[FIRST_SPLIT_ROWS];
        memcpy(pending, original, sizeof(pending));
        size_t count = FIRST_SPLIT_ROWS;
        assert(table_begin(table) == SQLITE_OK);
        /* The first leaf already has a journal entry. The second does not. */
        Row prior = txn_row(original[0].id, "prior");
        assert(table_update(table, &prior, 0, 1) == SQLITE_OK);
        memcpy(pending[0].email, prior.email, sizeof(prior.email));
        if (deleting) {
            /* Journal page zero as well, without merging the leaves. */
            assert(table_delete(table, pending[1].id) == SQLITE_OK);
            memmove(pending + 1, pending + 2, (count - 2U) * sizeof(*pending));
            --count;
        }
        assert(table_savepoint(table, "A") == SQLITE_OK);
        assert_table_rows(table, pending, count);

        const char *match = original[0].username;
        Row changes = txn_row(last->id, "changed");
        pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_IMAGE);
        if (deleting) {
            assert(table_delete_where_text(table, 1, match) == SQLITE_IO_ERROR);
        } else {
            Row invalid = {0};
            assert(table_update_where_text(table, &invalid, 0, 1, 1, match) ==
                   SQLITE_INVALID_EMAIL);
            assert(table_update_where_text(table, &changes, 0, 1, 1, match) ==
                   SQLITE_IO_ERROR);
        }
        assert_table_rows(table, pending, count);
        assert(table_rollback_to(table, "A") == SQLITE_IO_ERROR);
        assert(table_commit(table) == SQLITE_IO_ERROR);
        assert(table_rollback(table) == SQLITE_OK);
        assert(!file_exists(journal));
        table = check_tree_on_reopen(table, filename, original, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    }
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_savepoint_undo_multi_leaf_edit(void)
{
    const char *filename = TEST_DB("test_undo_multi_leaf");
    Table *table = open_empty_table(filename, TEST_JOURNAL("test_undo_multi_leaf"));
    Row rows[FIRST_SPLIT_ROWS];
    fill_root_leaf(table, rows);
    Row *last = &rows[BTREE_LEAF_MAX_CELLS];
    /* The first and last rows match by username but have distinct emails. */
    memcpy(last->username, rows[0].username, sizeof(last->username));
    assert(table_insert(table, last) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);

    const int username_field = 1;
    const char *match = rows[0].username;
    Row changes = txn_row(last->id, "changed");
    Row updated[FIRST_SPLIT_ROWS];
    memcpy(updated, rows, sizeof(updated));
    memcpy(updated[0].email, changes.email, sizeof(changes.email));
    memcpy(updated[BTREE_LEAF_MAX_CELLS].email, changes.email, sizeof(changes.email));

    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "A") == SQLITE_OK);
    assert(table_update_where_text(table, &changes, 0, 1, username_field, match) == SQLITE_OK);
    assert_table_rows(table, updated, FIRST_SPLIT_ROWS);
    assert(table_delete_where_text(table, username_field, match) == SQLITE_OK);
    assert_table_rows(table, rows + 1, FIRST_SPLIT_ROWS - 2U);
    assert(table_rollback_to(table, "A") == SQLITE_OK);
    assert_table_rows(table, rows, FIRST_SPLIT_ROWS);
    assert(table_commit(table) == SQLITE_OK);
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);

    assert(table_update(table, &changes, 0, 1) == SQLITE_OK);
    memcpy(last->email, changes.email, sizeof(changes.email));
    table = check_tree_on_reopen(table, filename, rows, FIRST_SPLIT_ROWS, APPEND_SPLIT);
    assert(table_close(table) == SQLITE_OK);
    assert(remove(filename) == 0);
}

static void test_btree_savepoint_metadata(void)
{
    const char *filename = TEST_DB("test_mark_metadata");
    remove(filename);
    remove(TEST_JOURNAL("test_mark_metadata"));
    Pager *pager;
    BTree *tree = open_test_tree(filename, &pager);
    const int split = FIRST_SPLIT_ROWS;
    const int merged = MERGED_ROWS;
    assert(btree_begin(tree) == BTREE_OK);
    for (int id = 1; id < split; ++id) {
        Row row = make_row(id);
        assert(btree_insert(tree, &row) == BTREE_OK);
    }
    size_t base_pages = pager->num_pages;
    assert(base_pages == ROOT_ONLY_PAGES);
    size_t dirty = count_bitmap_bits(pager->dirty_pages, base_pages);
    assert(btree_savepoint(tree, "f") == BTREE_OK);
    Row last = make_row(split);
    assert(btree_insert(tree, &last) == BTREE_OK);
    size_t grown_pages = pager->num_pages;
    assert(grown_pages == base_pages + ROOT_CHILDREN);
    assert_tree_row(tree, &last);
    assert(btree_rollback_to(tree, "f") == BTREE_OK);
    assert(pager->num_pages == base_pages);
    assert(count_bitmap_bits(pager->dirty_pages, grown_pages) == dirty);
    for (size_t i = base_pages; i < grown_pages; ++i) {
        assert(pager->pages[i] == NULL);
    }
    assert(btree_size(tree) == BTREE_LEAF_MAX_CELLS);
    assert(btree_insert(tree, &last) == BTREE_OK);
    assert(btree_commit(tree) == BTREE_OK);

    assert(btree_begin(tree) == BTREE_OK);
    for (int id = split; id > merged; --id) {
        assert(btree_delete(tree, id) == BTREE_OK);
    }
    assert(btree_savepoint(tree, "c") == BTREE_OK);
    for (int id = merged + 1; id <= split; ++id) {
        Row row = make_row(id);
        assert(btree_insert(tree, &row) == BTREE_OK);
    }
    assert(pager->num_pages == grown_pages);
    assert(btree_rollback_to(tree, "c") == BTREE_OK);
    assert(pager->num_pages == grown_pages);
    assert(btree_size(tree) == (size_t)merged);
    assert(btree_commit(tree) == BTREE_OK);
    close_test_tree(tree, pager);

    uint32_t head, count;
    read_freelist(filename, &head, &count);
    assert(head != 0U && count == grown_pages - base_pages);
    assert((size_t)file_size_of(filename) == grown_pages * PAGE_SIZE);
    tree = open_test_tree(filename, &pager);
    assert(btree_size(tree) == (size_t)merged);
    for (int id = 1; id <= merged; ++id) {
        Row row = make_row(id);
        assert_tree_row(tree, &row);
    }

    /* Split the clean, reopened root using its freed children. Verify the
     * restored root before a scan could follow stale links into those pages. */
    PagerResult result;
    const unsigned char *meta = pager_get_page(pager, 0U, &result);
    assert(meta != NULL && result == PAGER_OK);
    uint32_t root = probe_u32(meta, META_ROOT_OFFSET);
    assert(root != 0U && root < pager->num_pages);
    const unsigned char *page = pager_get_page(pager, root, &result);
    assert(page != NULL && result == PAGER_OK);
    unsigned char before[PAGE_SIZE];
    memcpy(before, page, sizeof(before));
    assert(btree_begin(tree) == BTREE_OK);
    assert(btree_savepoint(tree, "A") == BTREE_OK);
    for (int id = merged + 1; id <= split; ++id) {
        Row row = make_row(id);
        assert(btree_insert(tree, &row) == BTREE_OK);
    }
    assert(pager->num_pages == grown_pages);
    assert(btree_rollback_to(tree, "A") == BTREE_OK);
    assert(pager->num_pages == grown_pages);
    page = pager_get_page(pager, root, &result);
    assert(page != NULL && result == PAGER_OK);
    assert(memcmp(page, before, sizeof(before)) == 0);
    assert(count_bitmap_bits(pager->dirty_pages, grown_pages) == 0U);
    assert(btree_commit(tree) == BTREE_OK);
    close_test_tree(tree, pager);
    remove(filename);
}

static void test_btree_read_only_descent_and_journaling(void)
{
    const char *filename = TEST_DB("test_database_ro_descent");
    const char *journal = TEST_JOURNAL("test_database_ro_descent");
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

static void assert_present_rows(Table *table, const unsigned char *present, int last)
{
    TableCursor *cursor = table_scan_begin(table);
    assert(cursor != NULL);
    size_t count = 0U;
    Row found;
    for (int id = 1; id <= last; ++id) {
        if (!present[id]) {
            continue;
        }
        Row expected = make_row(id);
        assert(table_find(table, id, &found) == SQLITE_OK);
        assert_row_values(&found, &expected);
        assert(table_scan_next(cursor, &found) == SQLITE_OK);
        assert_row_values(&found, &expected);
        ++count;
    }
    assert(table_scan_next(cursor, &found) == SQLITE_ROW_NOT_FOUND);
    table_scan_close(cursor);
    assert(table_size(table) == count);
}

static void test_multilevel_splits_deletes_separators_and_rollback(void)
{
    const char *filename = TEST_DB("test_database_multilevel_opt");
    const char *journal = TEST_JOURNAL("test_database_multilevel_opt");
    remove(filename);
    remove(journal);

    SqliteResult result;
    Table *table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);

    /* Keep the original workload and guarantee it crosses the root split. */
    const int root_capacity = (int)((BTREE_INTERNAL_MAX_CELLS + 1U) * BTREE_LEAF_MAX_CELLS);
    const int seeds = root_capacity < 8000 ? 8000 : root_capacity + 1;
    const int gap = 10;
    const int end = seeds * gap;
    const int last = end + (int)(3U * BTREE_LEAF_MAX_CELLS) + 1;
    unsigned char *present = calloc((size_t)last + 1U, sizeof(*present));
    assert(present != NULL);
    assert(table_begin(table) == SQLITE_OK);
    for (int i = 1; i <= seeds; ++i) {
        Row row = make_row(i * gap);
        assert(table_insert(table, &row) == SQLITE_OK);
        present[row.id] = 1U;
    }
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    /* Reopen and test binary-search boundary lookups across all separator edges. */
    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == (size_t)seeds);

    Row found;
    assert(table_find(table, 1, &found) == SQLITE_ROW_NOT_FOUND);
    assert(table_find(table, end + 1, &found) == SQLITE_ROW_NOT_FOUND);
    for (int i = 1; i <= seeds; ++i) {
        int id = i * gap;
        assert(table_find(table, id, &found) == SQLITE_OK);
        assert(found.id == id);
        if (i % (int)BTREE_LEAF_MAX_CELLS == 0) {
            /* Separator boundary: key == sep, sep - 1, sep + 1. */
            assert(table_find(table, id - 1, &found) == SQLITE_ROW_NOT_FOUND);
            assert(table_find(table, id + 1, &found) == SQLITE_ROW_NOT_FOUND);
        }
    }

    /* Exercise both sides of the split boundary as well as the two ends. */
    assert(table_begin(table) == SQLITE_OK);
    for (int id = gap - 1; id >= 1; --id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
        present[row.id] = 1U;
    }
    const int first_gap = 100 * gap;
    const int last_gap = first_gap + 2 * (int)BTREE_LEAF_MAX_CELLS * gap;
    for (int base = first_gap; base <= last_gap; base += gap) {
        Row left_mid = make_row(base + gap / 3);
        Row right_mid = make_row(base + gap - gap / 3);
        assert(table_insert(table, &left_mid) == SQLITE_OK);
        present[left_mid.id] = 1U;
        assert(table_insert(table, &right_mid) == SQLITE_OK);
        present[right_mid.id] = 1U;
    }
    for (int id = end + 1; id <= last; ++id) {
        Row row = make_row(id);
        assert(table_insert(table, &row) == SQLITE_OK);
        present[row.id] = 1U;
    }
    size_t after_inserts = table_size(table);
    assert_present_rows(table, present, last);
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    /* Reopen validates all split leaves, internal insertions, and separators. */
    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == after_inserts);

    /* Undo the same merges first with a savepoint, then with full rollback. */
    assert(table_begin(table) == SQLITE_OK);
    assert(table_savepoint(table, "M") == SQLITE_OK);
    const int undo_count = 3000;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 1; i <= undo_count; ++i) {
            assert(table_delete(table, i * gap) == SQLITE_OK);
        }
        assert(table_size(table) == after_inserts - (size_t)undo_count);
        if (pass == 0) {
            assert(table_rollback_to(table, "m") == SQLITE_OK);
            assert(table_release(table, "M") == SQLITE_OK);
        } else {
            assert(table_rollback(table) == SQLITE_OK);
        }
        assert_present_rows(table, present, last);
    }

    /* Commit deletes covering non-max, max-key separator updates, redistributions, and merges. */
    assert(table_begin(table) == SQLITE_OK);
    size_t deleted = 0U;
    const int leaf_rows = (int)BTREE_LEAF_MAX_CELLS;
    for (int i = leaf_rows; i <= 20 * leaf_rows; i += leaf_rows) {
        /* Delete leaf maximum keys (separator updates) and non-max keys. */
        assert(table_delete(table, i * gap) == SQLITE_OK);
        present[i * gap] = 0U;
        ++deleted;
    }
    const int tail_start = seeds - 500;
    for (int i = 2001; i <= tail_start; ++i) {
        assert(table_delete(table, i * gap) == SQLITE_OK);
        present[i * gap] = 0U;
        ++deleted;
    }
    /* Delete rightmost keys too (triggers rightmost child merge in remove_child). */
    for (int id = last; id >= end + 1; --id) {
        assert(table_delete(table, id) == SQLITE_OK);
        present[id] = 0U;
        ++deleted;
    }
    for (int i = tail_start + 1; i <= seeds; ++i) {
        assert(table_delete(table, i * gap) == SQLITE_OK);
        present[i * gap] = 0U;
        ++deleted;
    }
    size_t expected_remaining = after_inserts - deleted;
    assert(table_size(table) == expected_remaining);
    assert(table_commit(table) == SQLITE_OK);
    assert(table_close(table) == SQLITE_OK);

    /* Reopen runs full validate_tree() and checks exact remaining rows via scan. */
    table = table_open(filename, &result);
    assert(table != NULL && result == SQLITE_OK);
    assert(table_size(table) == expected_remaining);

    assert_present_rows(table, present, last);
    free(present);
    assert(table_close(table) == SQLITE_OK);

    remove(filename);
    remove(journal);
}

int main(void)
{
    test_btree_nested_savepoints();
    test_btree_release_and_full_rollback();
    test_btree_savepoint_names_and_errors();
    test_btree_savepoints_after_commit_failure();
    test_btree_savepoints_are_per_tree();
    test_btree_savepoint_close_preserves_prior_insert();
    test_btree_savepoint_metadata();
    test_append_split_and_reuse_control();
    test_interior_split_and_collapse_control();
    test_savepoint_undo_appended_pages();
    test_stale_cursor_cannot_recreate_discarded_leaf();
    test_failed_leaf_repair_requires_restore();
    test_failed_split_allocation_preserves_pending_work();
    test_savepoint_undo_page_reuse();
    test_savepoint_undo_root_collapse();
    test_savepoint_undo_multi_leaf_edit();
    test_batch_journal_failure_preserves_pending_rows();
    test_pager_faults_reach_table_api();
    test_tree_open_faults_are_retryable();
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
    test_transaction_rollback_restores_state();
    test_transaction_commit_persists();
    test_transaction_state_errors();
    test_table_savepoint_result_codes();
    test_table_savepoint_name_ownership();
    test_table_savepoint_io_errors();
    test_table_nested_savepoints();
    test_table_duplicate_savepoint_names();
    test_table_release_ancestor();
    test_table_release_preserves_older_savepoint();
    test_table_full_rollback_after_release();
    test_table_savepoint_transaction_boundaries();
    test_table_savepoints_are_per_database();
    test_table_savepoint_errors_preserve_state();
    test_table_savepoint_retry_then_close();
    test_commit_retry(PAGER_TEST_FAULT_JOURNAL_SYNC);
    test_commit_retry(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    test_incomplete_journal_entry_requires_rollback();
    test_metadata_reload_failure_preserves_delete_target();
    test_failed_autocommit_does_not_leak_transaction();
    test_relative_transaction_paths();
    test_table_release_durability();
    test_transaction_rollback_after_growth();
    test_transaction_rollback_restores_freelist();
    test_close_after_journal_removal_failure();
    test_close_with_open_transaction_rolls_back();
    test_multi_row_delete_rolls_back_atomically();
    test_recovery_restores_torn_page_from_journal();
    test_unfinished_journal_is_discarded();
    test_journal_with_bad_checksum_is_discarded();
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
    test_delete_where_text_removes_all_matches();
    test_update_where_text_updates_all_matches();
    return 0;
}
