#ifndef PAGER_H
#define PAGER_H

#include <stddef.h>
#include <stdio.h>

#define PAGE_SIZE 4096
#define TABLE_MAX_PAGES 10000

typedef enum {
    PAGER_OK = 0,
    PAGER_INVALID_ARGUMENT,
    PAGER_IO_ERROR,
    PAGER_OUT_OF_PAGES,
    PAGER_CORRUPT
} PagerResult;

typedef struct {
    FILE *file;
    char *filename;
    char *journal_filename;
    size_t file_length;
    size_t num_pages;
    void **pages;
    size_t pages_capacity;
    unsigned char *dirty_pages;
    unsigned char *journaled_pages;
    FILE *journal_file;
    size_t txn_original_pages;
    size_t journal_entries;
    int txn_active;
} Pager;

#ifdef PAGER_TEST_FAULTS
/* Test binaries only: fail the next matching uncached page operation once. */
typedef enum {
    PAGER_TEST_FAULT_NONE = 0,
    PAGER_TEST_FAULT_PAGE_READ,
    PAGER_TEST_FAULT_PAGE_ALLOC
} PagerTestFault;

void pager_test_fail_next(PagerTestFault fault);
#endif

Pager *pager_open(const char *filename, PagerResult *result);
PagerResult pager_close(Pager *pager);
void *pager_get_page(Pager *pager, size_t page_number, PagerResult *result);
PagerResult pager_flush(Pager *pager, size_t page_number);
PagerResult pager_flush_dirty(Pager *pager);
PagerResult pager_sync(Pager *pager);
PagerResult pager_mark_write(Pager *pager, size_t page_number, const void *page);

PagerResult pager_txn_begin(Pager *pager);
PagerResult pager_txn_finalize_journal(Pager *pager);
PagerResult pager_txn_commit_finish(Pager *pager);
PagerResult pager_txn_rollback(Pager *pager);
int pager_in_transaction(const Pager *pager);

const char *pager_result_string(PagerResult result);

#endif
