#ifndef PAGER_H
#define PAGER_H

#include <stddef.h>
#include <stdio.h>

#define PAGE_SIZE 4096
#define TABLE_MAX_PAGES 10000
#define PAGER_JOURNAL_SUFFIX "-journal"

typedef enum {
    PAGER_OK = 0,
    PAGER_INVALID_ARGUMENT,
    PAGER_IO_ERROR,
    PAGER_OUT_OF_PAGES,
    PAGER_CORRUPT
} PagerResult;

typedef enum {
    PAGER_JOURNAL_OPEN,
    PAGER_JOURNAL_FINALIZING,
    PAGER_JOURNAL_FINALIZED,
    PAGER_JOURNAL_RESTORING,
    PAGER_JOURNAL_FAILED
} PagerJournalState;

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
    size_t txn_generation;
    PagerJournalState journal_state;
} Pager;

typedef struct PagerSnapshot PagerSnapshot;

#ifdef PAGER_TEST_FAULTS
/* Test binaries only: fail the next matching operation once. */
typedef enum {
    PAGER_TEST_FAULT_NONE = 0,
    PAGER_TEST_FAULT_PAGE_READ,
    PAGER_TEST_FAULT_PAGE_ALLOC,
    PAGER_TEST_FAULT_SNAPSHOT_ALLOC,
    PAGER_TEST_FAULT_JOURNAL_SYNC,
    PAGER_TEST_FAULT_JOURNAL_REMOVE,
    PAGER_TEST_FAULT_JOURNAL_IMAGE
} PagerTestFault;

void pager_test_fail_next(PagerTestFault fault);
#endif

Pager *pager_open(const char *filename, PagerResult *result);
/* Drop partially constructed tree pages before closing a new, empty file. */
void pager_cancel_initialization(Pager *pager);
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
/* An active transaction may be finalizing or waiting for full rollback. */
int pager_txn_writable(const Pager *pager);

/* The caller owns the snapshot and must destroy it before closing the pager.
 * Restore is repeatable within the creating transaction, before finalization
 * or database writes. Re-fetch page pointers after a successful restore. */
PagerResult pager_snapshot_create(const Pager *pager, PagerSnapshot **out);
PagerResult pager_snapshot_restore(Pager *pager, const PagerSnapshot *saved);
void pager_snapshot_destroy(PagerSnapshot *saved);

const char *pager_result_string(PagerResult result);

#endif
