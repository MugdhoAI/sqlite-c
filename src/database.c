#include "sqlite.h"

#include "btree.h"

#include <stdlib.h>
#include <string.h>

struct Table {
    Pager *pager;
    BTree *tree;
};

struct TableCursor {
    BTreeCursor *inner;
};

static int valid_text(const char *value, size_t buffer_size, size_t max_length)
{
    if (value == NULL || buffer_size == 0U || value[0] == '\0') {
        return 0;
    }

    size_t length = 0;
    while (length < buffer_size && value[length] != '\0') {
        ++length;
    }

    return length < buffer_size && length <= max_length;
}

static SqliteResult map_btree_result(BTreeResult result)
{
    switch (result) {
    case BTREE_OK:
        return SQLITE_OK;
    case BTREE_DUPLICATE_KEY:
        return SQLITE_DUPLICATE_ID;
    case BTREE_TABLE_FULL:
        return SQLITE_TABLE_FULL;
    case BTREE_CORRUPT:
        return SQLITE_CORRUPT;
    case BTREE_ROW_NOT_FOUND:
        return SQLITE_ROW_NOT_FOUND;
    case BTREE_NESTED_TRANSACTION:
        return SQLITE_NESTED_TRANSACTION;
    case BTREE_NO_TRANSACTION:
        return SQLITE_NO_TRANSACTION;
    default:
        return SQLITE_IO_ERROR;
    }
}

Table *table_open(const char *filename, SqliteResult *result)
{
    if (filename == NULL || result == NULL) {
        return NULL;
    }

    *result = SQLITE_OK;

    PagerResult pager_result;
    Pager *pager = pager_open(filename, &pager_result);
    if (pager == NULL) {
        switch (pager_result) {
        case PAGER_CORRUPT:
            *result = SQLITE_CORRUPT;
            break;
        case PAGER_OUT_OF_PAGES:
            *result = SQLITE_TABLE_FULL;
            break;
        default:
            *result = SQLITE_IO_ERROR;
            break;
        }
        return NULL;
    }

    Table *table = calloc(1, sizeof(*table));
    if (table == NULL) {
        pager_close(pager);
        *result = SQLITE_IO_ERROR;
        return NULL;
    }

    BTreeResult tree_result;
    BTree *tree = btree_open(pager, &tree_result);
    if (tree == NULL) {
        pager_close(pager);
        free(table);
        *result = tree_result == BTREE_CORRUPT ? SQLITE_CORRUPT : SQLITE_IO_ERROR;
        return NULL;
    }

    table->pager = pager;
    table->tree = tree;
    return table;
}

SqliteResult table_flush(Table *table)
{
    if (table == NULL || table->tree == NULL) {
        return SQLITE_IO_ERROR;
    }

    return btree_flush(table->tree) == BTREE_OK ? SQLITE_OK : SQLITE_IO_ERROR;
}

void table_print_tree(const Table *table)
{
    if (table != NULL) {
        btree_print(table->tree);
    }
}

SqliteResult table_close(Table *table)
{
    if (table == NULL) {
        return SQLITE_IO_ERROR;
    }

    SqliteResult result = SQLITE_OK;
    if (table->tree != NULL && btree_close(table->tree) != BTREE_OK) {
        result = SQLITE_IO_ERROR;
    }
    table->tree = NULL;

    if (table->pager != NULL && pager_close(table->pager) != PAGER_OK) {
        result = SQLITE_IO_ERROR;
    }
    table->pager = NULL;

    free(table);
    return result;
}

void table_destroy(Table *table)
{
    if (table != NULL) {
        (void)table_close(table);
    }
}

static BTreeResult begin_autocommit(Table *table, int *started)
{
    *started = 0;
    if (btree_in_transaction(table->tree)) {
        return BTREE_OK;
    }

    BTreeResult result = btree_begin(table->tree);
    if (result == BTREE_OK) {
        *started = 1;
    }

    return result;
}

static SqliteResult finish_autocommit(Table *table, int started, BTreeResult op_result)
{
    if (!started) {
        return map_btree_result(op_result);
    }

    if (op_result != BTREE_OK) {
        (void)btree_rollback(table->tree);
        return map_btree_result(op_result);
    }

    return map_btree_result(btree_commit(table->tree));
}

SqliteResult table_begin(Table *table)
{
    if (table == NULL || table->tree == NULL) {
        return SQLITE_IO_ERROR;
    }

    return map_btree_result(btree_begin(table->tree));
}

SqliteResult table_commit(Table *table)
{
    if (table == NULL || table->tree == NULL) {
        return SQLITE_IO_ERROR;
    }

    return map_btree_result(btree_commit(table->tree));
}

SqliteResult table_rollback(Table *table)
{
    if (table == NULL || table->tree == NULL) {
        return SQLITE_IO_ERROR;
    }

    return map_btree_result(btree_rollback(table->tree));
}

