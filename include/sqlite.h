#ifndef SQLITE_H
#define SQLITE_H

#include <stddef.h>
#include <stdint.h>

#include "pager.h"

#define SQLITE_USERNAME_MAX 32
#define SQLITE_EMAIL_MAX 255
#ifndef SQLITE_SAVEPOINT_NAME_MAX
#define SQLITE_SAVEPOINT_NAME_MAX 32
#endif
#if SQLITE_SAVEPOINT_NAME_MAX < 1
#error "SQLITE_SAVEPOINT_NAME_MAX must allow at least one character"
#endif
#define SQLITE_ROW_SIZE (sizeof(uint32_t) + (SQLITE_USERNAME_MAX + 1U) + (SQLITE_EMAIL_MAX + 1U))

typedef enum {
    SQLITE_OK = 0,
    SQLITE_TABLE_FULL,
    SQLITE_INVALID_ID,
    SQLITE_INVALID_USERNAME,
    SQLITE_INVALID_EMAIL,
    SQLITE_DUPLICATE_ID,
    SQLITE_ROW_NOT_FOUND,
    SQLITE_IO_ERROR,
    SQLITE_CORRUPT,
    SQLITE_NESTED_TRANSACTION,
    SQLITE_NO_TRANSACTION,
    SQLITE_INVALID_SAVEPOINT_NAME,
    SQLITE_NO_SAVEPOINT
} SqliteResult;

typedef struct {
    int id;
    char username[SQLITE_USERNAME_MAX + 1];
    char email[SQLITE_EMAIL_MAX + 1];
} Row;

typedef struct Table Table;

Table *table_open(const char *filename, SqliteResult *result);
void table_destroy(Table *table);
SqliteResult table_close(Table *table);
SqliteResult table_flush(Table *table);
void table_print_tree(const Table *table);

SqliteResult table_insert(Table *table, const Row *row);
SqliteResult table_begin(Table *table);
SqliteResult table_commit(Table *table);
SqliteResult table_rollback(Table *table);

/* Require an explicit transaction. Names are copied, compared without ASCII
 * case distinctions and limited to SQLITE_SAVEPOINT_NAME_MAX bytes. Start
 * with an ASCII letter or underscore, then allow digits as well.
 * The newest matching name wins. Rollback keeps that mark, release removes
 * it, and both discard newer marks without ending the transaction. */
SqliteResult table_savepoint(Table *table, const char *name);
SqliteResult table_rollback_to(Table *table, const char *name);
SqliteResult table_release(Table *table, const char *name);

SqliteResult table_update(Table *table, const Row *row, int set_username, int set_email);
SqliteResult table_delete_where_text(Table *table, int field, const char *value);
SqliteResult table_update_where_text(Table *table, const Row *changes, int set_username,
                                     int set_email, int field, const char *value);
SqliteResult table_delete(Table *table, int id);
size_t table_size(const Table *table);
SqliteResult table_find(const Table *table, int id, Row *row);

typedef struct TableCursor TableCursor;

TableCursor *table_scan_begin(const Table *table);
SqliteResult table_scan_next(TableCursor *cursor, Row *row);
void table_scan_close(TableCursor *cursor);

const char *sqlite_result_string(SqliteResult result);

#endif
