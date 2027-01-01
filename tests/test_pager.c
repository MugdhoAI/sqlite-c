#include "pager.h"

#include "test_paths.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static void write_file_of_size(const char *filename, size_t size)
{
    unsigned char bytes[PAGE_SIZE + 1U] = {0};
    FILE *file = fopen(filename, "wb");
    assert(file != NULL);
    assert(size <= sizeof(bytes));
    assert(fwrite(bytes, 1U, size, file) == size);
    assert(fclose(file) == 0);
}

static void test_partial_page_files_are_rejected(void)
{
    const char *filename = TEST_DB("test_pager_partial");
    const size_t invalid_sizes[] = {1U, PAGE_SIZE - 1U, PAGE_SIZE + 1U};

    for (size_t i = 0; i < sizeof(invalid_sizes) / sizeof(invalid_sizes[0]); ++i) {
        write_file_of_size(filename, invalid_sizes[i]);

        PagerResult result = PAGER_OK;
        Pager *pager = pager_open(filename, &result);
        assert(pager == NULL);
        assert(result == PAGER_CORRUPT);
    }

    remove(filename);
}

static void test_pager_round_trip(void)
{
    const char *filename = TEST_DB("test_pager");

    remove(filename);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);

    unsigned char *page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    assert(result == PAGER_OK);

    const char marker[] = "sqlite-c page";
    memcpy(page, marker, sizeof(marker));

    assert(pager_flush(pager, 0) == PAGER_OK);
    pager_close(pager);

    pager = pager_open(filename, &result);
    assert(pager != NULL);

    page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    assert(memcmp(page, marker, sizeof(marker)) == 0);

    pager_close(pager);
    remove(filename);
}

static void test_pager_rejects_out_of_range_pages(void)
{
    const char *filename = TEST_DB("test_pager_range");

    remove(filename);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);

    unsigned char *page = pager_get_page(pager, TABLE_MAX_PAGES - 1U, &result);
    assert(page != NULL);
    assert(result == PAGER_OK);

    page = pager_get_page(pager, TABLE_MAX_PAGES, &result);
    assert(page == NULL);
    assert(result == PAGER_OUT_OF_PAGES);

    page = pager_get_page(pager, TABLE_MAX_PAGES + 10U, &result);
    assert(page == NULL);
    assert(result == PAGER_OUT_OF_PAGES);

    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_pager_flush_rejects_invalid_arguments(void)
{
    const char *filename = TEST_DB("test_pager_flush");

    remove(filename);

    assert(pager_flush(NULL, 0) == PAGER_INVALID_ARGUMENT);
    assert(pager_close(NULL) == PAGER_INVALID_ARGUMENT);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);

    assert(pager_flush(pager, 0) == PAGER_INVALID_ARGUMENT);

    unsigned char *page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    assert(result == PAGER_OK);
    assert(pager_flush(pager, 0) == PAGER_OK);
    assert(pager_flush(pager, 1) == PAGER_INVALID_ARGUMENT);
    assert(pager_flush(pager, TABLE_MAX_PAGES) == PAGER_INVALID_ARGUMENT);

    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_pager_open_rejects_null_arguments(void)
{
    PagerResult result = PAGER_OK;
    assert(pager_open(NULL, &result) == NULL);
    assert(result == PAGER_INVALID_ARGUMENT);
    assert(pager_open("", &result) == NULL && result == PAGER_INVALID_ARGUMENT);
    assert(pager_open(TEST_DB("test_pager_null"), NULL) == NULL);
    assert(pager_get_page(NULL, 0, &result) == NULL);
}

static void test_pager_open_rejects_file_exceeding_max_pages(void)
{
    const char *filename = TEST_DB("test_pager_too_large");
    unsigned char page[PAGE_SIZE] = {0};

    remove(filename);

    FILE *file = fopen(filename, "wb");
    assert(file != NULL);
    for (size_t i = 0; i < TABLE_MAX_PAGES + 1U; ++i) {
        assert(fwrite(page, sizeof(page), 1U, file) == 1U);
    }
    assert(fclose(file) == 0);

    PagerResult result = PAGER_OK;
    Pager *pager = pager_open(filename, &result);
    assert(pager == NULL);
    assert(result == PAGER_OUT_OF_PAGES);

    remove(filename);
}

