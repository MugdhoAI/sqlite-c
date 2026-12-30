#define _POSIX_C_SOURCE 200809L

#include "pager.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#define PAGER_POSIX 1
#include <fcntl.h>
#include <unistd.h>
#endif

#define JOURNAL_MAGIC 0x4A4E4C31U
#define JOURNAL_VERSION 1U
#define JOURNAL_HEADER_SIZE 32U
#define PAGER_BITMAP_BYTES ((TABLE_MAX_PAGES + 7U) / 8U)
#define FNV1A_OFFSET 2166136261U
#define FNV1A_PRIME 16777619U

#ifdef PAGER_TEST_FAULTS
static PagerTestFault next_page_fault = PAGER_TEST_FAULT_NONE;

void pager_test_fail_next(PagerTestFault fault)
{
    next_page_fault = fault;
}

static int consume_page_fault(PagerTestFault fault)
{
    if (next_page_fault != fault) {
        return 0;
    }
    next_page_fault = PAGER_TEST_FAULT_NONE;
    return 1;
}

static void *allocate_page(void)
{
    return consume_page_fault(PAGER_TEST_FAULT_PAGE_ALLOC) ? NULL : calloc(1, PAGE_SIZE);
}

static size_t read_page(void *page, FILE *file)
{
    /* fread returns zero complete items for a short page read. */
    return consume_page_fault(PAGER_TEST_FAULT_PAGE_READ) ? 0U :
           fread(page, PAGE_SIZE, 1, file);
}
#else
#define allocate_page() calloc(1, PAGE_SIZE)
#define read_page(page, file) fread((page), PAGE_SIZE, 1, (file))
#endif

static size_t page_count_for_length(size_t file_length)
{
    return file_length / PAGE_SIZE;
}

static uint32_t read_u32(const unsigned char *source)
{
    return ((uint32_t)source[0]) |
           ((uint32_t)source[1] << 8U) |
           ((uint32_t)source[2] << 16U) |
           ((uint32_t)source[3] << 24U);
}

static void write_u32(unsigned char *destination, uint32_t value)
{
    destination[0] = (unsigned char)(value & 0xffU);
    destination[1] = (unsigned char)((value >> 8U) & 0xffU);
    destination[2] = (unsigned char)((value >> 16U) & 0xffU);
    destination[3] = (unsigned char)((value >> 24U) & 0xffU);
}

static uint32_t fnv1a_update(uint32_t hash, const unsigned char *data, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        hash ^= (uint32_t)data[i];
        hash *= FNV1A_PRIME;
    }

    return hash;
}

static uint32_t fnv1a_u32(uint32_t hash, uint32_t value)
{
    unsigned char bytes[4];
    write_u32(bytes, value);
    return fnv1a_update(hash, bytes, sizeof(bytes));
}

static int bit_is_set(const unsigned char *bitmap, size_t index)
{
    return (int)(((unsigned)bitmap[index / 8U] >> (unsigned)(index % 8U)) & 1U);
}

static void bit_set(unsigned char *bitmap, size_t index)
{
    bitmap[index / 8U] =
        (unsigned char)(bitmap[index / 8U] | (1U << (unsigned)(index % 8U)));
}

static void bit_clear(unsigned char *bitmap, size_t index)
{
    bitmap[index / 8U] =
        (unsigned char)(bitmap[index / 8U] & ~(1U << (unsigned)(index % 8U)));
}

static char *copy_string(const char *source)
{
    size_t length = strlen(source) + 1U;
    char *copy = malloc(length);
    if (copy != NULL) {
        memcpy(copy, source, length);
    }

    return copy;
}

static char *journal_path_for(const char *filename)
{
    size_t length = strlen(filename);
    char *path = malloc(length + 10U);
    if (path == NULL) {
        return NULL;
    }

    memcpy(path, filename, length);
    memcpy(path + length, "-journal", 9U);
    return path;
}

