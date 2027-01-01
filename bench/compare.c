#define _POSIX_C_SOURCE 200809L

#include "build_paths.h"
#include "sqlite.h"
#include "sqlite3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define BULK_ROWS 100000
#define AUTOCOMMIT_ROWS 500
#define LOOKUP_COUNT 50000
#define UPDATE_COUNT 10000
#define REPS 5

#define OURS_PATH SQLITE_C_BUILD_PATH("compare_ours.db")
#define THEIRS_PATH SQLITE_C_BUILD_PATH("compare_sqlite.db")
#define STRINGIFY_VALUE(value) #value
#define STRINGIFY(value) STRINGIFY_VALUE(value)

static double now_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

static uint32_t rng_state;

static void rng_seed(void)
{
    rng_state = 20261206U;
}

static int rng_id(int limit)
{
    rng_state = rng_state * 1664525U + 1013904223U;
    return (int)((rng_state >> 8U) % (uint32_t)limit) + 1;
}

static void fail(const char *what, const char *detail)
{
    fprintf(stderr, "compare: %s failed: %s\n", what, detail);
    exit(1);
}

static long file_size_of(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1L;
    }

    return (long)st.st_size;
}

static void cleanup_files(void)
{
    remove(OURS_PATH);
    remove(OURS_PATH PAGER_JOURNAL_SUFFIX);
    remove(THEIRS_PATH);
    remove(THEIRS_PATH "-journal");
}