static void test_pager_multiple_pages_round_trip(void)
{
    const char *filename = TEST_DB("test_pager_multi");

    remove(filename);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);

    for (size_t page_number = 0; page_number < 3U; ++page_number) {
        unsigned char *page = pager_get_page(pager, page_number, &result);
        assert(page != NULL);
        assert(result == PAGER_OK);
        memset(page, (int)(0xA0U + page_number), PAGE_SIZE);
        assert(pager_flush(pager, page_number) == PAGER_OK);
    }

    assert(pager->num_pages == 3U);
    assert(pager->file_length == 3U * PAGE_SIZE);
    assert(pager_close(pager) == PAGER_OK);

    pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);
    assert(pager->num_pages == 3U);

    for (size_t page_number = 0; page_number < 3U; ++page_number) {
        unsigned char *page = pager_get_page(pager, page_number, &result);
        assert(page != NULL);
        for (size_t i = 0; i < PAGE_SIZE; ++i) {
            assert(page[i] == (unsigned char)(0xA0U + page_number));
        }
    }

    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_pager_new_pages_are_zero_filled(void)
{
    const char *filename = TEST_DB("test_pager_zero");

    remove(filename);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);

    unsigned char *page = pager_get_page(pager, 5U, &result);
    assert(page != NULL);
    assert(result == PAGER_OK);

    for (size_t i = 0; i < PAGE_SIZE; ++i) {
        assert(page[i] == 0U);
    }

    assert(pager->num_pages == 6U);
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_pager_get_page_rejects_null_result(void)
{
    const char *filename = TEST_DB("test_pager_null_result");

    remove(filename);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);

    assert(pager_get_page(pager, 0U, NULL) == NULL);

    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_pager_flush_reports_write_failure(void)
{
#if defined(__linux__)
    FILE *probe = fopen("/dev/full", "r+b");
    if (probe == NULL) {
        puts("SKIP: test_pager_flush_reports_write_failure (/dev/full unavailable)");
        return;
    }
    fclose(probe);

    PagerResult result;
    Pager *pager = pager_open("/dev/full", &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);

    unsigned char *page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    memset(page, 0xAB, PAGE_SIZE);

    assert(pager_flush(pager, 0) == PAGER_IO_ERROR);
    assert(pager_close(pager) == PAGER_IO_ERROR);
#else
    /* /dev/full is a Linux-specific device used to force flush write errors. */
    puts("SKIP: test_pager_flush_reports_write_failure (requires Linux /dev/full)");
#endif
}

static void test_pager_open_rejects_missing_directory(void)
{
    PagerResult result = PAGER_OK;
    Pager *pager = pager_open(TEST_DB("no_such_dir/x"), &result);
    assert(pager == NULL);
    assert(result == PAGER_IO_ERROR);
}

static void test_pager_cache_grows_on_demand(void)
{
    const char *filename = TEST_DB("test_pager_growth");

    remove(filename);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);
    size_t initial_capacity = pager->pages_capacity;
    assert(initial_capacity > 0U && initial_capacity < TABLE_MAX_PAGES);

    unsigned char *page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    const char marker[] = "first page";
    memcpy(page, marker, sizeof(marker));
    assert(pager_flush(pager, 0) == PAGER_OK);

    unsigned char *far_page = pager_get_page(pager, TABLE_MAX_PAGES - 1U, &result);
    assert(far_page != NULL);
    assert(result == PAGER_OK);
    assert(pager->pages_capacity > initial_capacity);
    assert(pager->pages_capacity >= TABLE_MAX_PAGES);
    for (size_t i = 0; i < PAGE_SIZE; ++i) {
        assert(far_page[i] == 0U);
    }

    page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    assert(memcmp(page, marker, sizeof(marker)) == 0);

    assert(pager_close(pager) == PAGER_OK);

    pager = pager_open(filename, &result);
    assert(pager != NULL);
    page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    assert(memcmp(page, marker, sizeof(marker)) == 0);
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_page_faults_are_one_shot(void)
{
    const char *filename = TEST_DB("test_pager_faults");
    remove(filename);
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    unsigned char *page = pager_get_page(pager, 0U, &result);
    assert(page != NULL);
    memset(page, 0xA5, PAGE_SIZE);
    assert(pager_close(pager) == PAGER_OK);

    pager = pager_open(filename, &result);
    assert(pager != NULL);

    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_READ);
    assert(pager_get_page(pager, 0U, &result) == NULL);
    assert(result == PAGER_IO_ERROR);
    assert(pager->pages[0] == NULL);
    assert(pager->num_pages == 1U);
    page = pager_get_page(pager, 0U, &result);
    assert(page != NULL && result == PAGER_OK);
    for (size_t i = 0; i < PAGE_SIZE; ++i) {
        assert(page[i] == 0xA5U);
    }

    pager_test_fail_next(PAGER_TEST_FAULT_PAGE_ALLOC);
    /* A cache hit must not consume a pending allocation fault. */
    assert(pager_get_page(pager, 0U, &result) == page);
    assert(pager_get_page(pager, 1U, &result) == NULL);
    assert(result == PAGER_IO_ERROR);
    assert(pager->pages[1] == NULL);
    assert(pager->num_pages == 1U);
    page = pager_get_page(pager, 1U, &result);
    assert(page != NULL && result == PAGER_OK);
    for (size_t i = 0; i < PAGE_SIZE; ++i) {
        assert(page[i] == 0U);
    }

    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static int pager_bit_is_set(const unsigned char *bitmap, size_t page_number)
{
    return (int)(((unsigned)bitmap[page_number / CHAR_BIT] >> (page_number % CHAR_BIT)) & 1U);
}

