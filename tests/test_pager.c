#include "pager.h"

#include <assert.h>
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
    const char *filename = "build/test_pager_partial.db";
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
    const char *filename = "build/test_pager.db";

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
    const char *filename = "build/test_pager_range.db";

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
    const char *filename = "build/test_pager_flush.db";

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
    assert(pager_open("build/test_pager_null.db", NULL) == NULL);
    assert(pager_get_page(NULL, 0, &result) == NULL);
}

static void test_pager_open_rejects_file_exceeding_max_pages(void)
{
    const char *filename = "build/test_pager_too_large.db";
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
    const char *filename = "build/test_pager_multi.db";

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
    const char *filename = "build/test_pager_zero.db";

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
    const char *filename = "build/test_pager_null_result.db";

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
    Pager *pager = pager_open("build/no_such_dir/x.db", &result);
    assert(pager == NULL);
    assert(result == PAGER_IO_ERROR);
}

static void test_pager_cache_grows_on_demand(void)
{
    const char *filename = "build/test_pager_growth.db";

    remove(filename);

    PagerResult result;
    Pager *pager = pager_open(filename, &result);
    assert(pager != NULL);
    assert(result == PAGER_OK);
    assert(pager->pages_capacity == 16U);

    unsigned char *page = pager_get_page(pager, 0, &result);
    assert(page != NULL);
    const char marker[] = "first page";
    memcpy(page, marker, sizeof(marker));
    assert(pager_flush(pager, 0) == PAGER_OK);

    unsigned char *far_page = pager_get_page(pager, TABLE_MAX_PAGES - 1U, &result);
    assert(far_page != NULL);
    assert(result == PAGER_OK);
    assert(pager->pages_capacity > TABLE_MAX_PAGES - 1U);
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
    const char *filename = "build/test_pager_faults.db";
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
    return (int)(((unsigned)bitmap[page_number / 8U] >> (unsigned)(page_number % 8U)) & 1U);
}

static void test_pager_dirty_tracking_and_batched_flush(void)
{
    const char *filename = "build/test_pager_dirty.db";
    const char *journal = "build/test_pager_dirty.db-journal";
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

int main(void)
{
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
