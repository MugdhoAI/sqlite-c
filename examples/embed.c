#include <stdio.h>

#include "build_paths.h"
#include "sqlite.h"

static int fail(SqliteResult result)
{
    fprintf(stderr, "error: %s\n", sqlite_result_string(result));
    return 1;
}

int main(void)
{
    SqliteResult result;
    Table *table = table_open(SQLITE_C_BUILD_PATH("example.db"), &result);
    if (table == NULL) {
        return fail(result);
    }

    result = table_begin(table);
    if (result != SQLITE_OK) {
        table_destroy(table);
        return fail(result);
    }

    const Row rows[] = {
        {1, "alice", "alice@example.com"},
        {2, "bob", "bob@example.com"},
        {3, "carol", "carol@example.com"},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        result = table_insert(table, &rows[i]);
        if (result != SQLITE_OK) {
            table_rollback(table);
            table_destroy(table);
            return fail(result);
        }
    }

    result = table_commit(table);
    if (result != SQLITE_OK) {
        table_destroy(table);
        return fail(result);
    }

    Row found;
    result = table_find(table, 2, &found);
    if (result != SQLITE_OK) {
        table_destroy(table);
        return fail(result);
    }
    printf("found: %d | %s | %s\n", found.id, found.username, found.email);

    TableCursor *cursor = table_scan_begin(table);
    if (cursor == NULL) {
        table_destroy(table);
        return fail(SQLITE_IO_ERROR);
    }
    Row row;
    while ((result = table_scan_next(cursor, &row)) == SQLITE_OK) {
        printf("%d | %s | %s\n", row.id, row.username, row.email);
    }
    table_scan_close(cursor);
    if (result != SQLITE_ROW_NOT_FOUND) {
        table_destroy(table);
        return fail(result);
    }

    printf("rows stored: %zu\n", table_size(table));

    result = table_close(table);
    if (result != SQLITE_OK) {
        return fail(result);
    }
    return 0;
}