static void test_pager_dirty_tracking_and_batched_flush(void)
{
    const char *filename = TEST_DB("test_pager_dirty");
    const char *journal = TEST_JOURNAL("test_pager_dirty");
    remove(filename);
    remove(journal);

    assert(pager_flush_dirty(NULL) == PAGER_INVALID_ARGUMENT);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    assert(pager_flush_dirty(pager) == PAGER_OK);

    /* Newly allocated pages beyond file_length start dirty and flush in one batch. */
    const size_t initial_pages[] = {0U, 1U, 2U, 5U};
    for (size_t i = 0; i < sizeof(initial_pages) / sizeof(initial_pages[0]); ++i) {
        size_t page_no = initial_pages[i];
        unsigned char *page = pager_get_page(pager, page_no, &result);
        assert(page != NULL && result == PAGER_OK);
        assert(pager_bit_is_set(pager->dirty_pages, page_no) == 1);
        memset(page, (int)(0x10U + page_no), PAGE_SIZE);
    }

    assert(pager_flush_dirty(pager) == PAGER_OK);
    assert(pager->file_length == 6U * PAGE_SIZE);
    for (size_t i = 0; i < sizeof(initial_pages) / sizeof(initial_pages[0]); ++i) {
        assert(pager_bit_is_set(pager->dirty_pages, initial_pages[i]) == 0);
    }
    assert(pager_close(pager) == PAGER_OK);

    /* Reopened pages loaded from disk start clean. */
    pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    assert(pager->num_pages == 6U);

    for (size_t page_no = 0; page_no < 6U; ++page_no) {
        unsigned char *page = pager_get_page(pager, page_no, &result);
        assert(page != NULL && result == PAGER_OK);
        assert(pager_bit_is_set(pager->dirty_pages, page_no) == 0);
        unsigned char expected =
            (page_no == 3U || page_no == 4U) ? 0U : (unsigned char)(0x10U + page_no);
        for (size_t j = 0; j < PAGE_SIZE; ++j) {
            assert(page[j] == expected);
        }
    }

    /* Modify only page 2 before beginning a transaction; txn_begin flushes dirty state. */
    unsigned char *page2 = pager_get_page(pager, 2U, &result);
    assert(page2 != NULL && result == PAGER_OK);
    assert(pager_mark_write(pager, 2U, page2) == PAGER_OK);
    memset(page2, 0xCC, PAGE_SIZE);
    assert(pager_bit_is_set(pager->dirty_pages, 2U) == 1);
    assert(pager_bit_is_set(pager->dirty_pages, 0U) == 0);

    assert(pager_txn_begin(pager) == PAGER_OK);
    assert(pager_bit_is_set(pager->dirty_pages, 2U) == 0);
    assert(pager->journal_entries == 0U);

    /* Mutate pages 1 and 5 inside the transaction, then roll back. */
    unsigned char *page1 = pager_get_page(pager, 1U, &result);
    unsigned char *page5 = pager_get_page(pager, 5U, &result);
    assert(page1 != NULL && page5 != NULL);
    assert(pager_mark_write(pager, 1U, page1) == PAGER_OK);
    memset(page1, 0xEE, PAGE_SIZE);
    assert(pager_mark_write(pager, 5U, page5) == PAGER_OK);
    memset(page5, 0xFF, PAGE_SIZE);
    assert(pager->journal_entries == 2U);
    assert(pager_bit_is_set(pager->journaled_pages, 0U) == 0);
    assert(pager_bit_is_set(pager->journaled_pages, 1U) == 1);
    assert(pager_bit_is_set(pager->journaled_pages, 2U) == 0);
    assert(pager_bit_is_set(pager->journaled_pages, 5U) == 1);

    assert(pager_txn_rollback(pager) == PAGER_OK);
    assert(pager->journal_entries == 0U);
    assert(pager_close(pager) == PAGER_OK);

    /* Reopen: page 2 persisted from pre-txn flush; pages 1 and 5 kept original bytes. */
    pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    page1 = pager_get_page(pager, 1U, &result);
    page2 = pager_get_page(pager, 2U, &result);
    page5 = pager_get_page(pager, 5U, &result);
    assert(page1 != NULL && page2 != NULL && page5 != NULL);
    for (size_t j = 0; j < PAGE_SIZE; ++j) {
        assert(page1[j] == 0x11U);
        assert(page2[j] == 0xCCU);
        assert(page5[j] == 0x15U);
    }
    assert(pager_close(pager) == PAGER_OK);

    remove(filename);
    remove(journal);
}

