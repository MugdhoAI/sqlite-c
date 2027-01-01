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
    case BTREE_INVALID_SAVEPOINT_NAME:
        return SQLITE_INVALID_SAVEPOINT_NAME;
    case BTREE_NO_SAVEPOINT:
        return SQLITE_NO_SAVEPOINT;
    default:
        return SQLITE_IO_ERROR;
    }
}

Table *table_open(const char *filename, SqliteResult *result)
{
    if (result == NULL) {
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
        /* Even an empty predicate result must report a failed journal. */
        return pager_txn_writable(table->pager) ? BTREE_OK : BTREE_IO_ERROR;
    }

    BTreeResult result = btree_begin(table->tree);
    if (result == BTREE_OK) {
        *started = 1;
    }

    return result;
}

static SqliteResult finish_autocommit(Table *table, int started, SqliteResult result)
{
    if (!started) {
        return result;
    }

    if (result == SQLITE_OK) {
        result = map_btree_result(btree_commit(table->tree));
    }
    /* An implicit transaction must not leak into the next statement. A
     * directory sync error can be reported after commit already ended it. */
    if (result != SQLITE_OK && btree_in_transaction(table->tree) &&
        btree_rollback(table->tree) != BTREE_OK) {
        return SQLITE_IO_ERROR;
    }
    return result;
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

SqliteResult table_savepoint(Table *table, const char *name)
{
    if (table == NULL || table->tree == NULL) {
        return SQLITE_IO_ERROR;
    }

    return map_btree_result(btree_savepoint(table->tree, name));
}

SqliteResult table_rollback_to(Table *table, const char *name)
{
    if (table == NULL || table->tree == NULL) {
        return SQLITE_IO_ERROR;
    }

    return map_btree_result(btree_rollback_to(table->tree, name));
}

SqliteResult table_release(Table *table, const char *name)
{
    if (table == NULL || table->tree == NULL) {
        return SQLITE_IO_ERROR;
    }

    return map_btree_result(btree_release(table->tree, name));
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

    return finish_autocommit(table, started, map_btree_result(btree_insert(table->tree, row)));
}

static SqliteResult validate_changes(const Row *row, int set_username, int set_email)
{
    if (set_username &&
        !valid_text(row->username, sizeof(row->username), SQLITE_USERNAME_MAX)) {
        return SQLITE_INVALID_USERNAME;
    }

    if (set_email &&
        !valid_text(row->email, sizeof(row->email), SQLITE_EMAIL_MAX)) {
        return SQLITE_INVALID_EMAIL;
    }
    return SQLITE_OK;
}

SqliteResult table_update(Table *table, const Row *row, int set_username, int set_email)
{
    if (table == NULL || table->tree == NULL || row == NULL || row->id <= 0 ||
        (!set_username && !set_email)) {
        return SQLITE_INVALID_ID;
    }

    SqliteResult valid = validate_changes(row, set_username, set_email);
    if (valid != SQLITE_OK) {
        return valid;
    }

    int started = 0;
    BTreeResult begun = begin_autocommit(table, &started);
    if (begun != BTREE_OK) {
        return map_btree_result(begun);
    }

    BTreeResult result = btree_update(table->tree, row, set_username, set_email);
    return finish_autocommit(table, started, map_btree_result(result));
}

static SqliteResult collect_matching_ids(Table *table, int field, const char *value,
                                         int **ids_out, size_t *count_out)
{
    *ids_out = NULL;
    *count_out = 0;
    size_t capacity = 0;

    TableCursor *cursor = table_scan_begin(table);
    if (cursor == NULL) {
        return SQLITE_IO_ERROR;
    }

    Row row;
    SqliteResult step;
    while ((step = table_scan_next(cursor, &row)) == SQLITE_OK) {
        const char *candidate = field == 1 ? row.username : row.email;
        if (strcmp(candidate, value) != 0) {
            continue;
        }

        if (*count_out == capacity) {
            size_t new_capacity = capacity == 0U ? 16U : capacity * 2U;
            int *grown = realloc(*ids_out, new_capacity * sizeof(*grown));
            if (grown == NULL) {
                free(*ids_out);
                *ids_out = NULL;
                table_scan_close(cursor);
                return SQLITE_IO_ERROR;
            }
            *ids_out = grown;
            capacity = new_capacity;
        }

        (*ids_out)[*count_out] = row.id;
        ++(*count_out);
    }

    table_scan_close(cursor);
    if (step != SQLITE_ROW_NOT_FOUND) {
        free(*ids_out);
        *ids_out = NULL;
        return step;
    }

    return SQLITE_OK;
}

static BTreeResult begin_batch(Table *table, const int *ids, size_t count, int *started)
{
    BTreeResult result = begin_autocommit(table, started);
    /* Implicit writes already roll back the entire statement on failure. */
    if (result == BTREE_OK && !*started && count > 1U) {
        return btree_prepare_batch(table->tree, ids, count);
    }
    return result;
}

SqliteResult table_delete_where_text(Table *table, int field, const char *value)
{
    if (table == NULL || table->tree == NULL || (field != 1 && field != 2) ||
        value == NULL) {
        return SQLITE_INVALID_ID;
    }

    int *ids = NULL;
    size_t count = 0;
    SqliteResult collected = collect_matching_ids(table, field, value, &ids, &count);
    if (collected != SQLITE_OK) {
        return collected;
    }

    int started = 0;
    BTreeResult begun = begin_batch(table, ids, count, &started);
    if (begun != BTREE_OK) {
        free(ids);
        return map_btree_result(begun);
    }

    BTreeResult op_result = BTREE_OK;
    for (size_t i = 0; i < count; ++i) {
        op_result = btree_delete(table->tree, ids[i]);
        if (op_result != BTREE_OK) {
            break;
        }
    }

    free(ids);
    return finish_autocommit(table, started, map_btree_result(op_result));
}

SqliteResult table_update_where_text(Table *table, const Row *changes, int set_username,
                                     int set_email, int field, const char *value)
{
    if (table == NULL || table->tree == NULL || changes == NULL ||
        (field != 1 && field != 2) || value == NULL ||
        (!set_username && !set_email)) {
        return SQLITE_INVALID_ID;
    }

    int *ids = NULL;
    size_t count = 0;
    SqliteResult collected = collect_matching_ids(table, field, value, &ids, &count);
    if (collected != SQLITE_OK) {
        return collected;
    }

    /* Validate once before journaling any target, preserving zero-match success. */
    if (count != 0U) {
        SqliteResult valid = validate_changes(changes, set_username, set_email);
        if (valid != SQLITE_OK) {
            free(ids);
            return valid;
        }
    }

    int started = 0;
    BTreeResult begun = begin_batch(table, ids, count, &started);
    if (begun != BTREE_OK) {
        free(ids);
        return map_btree_result(begun);
    }

    SqliteResult result = SQLITE_OK;
    for (size_t i = 0; i < count; ++i) {
        Row change = *changes;
        change.id = ids[i];
        result = map_btree_result(btree_update(table->tree, &change, set_username, set_email));
        if (result != SQLITE_OK) {
            break;
        }
    }

    free(ids);
    return finish_autocommit(table, started, result);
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

    return finish_autocommit(table, started, map_btree_result(btree_delete(table->tree, id)));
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

#define STRINGIFY_VALUE(value) #value
#define LIMIT_TEXT(limit) STRINGIFY_VALUE(limit)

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
        return "username must be non empty and at most " LIMIT_TEXT(SQLITE_USERNAME_MAX)
               " characters";
    case SQLITE_INVALID_EMAIL:
        return "email must be non empty and at most " LIMIT_TEXT(SQLITE_EMAIL_MAX)
               " characters";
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
    case SQLITE_INVALID_SAVEPOINT_NAME:
        return btree_result_string(BTREE_INVALID_SAVEPOINT_NAME);
    case SQLITE_NO_SAVEPOINT:
        return btree_result_string(BTREE_NO_SAVEPOINT);
    default:
        return "unknown error";
    }
}