static int compare_doubles(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double median_of(double *times)
{
    double sorted[REPS];
    memcpy(sorted, times, sizeof(sorted));
    qsort(sorted, REPS, sizeof(double), compare_doubles);
    return sorted[REPS / 2];
}

static double min_of(const double *times)
{
    double best = times[0];
    for (int i = 1; i < REPS; ++i) {
        if (times[i] < best) {
            best = times[i];
        }
    }

    return best;
}

static uint64_t checksum_of(int id, const char *username, const char *email)
{
    return (uint64_t)id + (uint64_t)(unsigned char)username[0] +
           (uint64_t)strlen(email);
}

typedef struct {
    double times[REPS];
    uint64_t checksum;
    long file_size;
} Result;

/* ---------------- sqlite-c side ---------------- */

static Table *ours_open(void)
{
    SqliteResult result;
    Table *table = table_open(OURS_PATH, &result);
    if (table == NULL) {
        fail("table_open", sqlite_result_string(result));
    }

    return table;
}

static void ours_make_row(int id, Row *row)
{
    memset(row, 0, sizeof(*row));
    row->id = id;
    snprintf(row->username, sizeof(row->username), "user%d", id);
    snprintf(row->email, sizeof(row->email), "user%d@example.com", id);
}

static void ours_build(Table *table)
{
    if (table_begin(table) != SQLITE_OK) {
        fail("ours build", "begin");
    }

    for (int id = 1; id <= BULK_ROWS; ++id) {
        Row row;
        ours_make_row(id, &row);
        if (table_insert(table, &row) != SQLITE_OK) {
            fail("ours build", "insert");
        }
    }

    if (table_commit(table) != SQLITE_OK) {
        fail("ours build", "commit");
    }
}

static void ours_w1(int rep, Result *result)
{
    cleanup_files();
    Table *table = ours_open();

    double start = now_seconds();
    if (table_begin(table) != SQLITE_OK) {
        fail("ours w1", "begin");
    }
    for (int id = 1; id <= BULK_ROWS; ++id) {
        Row row;
        ours_make_row(id, &row);
        if (table_insert(table, &row) != SQLITE_OK) {
            fail("ours w1", "insert");
        }
    }
    if (table_commit(table) != SQLITE_OK) {
        fail("ours w1", "commit");
    }
    result->times[rep] = now_seconds() - start;

    if (table_close(table) != SQLITE_OK) {
        fail("ours w1", "close");
    }
    result->file_size = file_size_of(OURS_PATH);
}

static void ours_w2(int rep, Result *result)
{
    cleanup_files();
    Table *table = ours_open();

    double start = now_seconds();
    for (int id = 1; id <= AUTOCOMMIT_ROWS; ++id) {
        Row row;
        ours_make_row(id, &row);
        if (table_insert(table, &row) != SQLITE_OK) {
            fail("ours w2", "insert");
        }
    }
    result->times[rep] = now_seconds() - start;

    if (table_close(table) != SQLITE_OK) {
        fail("ours w2", "close");
    }
}

static void ours_w3(int rep, Result *result)
{
    cleanup_files();
    Table *table = ours_open();
    ours_build(table);

    rng_seed();
    uint64_t sum = 0;
    double start = now_seconds();
    for (int i = 0; i < LOOKUP_COUNT; ++i) {
        int id = rng_id(BULK_ROWS);
        Row row;
        if (table_find(table, id, &row) != SQLITE_OK) {
            fail("ours w3", "find");
        }
        sum += checksum_of(row.id, row.username, row.email);
    }
    result->times[rep] = now_seconds() - start;
    result->checksum = sum;

    if (table_close(table) != SQLITE_OK) {
        fail("ours w3", "close");
    }
}

static void ours_w4(int rep, Result *result)
{
    cleanup_files();
    Table *table = ours_open();
    ours_build(table);

    uint64_t sum = 0;
    double start = now_seconds();
    TableCursor *cursor = table_scan_begin(table);
    if (cursor == NULL) {
        fail("ours w4", "scan begin");
    }
    Row row;
    SqliteResult step;
    while ((step = table_scan_next(cursor, &row)) == SQLITE_OK) {
        sum += checksum_of(row.id, row.username, row.email);
    }
    table_scan_close(cursor);
    if (step != SQLITE_ROW_NOT_FOUND) {
        fail("ours w4", "scan");
    }
    result->times[rep] = now_seconds() - start;
    result->checksum = sum;

    if (table_close(table) != SQLITE_OK) {
        fail("ours w4", "close");
    }
}

static void ours_w5(int rep, Result *result)
{
    cleanup_files();
    Table *table = ours_open();
    ours_build(table);

    rng_seed();
    double start = now_seconds();
    if (table_begin(table) != SQLITE_OK) {
        fail("ours w5", "begin");
    }
    for (int i = 0; i < UPDATE_COUNT; ++i) {
        int id = rng_id(BULK_ROWS);
        Row change = {0};
        change.id = id;
        snprintf(change.email, sizeof(change.email), "updated%d@example.com", id);
        if (table_update(table, &change, 0, 1) != SQLITE_OK) {
            fail("ours w5", "update");
        }
    }
    if (table_commit(table) != SQLITE_OK) {
        fail("ours w5", "commit");
    }
    result->times[rep] = now_seconds() - start;

    if (table_close(table) != SQLITE_OK) {
        fail("ours w5", "close");
    }
}

static void ours_w6(int rep, Result *result)
{
    cleanup_files();
    Table *table = ours_open();
    ours_build(table);

    double start = now_seconds();
    if (table_begin(table) != SQLITE_OK) {
        fail("ours w6", "begin");
    }
    for (int id = 2; id <= BULK_ROWS; id += 2) {
        if (table_delete(table, id) != SQLITE_OK) {
            fail("ours w6", "delete");
        }
    }
    if (table_commit(table) != SQLITE_OK) {
        fail("ours w6", "commit");
    }
    result->times[rep] = now_seconds() - start;

    if (table_close(table) != SQLITE_OK) {
        fail("ours w6", "close");
    }
    result->file_size = file_size_of(OURS_PATH);
}

/* ---------------- SQLite side ---------------- */

static sqlite3 *theirs_open(void)
{
    sqlite3 *db = NULL;
    if (sqlite3_open(THEIRS_PATH, &db) != SQLITE_OK) {
        fail("sqlite open", sqlite3_errmsg(db));
    }

    char *error = NULL;
    const char *setup =
        "PRAGMA page_size=" STRINGIFY(PAGE_SIZE) ";"
        "PRAGMA journal_mode=DELETE;"
        "PRAGMA synchronous=FULL;"
        "CREATE TABLE users(id INTEGER PRIMARY KEY, username TEXT NOT NULL,"
        " email TEXT NOT NULL);";
    if (sqlite3_exec(db, setup, NULL, NULL, &error) != SQLITE_OK) {
        fail("sqlite setup", error != NULL ? error : "unknown");
    }

    return db;
}

static void theirs_exec(sqlite3 *db, const char *sql)
{
    char *error = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &error) != SQLITE_OK) {
        fail("sqlite exec", error != NULL ? error : sql);
    }
}