static unsigned char *fill_page(Pager *pager, size_t number, unsigned char value)
{
    PagerResult result;
    unsigned char *page = pager_get_page(pager, number, &result);
    assert(page != NULL && result == PAGER_OK);
    assert(pager_mark_write(pager, number, page) == PAGER_OK);
    memset(page, value, PAGE_SIZE);
    return page;
}

static void assert_page_value(Pager *pager, size_t number, unsigned char value)
{
    PagerResult result;
    const unsigned char *page = pager_get_page(pager, number, &result);
    assert(page != NULL && result == PAGER_OK);
    for (size_t i = 0; i < PAGE_SIZE; ++i) {
        assert(page[i] == value);
    }
}

static void test_snapshot_restore_preserves_journal(void)
{
    const char *filename = TEST_DB("test_snapshot_restore");
    remove(filename);
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    fill_page(pager, 0U, 0x10);
    fill_page(pager, 1U, 0x11);
    unsigned char *untouched = fill_page(pager, 2U, 0x12);
    assert(pager_txn_begin(pager) == PAGER_OK);
    size_t original_pages = pager->num_pages;
    size_t original_length = pager->file_length;
    FILE *journal = pager->journal_file;

    unsigned char *dirty = fill_page(pager, 0U, 0x20);
    PagerSnapshot *saved = NULL;
    assert(pager_snapshot_create(pager, &saved) == PAGER_OK && saved != NULL);
    assert(pager->journal_entries == 1U);
    assert(pager_bit_is_set(pager->dirty_pages, 0U));
    assert(!pager_bit_is_set(pager->dirty_pages, 1U));

    for (int pass = 0; pass < 2; ++pass) {
        fill_page(pager, 0U, 0x30);
        fill_page(pager, 1U, 0x31);
        fill_page(pager, original_pages, 0x32);
        /* Rewriting the reloaded page must reuse its first BEGIN image. */
        assert(pager->journal_entries == 2U);
        long position = ftell(journal);
        assert(position >= 0);
        pager_test_fail_next(PAGER_TEST_FAULT_PAGE_ALLOC);
        assert(pager_snapshot_restore(pager, saved) == PAGER_OK);
        assert(pager->num_pages == original_pages);
        assert(pager->file_length == original_length);
        assert(pager->pages[0] == dirty && pager->pages[2] == untouched);
        assert(pager->pages[1] == NULL && pager->pages[original_pages] == NULL);
        assert(pager_bit_is_set(pager->dirty_pages, 0U));
        assert(!pager_bit_is_set(pager->dirty_pages, 1U));
        assert(!pager_bit_is_set(pager->dirty_pages, 2U));
        assert(!pager_bit_is_set(pager->dirty_pages, original_pages));
        assert(pager->txn_original_pages == original_pages);
        assert(pager->journal_file == journal && ftell(journal) == position);
        assert(pager->journal_entries == 2U);
        assert(pager_bit_is_set(pager->journaled_pages, 0U));
        assert(pager_bit_is_set(pager->journaled_pages, 1U));
        assert(!pager_bit_is_set(pager->journaled_pages, original_pages));
        assert_page_value(pager, 0U, 0x20);
        /* Restore must not fetch a clean page or allocate a replacement. */
        assert(pager_get_page(pager, 1U, &result) == NULL && result == PAGER_IO_ERROR);
        assert_page_value(pager, 1U, 0x11);
        assert_page_value(pager, 2U, 0x12);
    }
    pager_snapshot_destroy(saved);
    assert(pager_txn_finalize_journal(pager) == PAGER_OK);
    assert(pager_flush_dirty(pager) == PAGER_OK);
    assert(pager_txn_commit_finish(pager) == PAGER_OK);
    assert(pager_close(pager) == PAGER_OK);

    pager = pager_open(filename, &result);
    assert(pager != NULL && pager->num_pages == original_pages);
    assert_page_value(pager, 0U, 0x20);
    assert_page_value(pager, 1U, 0x11);
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_snapshot_sparse_growth_and_full_rollback(void)
{
    const char *filename = TEST_DB("test_snapshot_growth");
    remove(filename);
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL && pager_txn_begin(pager) == PAGER_OK);
    PagerSnapshot *empty = NULL;
    assert(pager_snapshot_create(pager, &empty) == PAGER_OK);

    fill_page(pager, 0U, 0x41);
    const size_t added = TABLE_MAX_PAGES / 2U;
    fill_page(pager, added, 0x42);
    PagerSnapshot *middle = NULL;
    assert(pager_snapshot_create(pager, &middle) == PAGER_OK);
    fill_page(pager, 0U, 0x51);
    fill_page(pager, added, 0x52);
    fill_page(pager, TABLE_MAX_PAGES - 1U, 0x53);
    size_t capacity = pager->pages_capacity;

    assert(pager_snapshot_restore(pager, middle) == PAGER_OK);
    assert(pager->num_pages == added + 1U && pager->pages_capacity == capacity);
    assert(pager->pages[TABLE_MAX_PAGES - 1U] == NULL);
    assert(!pager_bit_is_set(pager->dirty_pages, TABLE_MAX_PAGES - 1U));
    assert_page_value(pager, 0U, 0x41);
    assert_page_value(pager, added, 0x42);
    assert(pager_bit_is_set(pager->dirty_pages, added));
    assert(pager_snapshot_restore(pager, empty) == PAGER_OK);
    assert(pager->num_pages == 0U && pager->pages_capacity == capacity);
    assert(pager->pages[0] == NULL && pager->pages[added] == NULL);
    assert(!pager_bit_is_set(pager->dirty_pages, added));
    assert(pager->journal_entries == 0U && pager->file_length == 0U);
    assert(pager_snapshot_restore(pager, middle) == PAGER_INVALID_ARGUMENT);
    pager_snapshot_destroy(middle);
    pager_snapshot_destroy(empty);
    assert_page_value(pager, 0U, 0U);
    fill_page(pager, 0U, 0x61);
    assert(pager_txn_rollback(pager) == PAGER_OK);
    assert(pager->num_pages == 0U);
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_snapshot_errors_preserve_state(void)
{
    const char *filename = TEST_DB("test_snapshot_errors");
    const char *other_name = TEST_DB("test_snapshot_other");
    remove(filename);
    remove(other_name);
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    Pager *other = pager_open(other_name, &result);
    assert(pager != NULL && other != NULL);
    PagerSnapshot *saved = NULL;
    assert(pager_snapshot_create(pager, &saved) == PAGER_INVALID_ARGUMENT);
    assert(pager_snapshot_create(pager, NULL) == PAGER_INVALID_ARGUMENT);
    assert(pager_snapshot_restore(NULL, NULL) == PAGER_INVALID_ARGUMENT);
    pager_snapshot_destroy(NULL);
    fill_page(pager, 0U, 0x10);
    fill_page(pager, 1U, 0x11);
    /* Match the page count and transaction generation so only ownership differs. */
    fill_page(other, 0U, 0x40);
    fill_page(other, 1U, 0x41);
    assert(pager_txn_begin(pager) == PAGER_OK);
    assert(pager_txn_begin(other) == PAGER_OK);
    fill_page(pager, 0U, 0x20);
    fill_page(pager, 1U, 0x21);
    assert(pager_snapshot_create(pager, &saved) == PAGER_OK);
    assert(pager_snapshot_restore(pager, NULL) == PAGER_INVALID_ARGUMENT);
    assert(pager_snapshot_restore(other, saved) == PAGER_INVALID_ARGUMENT);
    assert_page_value(other, 0U, 0x40);
    assert_page_value(other, 1U, 0x41);
    assert(pager_close(other) == PAGER_OK);

    PagerSnapshot *next = saved;
    assert(pager_snapshot_create(NULL, &next) == PAGER_INVALID_ARGUMENT && next == NULL);
    fill_page(pager, 0U, 0x30);
    size_t capacity = pager->pages_capacity;
    pager->pages_capacity = pager->num_pages - 1U;
    assert(pager_snapshot_create(pager, &next) == PAGER_INVALID_ARGUMENT);
    assert(pager_snapshot_restore(pager, saved) == PAGER_INVALID_ARGUMENT);
    pager->pages_capacity = capacity;

    /* Clean pages may be reloaded only from the original file extent. */
    size_t length = pager->file_length;
    pager->file_length += PAGE_SIZE;
    next = saved;
    assert(pager_snapshot_create(pager, &next) == PAGER_INVALID_ARGUMENT && next == NULL);
    assert(pager_snapshot_restore(pager, saved) == PAGER_INVALID_ARGUMENT);
    pager->file_length = length;
    assert_page_value(pager, 0U, 0x30);

    /* A missing later destination must not allow a partial restore of page 0. */
    void *second = pager->pages[1];
    pager->pages[1] = NULL;
    assert(pager_snapshot_create(pager, &next) == PAGER_INVALID_ARGUMENT);
    assert(pager_snapshot_restore(pager, saved) == PAGER_INVALID_ARGUMENT);
    pager->pages[1] = second;
    assert_page_value(pager, 0U, 0x30);

    next = saved;
    pager_test_fail_next(PAGER_TEST_FAULT_SNAPSHOT_ALLOC);
    assert(pager_snapshot_create(pager, &next) == PAGER_IO_ERROR && next == NULL);
    assert_page_value(pager, 0U, 0x30);
    assert(pager->journal_entries == 2U);
    assert(pager_snapshot_create(pager, &next) == PAGER_OK);
    pager_snapshot_destroy(next);
    assert(pager_snapshot_restore(pager, saved) == PAGER_OK);
    assert_page_value(pager, 0U, 0x20);
    assert(pager_txn_rollback(pager) == PAGER_OK);
    assert(pager_snapshot_restore(pager, saved) == PAGER_INVALID_ARGUMENT);
    assert(pager_txn_begin(pager) == PAGER_OK);
    assert_page_value(pager, 0U, 0x10);
    assert_page_value(pager, 1U, 0x11);
    assert(pager_snapshot_restore(pager, saved) == PAGER_INVALID_ARGUMENT);
    pager_snapshot_destroy(saved);
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
    remove(other_name);
}

static void test_snapshot_allocation_retry_keeps_journal(void)
{
    const char *filename = TEST_DB("test_snapshot_retry");
    remove(filename);
    remove(TEST_JOURNAL("test_snapshot_retry"));
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    fill_page(pager, 0U, 0x10);
    assert(pager_txn_begin(pager) == PAGER_OK);
    size_t original = pager->txn_original_pages;
    fill_page(pager, 0U, 0x20);
    PagerSnapshot *first = NULL;
    assert(pager_snapshot_create(pager, &first) == PAGER_OK && first != NULL);
    fill_page(pager, 0U, 0x30);
    fill_page(pager, original, 0x31);

    FILE *journal = pager->journal_file;
    long position = ftell(journal);
    size_t entries = pager->journal_entries;
    assert(position >= 0 && entries > 0U);
    PagerSnapshot *retry = first;
    pager_test_fail_next(PAGER_TEST_FAULT_SNAPSHOT_ALLOC);
    assert(pager_snapshot_create(pager, &retry) == PAGER_IO_ERROR && retry == NULL);
    assert(pager_in_transaction(pager) && pager->journal_state == PAGER_JOURNAL_OPEN);
    assert(pager->journal_file == journal && ftell(journal) == position);
    assert(pager->journal_entries == entries && pager->txn_original_pages == original);
    assert(pager->num_pages == original + 1U);
    assert(pager_bit_is_set(pager->journaled_pages, 0U));
    assert(!pager_bit_is_set(pager->journaled_pages, original));
    assert(pager_bit_is_set(pager->dirty_pages, 0U));
    assert(pager_bit_is_set(pager->dirty_pages, original));
    assert_page_value(pager, 0U, 0x30);
    assert_page_value(pager, original, 0x31);

    /* The allocation fault is one-shot. Both snapshots own their page images. */
    assert(pager_snapshot_create(pager, &retry) == PAGER_OK && retry != NULL);
    fill_page(pager, 0U, 0x40);
    fill_page(pager, original, 0x41);
    assert(pager_snapshot_restore(pager, retry) == PAGER_OK);
    assert_page_value(pager, 0U, 0x30);
    assert_page_value(pager, original, 0x31);
    pager_snapshot_destroy(retry);
    assert(pager_snapshot_restore(pager, first) == PAGER_OK);
    assert_page_value(pager, 0U, 0x20);
    assert(pager->num_pages == original && pager->pages[original] == NULL);
    pager_snapshot_destroy(first);
    assert(pager_txn_rollback(pager) == PAGER_OK);
    assert_page_value(pager, 0U, 0x10);
    assert(pager_close(pager) == PAGER_OK);
    assert(remove(filename) == 0);
}

static void test_incomplete_journal_blocks_flush_and_restore(void)
{
    const char *filename = TEST_DB("test_incomplete_entry");
    remove(filename);
    remove(TEST_JOURNAL("test_incomplete_entry"));
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    fill_page(pager, 0U, 0x10);
    unsigned char *second = fill_page(pager, 1U, 0x11);
    assert(pager_txn_begin(pager) == PAGER_OK);
    fill_page(pager, 0U, 0x20);
    PagerSnapshot *saved = NULL;
    assert(pager_snapshot_create(pager, &saved) == PAGER_OK);

    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_IMAGE);
    assert(pager_mark_write(pager, 1U, second) == PAGER_IO_ERROR);
    assert(pager->journal_entries == 1U);
    assert(pager_bit_is_set(pager->journaled_pages, 0U));
    assert(!pager_bit_is_set(pager->journaled_pages, 1U));
    assert(!pager_bit_is_set(pager->dirty_pages, 1U));
    assert(pager_snapshot_restore(pager, saved) == PAGER_IO_ERROR);
    assert(pager_txn_finalize_journal(pager) == PAGER_IO_ERROR);
    assert(pager_flush_dirty(pager) == PAGER_IO_ERROR);
    assert(pager_bit_is_set(pager->dirty_pages, 0U));
    pager_snapshot_destroy(saved);
    assert(pager_close(pager) == PAGER_OK);

    pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    assert_page_value(pager, 0U, 0x10);
    assert_page_value(pager, 1U, 0x11);
    assert(pager_close(pager) == PAGER_OK);
    assert(remove(filename) == 0);
}