static PagerResult sync_stream(FILE *stream)
{
    if (fflush(stream) != 0) {
        return PAGER_IO_ERROR;
    }

#ifdef PAGER_POSIX
    if (fsync(fileno(stream)) != 0) {
        return PAGER_IO_ERROR;
    }
#endif

    return PAGER_OK;
}

static PagerResult sync_parent_directory(const char *path)
{
#ifdef PAGER_POSIX
    char directory[1024];
    const char *target = ".";
    const char *slash = strrchr(path, '/');
    if (slash != NULL) {
        size_t length = (size_t)(slash - path);
        if (length == 0U) {
            length = 1U;
        }
        if (length >= sizeof(directory)) {
            return PAGER_IO_ERROR;
        }
        memcpy(directory, path, length);
        directory[length] = '\0';
        target = directory;
    }

    int fd = open(target, O_RDONLY);
    if (fd < 0) {
        return PAGER_IO_ERROR;
    }

    int status = fsync(fd);
    close(fd);
    return status == 0 ? PAGER_OK : PAGER_IO_ERROR;
#else
    (void)path;
    return PAGER_OK;
#endif
}

static PagerResult truncate_stream(FILE *stream, size_t length)
{
    if (fflush(stream) != 0) {
        return PAGER_IO_ERROR;
    }

#ifdef PAGER_POSIX
    if (ftruncate(fileno(stream), (off_t)length) != 0) {
        return PAGER_IO_ERROR;
    }
#endif

    return PAGER_OK;
}

static void restore_from_journal(const char *db_path, const char *journal_path,
                                 int *io_error)
{
    *io_error = 0;

    FILE *journal = fopen(journal_path, "rb");
    if (journal == NULL) {
        return;
    }

    unsigned char header[JOURNAL_HEADER_SIZE];
    uint32_t original_pages = 0;
    uint32_t entry_count = 0;
    int valid = 0;

    if (fread(header, 1, sizeof(header), journal) == sizeof(header) &&
        read_u32(header) == JOURNAL_MAGIC &&
        read_u32(header + 4U) == JOURNAL_VERSION) {
        original_pages = read_u32(header + 8U);
        entry_count = read_u32(header + 12U);
        uint32_t stored_checksum = read_u32(header + 16U);

        if (entry_count > 0U && original_pages > 0U &&
            original_pages <= TABLE_MAX_PAGES && entry_count <= original_pages) {
            uint32_t hash = FNV1A_OFFSET;
            hash = fnv1a_u32(hash, original_pages);
            hash = fnv1a_u32(hash, entry_count);
            valid = 1;

            unsigned char *page = malloc(PAGE_SIZE);
            if (page == NULL) {
                valid = 0;
                *io_error = 1;
            }

            for (uint32_t i = 0; valid && i < entry_count; ++i) {
                unsigned char number_bytes[4];
                if (fread(number_bytes, 1, sizeof(number_bytes), journal) !=
                        sizeof(number_bytes) ||
                    fread(page, 1, PAGE_SIZE, journal) != PAGE_SIZE) {
                    valid = 0;
                    break;
                }

                uint32_t page_number = read_u32(number_bytes);
                if (page_number >= original_pages) {
                    valid = 0;
                    break;
                }

                hash = fnv1a_update(hash, number_bytes, sizeof(number_bytes));
                hash = fnv1a_update(hash, page, PAGE_SIZE);
            }

            free(page);

            if (valid && hash != stored_checksum) {
                valid = 0;
            }
        }
    }

    if (valid) {
        FILE *db = fopen(db_path, "r+b");
        if (db == NULL) {
            fclose(journal);
            remove(journal_path);
            return;
        }

        unsigned char *page = malloc(PAGE_SIZE);
        if (page == NULL) {
            *io_error = 1;
        } else {
            if (fseek(journal, JOURNAL_HEADER_SIZE, SEEK_SET) != 0) {
                *io_error = 1;
            }

            for (uint32_t i = 0; i < entry_count && !*io_error; ++i) {
                unsigned char number_bytes[4];
                if (fread(number_bytes, 1, sizeof(number_bytes), journal) !=
                        sizeof(number_bytes) ||
                    fread(page, 1, PAGE_SIZE, journal) != PAGE_SIZE) {
                    *io_error = 1;
                    break;
                }

                uint32_t page_number = read_u32(number_bytes);
                if (fseek(db, (long)(page_number * PAGE_SIZE), SEEK_SET) != 0 ||
                    fwrite(page, PAGE_SIZE, 1, db) != 1) {
                    *io_error = 1;
                    break;
                }
            }

            free(page);
        }

        if (!*io_error &&
            (truncate_stream(db, (size_t)original_pages * PAGE_SIZE) != PAGER_OK ||
             sync_stream(db) != PAGER_OK)) {
            *io_error = 1;
        }

        fclose(db);
    }

    fclose(journal);
    remove(journal_path);
}