static sqlite3_stmt *theirs_prepare(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        fail("sqlite prepare", sqlite3_errmsg(db));
    }

    return stmt;
}

static void theirs_insert(sqlite3_stmt *stmt, int id)
{
    char username[40];
    char email[48];
    snprintf(username, sizeof(username), "user%d", id);
    snprintf(email, sizeof(email), "user%d@example.com", id);
    sqlite3_bind_int(stmt, 1, id);
    sqlite3_bind_text(stmt, 2, username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, email, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        fail("sqlite insert", "step");
    }
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
}

static void theirs_build(sqlite3 *db)
{
    sqlite3_stmt *stmt =
        theirs_prepare(db, "INSERT INTO users(id, username, email) VALUES (?1, ?2, ?3)");
    theirs_exec(db, "BEGIN");
    for (int id = 1; id <= BULK_ROWS; ++id) {
        theirs_insert(stmt, id);
    }
    theirs_exec(db, "COMMIT");
    sqlite3_finalize(stmt);
}

static void theirs_w1(int rep, Result *result)
{
    cleanup_files();
    sqlite3 *db = theirs_open();
    sqlite3_stmt *stmt =
        theirs_prepare(db, "INSERT INTO users(id, username, email) VALUES (?1, ?2, ?3)");

    double start = now_seconds();
    theirs_exec(db, "BEGIN");
    for (int id = 1; id <= BULK_ROWS; ++id) {
        theirs_insert(stmt, id);
    }
    theirs_exec(db, "COMMIT");
    result->times[rep] = now_seconds() - start;

    sqlite3_finalize(stmt);
    sqlite3_close(db);
    result->file_size = file_size_of(THEIRS_PATH);
}

static void theirs_w2(int rep, Result *result)
{
    cleanup_files();
    sqlite3 *db = theirs_open();
    sqlite3_stmt *stmt =
        theirs_prepare(db, "INSERT INTO users(id, username, email) VALUES (?1, ?2, ?3)");

    double start = now_seconds();
    for (int id = 1; id <= AUTOCOMMIT_ROWS; ++id) {
        theirs_insert(stmt, id);
    }
    result->times[rep] = now_seconds() - start;

    sqlite3_finalize(stmt);
    sqlite3_close(db);
}

static void theirs_w3(int rep, Result *result)
{
    cleanup_files();
    sqlite3 *db = theirs_open();
    theirs_build(db);
    sqlite3_stmt *stmt =
        theirs_prepare(db, "SELECT username, email FROM users WHERE id = ?1");

    rng_seed();
    uint64_t sum = 0;
    double start = now_seconds();
    for (int i = 0; i < LOOKUP_COUNT; ++i) {
        int id = rng_id(BULK_ROWS);
        sqlite3_bind_int(stmt, 1, id);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            fail("sqlite w3", "no row");
        }
        const unsigned char *username = sqlite3_column_text(stmt, 0);
        const unsigned char *email = sqlite3_column_text(stmt, 1);
        sum += checksum_of(id, (const char *)username, (const char *)email);
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
    }
    result->times[rep] = now_seconds() - start;
    result->checksum = sum;

    sqlite3_finalize(stmt);
    sqlite3_close(db);
}

static void theirs_w4(int rep, Result *result)
{
    cleanup_files();
    sqlite3 *db = theirs_open();
    theirs_build(db);
    sqlite3_stmt *stmt =
        theirs_prepare(db, "SELECT id, username, email FROM users ORDER BY id");

    uint64_t sum = 0;
    double start = now_seconds();
    int step;
    while ((step = sqlite3_step(stmt)) == SQLITE_ROW) {
        int id = sqlite3_column_int(stmt, 0);
        const unsigned char *username = sqlite3_column_text(stmt, 1);
        const unsigned char *email = sqlite3_column_text(stmt, 2);
        sum += checksum_of(id, (const char *)username, (const char *)email);
    }
    if (step != SQLITE_DONE) {
        fail("sqlite w4", "scan");
    }
    result->times[rep] = now_seconds() - start;
    result->checksum = sum;

    sqlite3_finalize(stmt);
    sqlite3_close(db);
}