static void test_snapshot_blocked_after_finalization_or_write(void)
{
    const char *filename = TEST_DB("test_snapshot_finalization");
    remove(filename);
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL && pager_txn_begin(pager) == PAGER_OK);
    PagerSnapshot *saved = NULL;
    assert(pager_snapshot_create(pager, &saved) == PAGER_OK);
    assert(pager_txn_finalize_journal(pager) == PAGER_OK);
    assert(pager_snapshot_restore(pager, saved) == PAGER_IO_ERROR);
    PagerSnapshot *next = saved;
    assert(pager_snapshot_create(pager, &next) == PAGER_IO_ERROR && next == NULL);
    pager_snapshot_destroy(saved);
    assert(pager_txn_commit_finish(pager) == PAGER_OK);

    /* A new transaction enables capture again. Even a direct pager flush
     * must prevent restoring an older memory image over a changed file. */
    assert(pager_txn_begin(pager) == PAGER_OK);
    assert(pager_snapshot_create(pager, &saved) == PAGER_OK);
    fill_page(pager, 0U, 0x42);
    assert(pager_flush(pager, 0U) == PAGER_OK);
    assert(pager_snapshot_restore(pager, saved) == PAGER_IO_ERROR);
    assert_page_value(pager, 0U, 0x42);
    pager_snapshot_destroy(saved);
    assert(pager_txn_finalize_journal(pager) == PAGER_OK);
    assert(pager_txn_commit_finish(pager) == PAGER_OK);
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_rollback_after_failed_commit(void)
{
    const char *filename = TEST_DB("test_failed_commit");
    remove(filename);
    remove(TEST_JOURNAL("test_failed_commit"));

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL && result == PAGER_OK);
    fill_page(pager, 0U, 0x10);
    size_t original_pages = pager->num_pages;
    assert(pager_txn_begin(pager) == PAGER_OK);
    unsigned char *changed = fill_page(pager, 0U, 0x20);
    PagerSnapshot *saved = NULL;
    assert(pager_snapshot_create(pager, &saved) == PAGER_OK);
    fill_page(pager, original_pages, 0x30);
    assert(pager_txn_finalize_journal(pager) == PAGER_OK);
    assert(pager_txn_commit_finish(pager) == PAGER_IO_ERROR);
    assert(pager_flush_dirty(pager) == PAGER_OK);
    pager_test_fail_next(PAGER_TEST_FAULT_JOURNAL_REMOVE);
    assert(pager_txn_commit_finish(pager) == PAGER_IO_ERROR);
    assert(pager_in_transaction(pager));
    assert(pager_snapshot_restore(pager, saved) == PAGER_IO_ERROR);
    assert(pager_mark_write(pager, 0U, changed) == PAGER_IO_ERROR);
    assert(pager_get_page(pager, pager->num_pages, &result) == NULL);
    assert(result == PAGER_IO_ERROR);
    pager_snapshot_destroy(saved);

    /* If rollback cannot read the journal, only rollback may be retried. */
    const char *held = TEST_JOURNAL("test_failed_commit") ".held";
    assert(rename(pager->journal_filename, held) == 0);
    assert(pager_txn_rollback(pager) == PAGER_IO_ERROR);
    assert(rename(held, pager->journal_filename) == 0);
    assert(pager_txn_finalize_journal(pager) != PAGER_OK);
    assert(pager_txn_commit_finish(pager) != PAGER_OK);
    assert(pager_txn_rollback(pager) == PAGER_OK);
    assert(pager->num_pages == original_pages);
    assert_page_value(pager, 0U, 0x10);
    assert(pager_close(pager) == PAGER_OK);

    /* Both direct flush paths must establish rollback protection first. */
    for (int batch = 0; batch <= 1; ++batch) {
        pager = pager_open(filename, &result);
        assert(pager != NULL && pager->num_pages == original_pages);
        assert_page_value(pager, 0U, 0x10);
        assert(pager_txn_begin(pager) == PAGER_OK);
        fill_page(pager, 0U, 0x40);
        fill_page(pager, original_pages, 0x50);
        if (batch) {
            assert(pager_flush_dirty(pager) == PAGER_OK);
        } else {
            assert(pager_flush(pager, 0U) == PAGER_OK);
        }
        assert(pager_close(pager) == PAGER_OK);
    }
    pager = pager_open(filename, &result);
    assert(pager != NULL && pager->num_pages == original_pages);
    assert_page_value(pager, 0U, 0x10);
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