SqliteResult table_insert(Table *table, const Row *row)
{
    if (table == NULL || table->tree == NULL || row == NULL) {
        return SQLITE_INVALID_ID;
    }

    if (row->id <= 0) {
        return SQLITE_INVALID_ID;
    }

    if (!valid_text(row->username, sizeof(row->username), SQLITE_USERNAME_MAX)) {
        return SQLITE_INVALID_USERNAME;
    }

    if (!valid_text(row->email, sizeof(row->email), SQLITE_EMAIL_MAX)) {
        return SQLITE_INVALID_EMAIL;
    }

    int started = 0;
    BTreeResult begun = begin_autocommit(table, &started);
    if (begun != BTREE_OK) {
        return map_btree_result(begun);
    }

    return finish_autocommit(table, started, btree_insert(table->tree, row));
}

SqliteResult table_update(Table *table, const Row *row, int set_username, int set_email)
{
    if (table == NULL || table->tree == NULL || row == NULL) {
        return SQLITE_INVALID_ID;
    }

    if (row->id <= 0 || (!set_username && !set_email)) {
        return SQLITE_INVALID_ID;
    }

    if (set_username &&
        !valid_text(row->username, sizeof(row->username), SQLITE_USERNAME_MAX)) {
        return SQLITE_INVALID_USERNAME;
    }

    if (set_email &&
        !valid_text(row->email, sizeof(row->email), SQLITE_EMAIL_MAX)) {
        return SQLITE_INVALID_EMAIL;
    }

    Row merged;
    SqliteResult found = table_find(table, row->id, &merged);
    if (found != SQLITE_OK) {
        return found;
    }

    if (set_username) {
        memcpy(merged.username, row->username, sizeof(merged.username));
    }

    if (set_email) {
        memcpy(merged.email, row->email, sizeof(merged.email));
    }

    int started = 0;
    BTreeResult begun = begin_autocommit(table, &started);
    if (begun != BTREE_OK) {
        return map_btree_result(begun);
    }

    return finish_autocommit(table, started, btree_update(table->tree, &merged));
}

SqliteResult table_delete(Table *table, int id)
{
    if (table == NULL || table->tree == NULL || id <= 0) {
        return SQLITE_INVALID_ID;
    }

    int started = 0;
    BTreeResult begun = begin_autocommit(table, &started);
    if (begun != BTREE_OK) {
        return map_btree_result(begun);
    }

    return finish_autocommit(table, started, btree_delete(table->tree, id));
}

size_t table_size(const Table *table)
{
    return table == NULL ? 0U : btree_size(table->tree);
}

SqliteResult table_find(const Table *table, int id, Row *row)
{
    if (table == NULL || table->tree == NULL || row == NULL || id <= 0) {
        return SQLITE_INVALID_ID;
    }

    return map_btree_result(btree_find(table->tree, id, row));
}

TableCursor *table_scan_begin(const Table *table)
{
    if (table == NULL || table->tree == NULL) {
        return NULL;
    }

    TableCursor *cursor = calloc(1, sizeof(*cursor));
    if (cursor == NULL) {
        return NULL;
    }

    BTreeResult result;
    cursor->inner = btree_scan_begin(table->tree, &result);
    if (cursor->inner == NULL) {
        free(cursor);
        return NULL;
    }

    return cursor;
}

SqliteResult table_scan_next(TableCursor *cursor, Row *row)
{
    if (cursor == NULL || row == NULL) {
        return SQLITE_INVALID_ID;
    }

    return map_btree_result(btree_scan_next(cursor->inner, row));
}

void table_scan_close(TableCursor *cursor)
{
    if (cursor != NULL) {
        btree_scan_close(cursor->inner);
        free(cursor);
    }
}

const char *sqlite_result_string(SqliteResult result)
{
    switch (result) {
    case SQLITE_OK:
        return "ok";
    case SQLITE_TABLE_FULL:
        return "database capacity reached";
    case SQLITE_INVALID_ID:
        return "id must be a positive integer";
    case SQLITE_INVALID_USERNAME:
        return "username must be non empty and at most 32 characters";
    case SQLITE_INVALID_EMAIL:
        return "email must be non empty and at most 255 characters";
    case SQLITE_DUPLICATE_ID:
        return "id already exists";
    case SQLITE_ROW_NOT_FOUND:
        return "row not found";
    case SQLITE_IO_ERROR:
        return "database I/O error";
    case SQLITE_CORRUPT:
        return "database file is corrupt";
    case SQLITE_NESTED_TRANSACTION:
        return "cannot start a transaction within a transaction";
    case SQLITE_NO_TRANSACTION:
        return "no transaction is active";
    default:
        return "unknown error";
    }
}