static void theirs_w5(int rep, Result *result)
{
    cleanup_files();
    sqlite3 *db = theirs_open();
    theirs_build(db);
    sqlite3_stmt *stmt =
        theirs_prepare(db, "UPDATE users SET email = ?2 WHERE id = ?1");

    rng_seed();
    double start = now_seconds();
    theirs_exec(db, "BEGIN");
    for (int i = 0; i < UPDATE_COUNT; ++i) {
        int id = rng_id(BULK_ROWS);
        char email[48];
        snprintf(email, sizeof(email), "updated%d@example.com", id);
        sqlite3_bind_int(stmt, 1, id);
        sqlite3_bind_text(stmt, 2, email, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            fail("sqlite w5", "update");
        }
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
    }
    theirs_exec(db, "COMMIT");
    result->times[rep] = now_seconds() - start;

    sqlite3_finalize(stmt);
    sqlite3_close(db);
}

static void theirs_w6(int rep, Result *result)
{
    cleanup_files();
    sqlite3 *db = theirs_open();
    theirs_build(db);
    sqlite3_stmt *stmt = theirs_prepare(db, "DELETE FROM users WHERE id = ?1");

    double start = now_seconds();
    theirs_exec(db, "BEGIN");
    for (int id = 2; id <= BULK_ROWS; id += 2) {
        sqlite3_bind_int(stmt, 1, id);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            fail("sqlite w6", "delete");
        }
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
    }
    theirs_exec(db, "COMMIT");
    result->times[rep] = now_seconds() - start;

    sqlite3_finalize(stmt);
    sqlite3_close(db);
    result->file_size = file_size_of(THEIRS_PATH);
}

/* ---------------- driver ---------------- */

typedef void (*Workload)(int rep, Result *result);

static void run_workload(const char *label, int operations, Workload ours,
                         Workload theirs, int has_checksum, int report_size,
                         const char *size_label)
{
    Result ours_result = {0};
    Result theirs_result = {0};

    for (int rep = 0; rep < REPS; ++rep) {
        if (rep % 2 == 0) {
            ours(rep, &ours_result);
            theirs(rep, &theirs_result);
        } else {
            theirs(rep, &theirs_result);
            ours(rep, &ours_result);
        }
    }

    double ours_median = median_of(ours_result.times);
    double theirs_median = median_of(theirs_result.times);
    printf("%s (%d operations)\n", label, operations);
    printf("  sqlite-c  median %.4f s   min %.4f s   %.0f ops/s\n", ours_median,
           min_of(ours_result.times), (double)operations / ours_median);
    printf("  sqlite    median %.4f s   min %.4f s   %.0f ops/s\n", theirs_median,
           min_of(theirs_result.times), (double)operations / theirs_median);
    if (has_checksum) {
        printf("  checksum %llu (%s)\n", (unsigned long long)ours_result.checksum,
               ours_result.checksum == theirs_result.checksum ? "engines agree"
                                                               : "MISMATCH");
        if (ours_result.checksum != theirs_result.checksum) {
            fail("checksum", label);
        }
    }
    if (report_size) {
        printf("  %s: sqlite-c %ld bytes, sqlite %ld bytes\n", size_label,
               ours_result.file_size, theirs_result.file_size);
    }
}

int main(void)
{
    printf("sqlite-c vs SQLite %s, %d repetitions, median reported\n",
           sqlite3_libversion(), REPS);
    run_workload("W1 bulk load in one transaction", BULK_ROWS,
                 ours_w1, theirs_w1, 0, 1, "file size after load");
    run_workload("W2 autocommit inserts", AUTOCOMMIT_ROWS, ours_w2,
                 theirs_w2, 0, 0, "");
    run_workload("W3 point lookups", LOOKUP_COUNT,
                 ours_w3, theirs_w3, 1, 0, "");
    run_workload("W4 full scan in key order", BULK_ROWS, ours_w4,
                 theirs_w4, 1, 0, "");
    run_workload("W5 updates in one transaction", UPDATE_COUNT, ours_w5,
                 theirs_w5, 0, 0, "");
    run_workload("W6 mass delete in one transaction", BULK_ROWS / 2,
                 ours_w6, theirs_w6, 0, 1, "file size after delete");
    cleanup_files();
    return 0;
}