static void test_rollback_after_interrupted_append(void)
{
    const char *filename = TEST_DB("test_interrupted_append");
    remove(filename);
    remove(TEST_JOURNAL("test_interrupted_append"));
    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);

    for (size_t original = 0U; original <= 1U; ++original) {
        if (original != 0U) {
            fill_page(pager, 0U, 0x10);
        }
        assert(pager_txn_begin(pager) == PAGER_OK);
        fill_page(pager, original, 0x20);
        unsigned char *last = fill_page(pager, original + 1U, 0x30);
        /* Stop the batch after its first write, before file_length is updated. */
        pager->pages[original + 1U] = NULL;
        assert(pager_flush_dirty(pager) == PAGER_INVALID_ARGUMENT);
        pager->pages[original + 1U] = last;
        assert(pager->journal_entries == 0U);
        assert(pager_txn_rollback(pager) == PAGER_OK);
        assert(pager_close(pager) == PAGER_OK);

        pager = pager_open(filename, &result);
        assert(pager != NULL && pager->num_pages == original);
        if (original != 0U) {
            assert_page_value(pager, 0U, 0x10);
        }
    }
    assert(pager_close(pager) == PAGER_OK);
    remove(filename);
}

int main(void)
{
    test_snapshot_restore_preserves_journal();
    test_snapshot_sparse_growth_and_full_rollback();
    test_snapshot_errors_preserve_state();
    test_snapshot_allocation_retry_keeps_journal();
    test_incomplete_journal_blocks_flush_and_restore();
    test_snapshot_blocked_after_finalization_or_write();
    test_rollback_after_failed_commit();
    test_rollback_after_interrupted_append();
    test_page_faults_are_one_shot();
    test_pager_dirty_tracking_and_batched_flush();
    test_pager_round_trip();
    test_pager_cache_grows_on_demand();
    test_pager_multiple_pages_round_trip();
    test_pager_new_pages_are_zero_filled();
    test_pager_get_page_rejects_null_result();
    test_pager_flush_reports_write_failure();
    test_pager_open_rejects_missing_directory();
    test_partial_page_files_are_rejected();
    test_pager_rejects_out_of_range_pages();
    test_pager_flush_rejects_invalid_arguments();
    test_pager_open_rejects_null_arguments();
    test_pager_open_rejects_file_exceeding_max_pages();
    return 0;
}