Pager *pager_open(const char *filename, PagerResult *result)
{
    if (filename == NULL || result == NULL) {
        return NULL;
    }

    *result = PAGER_OK;

    char *journal_path = journal_path_for(filename);
    if (journal_path == NULL) {
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    int restore_error = 0;
    restore_from_journal(filename, journal_path, &restore_error);
    if (restore_error) {
        free(journal_path);
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    FILE *file = fopen(filename, "r+b");
    if (file == NULL && errno == ENOENT) {
        file = fopen(filename, "w+bx");
        if (file == NULL && errno == EEXIST) {
            file = fopen(filename, "r+b");
        }
    }

    if (file == NULL) {
        free(journal_path);
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        free(journal_path);
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    long length = ftell(file);
    if (length < 0) {
        fclose(file);
        free(journal_path);
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    if ((size_t)length % PAGE_SIZE != 0U) {
        fclose(file);
        free(journal_path);
        *result = PAGER_CORRUPT;
        return NULL;
    }

    Pager *pager = calloc(1, sizeof(*pager));
    if (pager == NULL) {
        fclose(file);
        free(journal_path);
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    pager->file = file;
    pager->journal_filename = journal_path;
    pager->file_length = (size_t)length;
    pager->num_pages = page_count_for_length(pager->file_length);

    if (pager->num_pages > TABLE_MAX_PAGES) {
        fclose(file);
        free(pager->journal_filename);
        free(pager);
        *result = PAGER_OUT_OF_PAGES;
        return NULL;
    }

    pager->filename = copy_string(filename);
    pager->dirty_pages = calloc(PAGER_BITMAP_BYTES, 1);
    pager->journaled_pages = calloc(PAGER_BITMAP_BYTES, 1);
    if (pager->filename == NULL || pager->dirty_pages == NULL ||
        pager->journaled_pages == NULL) {
        fclose(file);
        free(pager->filename);
        free(pager->journal_filename);
        free(pager->dirty_pages);
        free(pager->journaled_pages);
        free(pager);
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    size_t initial_capacity = pager->num_pages < 16U ? 16U : pager->num_pages;
    pager->pages = calloc(initial_capacity, sizeof(*pager->pages));
    if (pager->pages == NULL) {
        fclose(file);
        free(pager->filename);
        free(pager->journal_filename);
        free(pager->dirty_pages);
        free(pager->journaled_pages);
        free(pager);
        *result = PAGER_IO_ERROR;
        return NULL;
    }
    pager->pages_capacity = initial_capacity;

    return pager;
}

PagerResult pager_close(Pager *pager)
{
    if (pager == NULL) {
        return PAGER_INVALID_ARGUMENT;
    }

    if (pager->txn_active) {
        (void)pager_txn_rollback(pager);
    }

    PagerResult result = pager_flush_dirty(pager);
    for (size_t page_number = 0; page_number < pager->num_pages; ++page_number) {
        free(pager->pages[page_number]);
    }

    if (fclose(pager->file) != 0) {
        result = PAGER_IO_ERROR;
    }
    free(pager->pages);
    free(pager->filename);
    free(pager->journal_filename);
    free(pager->dirty_pages);
    free(pager->journaled_pages);
    free(pager);
    return result;
}

static PagerResult ensure_page_slot(Pager *pager, size_t page_number)
{
    if (page_number < pager->pages_capacity) {
        return PAGER_OK;
    }

    size_t capacity = pager->pages_capacity == 0U ? 16U : pager->pages_capacity;
    while (capacity <= page_number) {
        capacity *= 2U;
    }

    void **pages = realloc(pager->pages, capacity * sizeof(*pages));
    if (pages == NULL) {
        return PAGER_IO_ERROR;
    }

    for (size_t i = pager->pages_capacity; i < capacity; ++i) {
        pages[i] = NULL;
    }

    pager->pages = pages;
    pager->pages_capacity = capacity;
    return PAGER_OK;
}

void *pager_get_page(Pager *pager, size_t page_number, PagerResult *result)
{
    if (pager == NULL || result == NULL) {
        return NULL;
    }

    *result = PAGER_OK;

    if (page_number >= TABLE_MAX_PAGES) {
        *result = PAGER_OUT_OF_PAGES;
        return NULL;
    }

    if (ensure_page_slot(pager, page_number) != PAGER_OK) {
        *result = PAGER_IO_ERROR;
        return NULL;
    }

    if (pager->pages[page_number] == NULL) {
        void *page = allocate_page();
        if (page == NULL) {
            *result = PAGER_IO_ERROR;
            return NULL;
        }

        size_t pages_on_disk = page_count_for_length(pager->file_length);
        if (page_number < pages_on_disk) {
            if (fseek(pager->file, (long)(page_number * PAGE_SIZE), SEEK_SET) != 0 ||
                read_page(page, pager->file) != 1) {
                free(page);
                *result = PAGER_IO_ERROR;
                return NULL;
            }
        } else {
            /* Pages allocated beyond the current file length must be flushed. */
            bit_set(pager->dirty_pages, page_number);
        }

        pager->pages[page_number] = page;

        if (page_number >= pager->num_pages) {
            pager->num_pages = page_number + 1U;
        }
    }

    return pager->pages[page_number];
}

PagerResult pager_flush(Pager *pager, size_t page_number)
{
    if (pager == NULL || page_number >= pager->num_pages ||
        pager->pages[page_number] == NULL) {
        return PAGER_INVALID_ARGUMENT;
    }

    if (fseek(pager->file, (long)(page_number * PAGE_SIZE), SEEK_SET) != 0 ||
        fwrite(pager->pages[page_number], PAGE_SIZE, 1, pager->file) != 1 ||
        fflush(pager->file) != 0) {
        return PAGER_IO_ERROR;
    }

    bit_clear(pager->dirty_pages, page_number);

    size_t end = (page_number + 1U) * PAGE_SIZE;
    if (end > pager->file_length) {
        pager->file_length = end;
    }

    return PAGER_OK;
}

PagerResult pager_flush_dirty(Pager *pager)
{
    if (pager == NULL) {
        return PAGER_INVALID_ARGUMENT;
    }

    size_t byte_count = (pager->num_pages + 7U) / 8U;
    int wrote_any = 0;
    size_t next_sequential_page = 0U;
    size_t max_written_end = pager->file_length;

    for (size_t byte_index = 0; byte_index < byte_count; ++byte_index) {
        unsigned char mask = pager->dirty_pages[byte_index];
        if (mask == 0U) {
            continue;
        }

        for (size_t bit = 0; bit < 8U; ++bit) {
            if ((mask & (1U << bit)) == 0U) {
                continue;
            }

            size_t page_number = (byte_index * 8U) + bit;
            if (page_number >= pager->num_pages ||
                pager->pages[page_number] == NULL) {
                continue;
            }

            if (!wrote_any || page_number != next_sequential_page) {
                if (fseek(pager->file, (long)(page_number * PAGE_SIZE), SEEK_SET) != 0) {
                    return PAGER_IO_ERROR;
                }
            }

            if (fwrite(pager->pages[page_number], PAGE_SIZE, 1, pager->file) != 1) {
                return PAGER_IO_ERROR;
            }

            wrote_any = 1;
            next_sequential_page = page_number + 1U;
            size_t end = (page_number + 1U) * PAGE_SIZE;
            if (end > max_written_end) {
                max_written_end = end;
            }
        }
    }

    if (wrote_any) {
        if (fflush(pager->file) != 0) {
            return PAGER_IO_ERROR;
        }

        if (max_written_end > pager->file_length) {
            pager->file_length = max_written_end;
        }

        for (size_t byte_index = 0; byte_index < byte_count; ++byte_index) {
            unsigned char mask = pager->dirty_pages[byte_index];
            if (mask == 0U) {
                continue;
            }

            for (size_t bit = 0; bit < 8U; ++bit) {
                if ((mask & (1U << bit)) == 0U) {
                    continue;
                }

                size_t page_number = (byte_index * 8U) + bit;
                if (page_number < pager->num_pages &&
                    pager->pages[page_number] != NULL) {
                    bit_clear(pager->dirty_pages, page_number);
                }
            }
        }
    }

    return PAGER_OK;
}

PagerResult pager_sync(Pager *pager)
{
    if (pager == NULL) {
        return PAGER_INVALID_ARGUMENT;
    }

    return sync_stream(pager->file);
}

PagerResult pager_mark_write(Pager *pager, size_t page_number, const void *page)
{
    if (pager == NULL || page == NULL || page_number >= TABLE_MAX_PAGES) {
        return PAGER_INVALID_ARGUMENT;
    }

    bit_set(pager->dirty_pages, page_number);

    if (!pager->txn_active || page_number >= pager->txn_original_pages ||
        bit_is_set(pager->journaled_pages, page_number)) {
        return PAGER_OK;
    }

    unsigned char number_bytes[4];
    write_u32(number_bytes, (uint32_t)page_number);
    if (fwrite(number_bytes, 1, sizeof(number_bytes), pager->journal_file) !=
            sizeof(number_bytes) ||
        fwrite(page, PAGE_SIZE, 1, pager->journal_file) != 1) {
        return PAGER_IO_ERROR;
    }

    bit_set(pager->journaled_pages, page_number);
    pager->journal_entries += 1U;
    return PAGER_OK;
}

int pager_in_transaction(const Pager *pager)
{
    return pager != NULL && pager->txn_active;
}

PagerResult pager_txn_begin(Pager *pager)
{
    if (pager == NULL || pager->txn_active) {
        return PAGER_INVALID_ARGUMENT;
    }

    if (pager_flush_dirty(pager) != PAGER_OK) {
        return PAGER_IO_ERROR;
    }

    FILE *journal = fopen(pager->journal_filename, "w+b");
    if (journal == NULL) {
        return PAGER_IO_ERROR;
    }

    unsigned char header[JOURNAL_HEADER_SIZE] = {0};
    write_u32(header, JOURNAL_MAGIC);
    write_u32(header + 4U, JOURNAL_VERSION);
    write_u32(header + 8U, (uint32_t)pager->num_pages);

    if (fwrite(header, 1, sizeof(header), journal) != sizeof(header) ||
        sync_stream(journal) != PAGER_OK ||
        sync_parent_directory(pager->journal_filename) != PAGER_OK) {
        fclose(journal);
        remove(pager->journal_filename);
        return PAGER_IO_ERROR;
    }

    pager->journal_file = journal;
    pager->txn_original_pages = pager->num_pages;
    pager->journal_entries = 0;
    memset(pager->journaled_pages, 0, PAGER_BITMAP_BYTES);
    pager->txn_active = 1;
    return PAGER_OK;
}

PagerResult pager_txn_finalize_journal(Pager *pager)
{
    if (pager == NULL || !pager->txn_active || pager->journal_file == NULL) {
        return PAGER_INVALID_ARGUMENT;
    }

    if (sync_stream(pager->journal_file) != PAGER_OK) {
        return PAGER_IO_ERROR;
    }

    uint32_t hash = FNV1A_OFFSET;
    hash = fnv1a_u32(hash, (uint32_t)pager->txn_original_pages);
    hash = fnv1a_u32(hash, (uint32_t)pager->journal_entries);

    unsigned char *page = malloc(PAGE_SIZE);
    if (page == NULL) {
        return PAGER_IO_ERROR;
    }

    PagerResult result = PAGER_OK;
    if (fseek(pager->journal_file, JOURNAL_HEADER_SIZE, SEEK_SET) != 0) {
        result = PAGER_IO_ERROR;
    }

    for (size_t i = 0; result == PAGER_OK && i < pager->journal_entries; ++i) {
        unsigned char number_bytes[4];
        if (fread(number_bytes, 1, sizeof(number_bytes), pager->journal_file) !=
                sizeof(number_bytes) ||
            fread(page, 1, PAGE_SIZE, pager->journal_file) != PAGE_SIZE) {
            result = PAGER_IO_ERROR;
            break;
        }

        hash = fnv1a_update(hash, number_bytes, sizeof(number_bytes));
        hash = fnv1a_update(hash, page, PAGE_SIZE);
    }

    free(page);
    if (result != PAGER_OK) {
        return result;
    }

    unsigned char header[JOURNAL_HEADER_SIZE] = {0};
    write_u32(header, JOURNAL_MAGIC);
    write_u32(header + 4U, JOURNAL_VERSION);
    write_u32(header + 8U, (uint32_t)pager->txn_original_pages);
    write_u32(header + 12U, (uint32_t)pager->journal_entries);
    write_u32(header + 16U, hash);

    if (fseek(pager->journal_file, 0, SEEK_SET) != 0 ||
        fwrite(header, 1, sizeof(header), pager->journal_file) != sizeof(header)) {
        return PAGER_IO_ERROR;
    }

    return sync_stream(pager->journal_file);
}

PagerResult pager_txn_commit_finish(Pager *pager)
{
    if (pager == NULL || !pager->txn_active || pager->journal_file == NULL) {
        return PAGER_INVALID_ARGUMENT;
    }

    if (pager_sync(pager) != PAGER_OK) {
        return PAGER_IO_ERROR;
    }

    fclose(pager->journal_file);
    pager->journal_file = NULL;

    if (remove(pager->journal_filename) != 0) {
        return PAGER_IO_ERROR;
    }

    PagerResult result = sync_parent_directory(pager->journal_filename);
    pager->txn_active = 0;
    pager->journal_entries = 0;
    memset(pager->journaled_pages, 0, PAGER_BITMAP_BYTES);
    return result;
}

PagerResult pager_txn_rollback(Pager *pager)
{
    if (pager == NULL || !pager->txn_active) {
        return PAGER_INVALID_ARGUMENT;
    }

    fclose(pager->journal_file);
    pager->journal_file = NULL;

    int io_error = 0;
    restore_from_journal(pager->filename, pager->journal_filename, &io_error);

    size_t original_bytes = pager->txn_original_pages * PAGE_SIZE;
    if (pager->file_length > original_bytes &&
        truncate_stream(pager->file, original_bytes) != PAGER_OK) {
        io_error = 1;
    }

    for (size_t page_number = 0; page_number < pager->num_pages; ++page_number) {
        free(pager->pages[page_number]);
        pager->pages[page_number] = NULL;
    }

    pager->num_pages = pager->txn_original_pages;
    pager->file_length = original_bytes;
    memset(pager->dirty_pages, 0, PAGER_BITMAP_BYTES);
    memset(pager->journaled_pages, 0, PAGER_BITMAP_BYTES);
    pager->journal_entries = 0;
    pager->txn_active = 0;
    return io_error ? PAGER_IO_ERROR : PAGER_OK;
}

const char *pager_result_string(PagerResult result)
{
    switch (result) {
    case PAGER_OK:
        return "ok";
    case PAGER_INVALID_ARGUMENT:
        return "invalid argument";
    case PAGER_IO_ERROR:
        return "I/O error";
    case PAGER_OUT_OF_PAGES:
        return "database exceeds maximum page count";
    case PAGER_CORRUPT:
        return "database file has a partial page";
    default:
        return "unknown error";
    }
}
