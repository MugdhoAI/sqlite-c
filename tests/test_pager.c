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

int main(void)
{
    test_page_faults_are_one_shot();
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
