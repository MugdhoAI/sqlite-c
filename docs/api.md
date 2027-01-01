# API reference

The public interface is `include/sqlite.h`: a small table API over one table of rows shaped `(id, username, email)`. Everything in this document is verified against the implementation; where behavior is a deliberate design decision rather than an accident, it says so.

## Types

```c
typedef struct {
    int id;                                   // must be positive
    char username[SQLITE_USERNAME_MAX + 1];   // 32 characters plus terminator
    char email[SQLITE_EMAIL_MAX + 1];         // 255 characters plus terminator
} Row;
```

`Table` is opaque. `TableCursor` is an opaque scan cursor. A stored row occupies a fixed 293 bytes on disk regardless of string lengths (SQLITE_ROW_SIZE).

## Results

Every fallible function returns a `SqliteResult`; `sqlite_result_string` renders one as text.

| Code | Meaning |
| --- | --- |
| SQLITE_OK | The operation completed. |
| SQLITE_TABLE_FULL | The file reached its 10,000 page limit, or a split could not reserve the pages it needed. The database is unchanged. |
| SQLITE_INVALID_ID | An id was zero or negative. |
| SQLITE_INVALID_USERNAME | A username was empty or longer than 32 characters. |
| SQLITE_INVALID_EMAIL | An email was empty or longer than 255 characters. |
| SQLITE_DUPLICATE_ID | An insert named an id that already exists. |
| SQLITE_ROW_NOT_FOUND | A find, update, or delete named an id that does not exist; also the scan cursor's end of rows signal. |
| SQLITE_IO_ERROR | A file operation or allocation failed, a transaction handle was invalid, or the journal no longer accepts edits. |
| SQLITE_CORRUPT | The file failed validation on open. |
| SQLITE_NESTED_TRANSACTION | `table_begin` was called inside an open transaction. |
| SQLITE_NO_TRANSACTION | Commit, rollback or a savepoint operation was requested without an open transaction. |
| SQLITE_INVALID_SAVEPOINT_NAME | A savepoint name was null, empty, too long or contained an invalid character. |
| SQLITE_NO_SAVEPOINT | No live savepoint matched the name for rollback or release. |

## Opening and closing

```c
Table *table_open(const char *filename, SqliteResult *result);
SqliteResult table_close(Table *table);
void table_destroy(Table *table);
```

`table_open` creates a missing file, handles any leftover rollback journal and validates the whole tree. On POSIX and Windows, a relative path is resolved at open time. Changing the working directory later leaves the database and journal in their original location.

Pass a nonempty filename and a writable result pointer. On failure the function returns NULL and reports the reason through that pointer. A page read or allocation failure during validation returns `SQLITE_IO_ERROR`. Invalid tree structure returns `SQLITE_CORRUPT`.

`table_close` rolls back an active transaction, closes the table and reports persistence failures. Prefer it to `table_destroy`, which discards the result.

## Transactions

```c
SqliteResult table_begin(Table *table);
SqliteResult table_savepoint(Table *table, const char *name);
SqliteResult table_rollback_to(Table *table, const char *name);
SqliteResult table_release(Table *table, const char *name);
SqliteResult table_commit(Table *table);
SqliteResult table_rollback(Table *table);
SqliteResult table_flush(Table *table);
```

Standalone writes commit automatically. If the operation or commit fails while its implicit transaction remains open, the table attempts a full rollback before returning the error. Call `table_begin` (SQL `BEGIN`) to group writes and enable savepoints. A second begin returns `SQLITE_NESTED_TRANSACTION`.

Close scan cursors before changing or restoring the tree. Inserts, deletes and successful full or partial rollbacks invalidate existing scans. Calling `table_scan_next` on a stale cursor returns `SQLITE_IO_ERROR`. Close that cursor and start a fresh scan.

| Operation | Effect inside the transaction |
| --- | --- |
| `table_savepoint` / `SAVEPOINT name` | Save the current state, including pending writes. |
| `table_rollback_to` / `ROLLBACK TO name` | Restore that state and discard newer savepoints. Keep the target for repeated use. |
| `table_release` / `RELEASE name` | Remove the target and newer savepoints. Keep all edits pending, even when releasing the last savepoint. |
| `table_commit` / `COMMIT` | Persist the current state and end the transaction, discarding all savepoints. |
| `table_rollback` / `ROLLBACK` | Restore the state at begin, including undoing edits made before a release. End the transaction and discard every savepoint. |
| `table_flush` | Defer the flush until commit. Outside a transaction this writes pending pages. |

Pass a NUL-terminated ASCII name of 1 through `SQLITE_SAVEPOINT_NAME_MAX` bytes (32 by default). Start with a letter or underscore, then use letters, digits or underscores. SQL takes an unquoted identifier. The engine copies the name, ignores ASCII case and searches from newest to oldest. Releasing the newest duplicate exposes the older one. Each savepoint copies the pages already dirty in this transaction. [Memory use](architecture.md#named-savepoints) grows with both the number of dirty pages and the number of live savepoints.

### Undoing part of a transaction

On an empty database, the first rollback restores Alice's original email. The second rollback uses the same savepoint to undo a deletion.

```sql
BEGIN;
INSERT INTO users VALUES (1, 'alice', 'alice@example.com');
SAVEPOINT draft;
UPDATE users SET email = 'typo@example.com' WHERE id = 1;
ROLLBACK TO draft;
DELETE FROM users WHERE id = 1;
ROLLBACK TO draft;
RELEASE draft;
COMMIT;
SELECT * FROM users;
```

The query returns `1 | alice | alice@example.com` even after reopening the database. If you replace `COMMIT` with `ROLLBACK`, the table is empty because `RELEASE` left the insert pending.

### Using the C API

This function keeps an insert and undoes a tentative edit. Pass an open table with no active transaction and an unused row id.

```c
SqliteResult insert_and_preview(Table *table, const Row *row, const Row *edit)
{
    SqliteResult result = table_begin(table);
    if (result != SQLITE_OK) return result;
    result = table_insert(table, row);
    if (result == SQLITE_OK) result = table_savepoint(table, "draft");
    if (result == SQLITE_OK) result = table_update(table, edit, 0, 1);
    if (result == SQLITE_OK) result = table_rollback_to(table, "Draft");
    if (result == SQLITE_OK) result = table_release(table, "draft");
    if (result == SQLITE_OK) return table_commit(table);
    SqliteResult undo = table_rollback(table);
    return undo == SQLITE_OK ? result : undo;
}
```

Use the same id in `row` and `edit`. Check the returned result and the result of `table_close`, including after a commit error.

### Handling errors

- A null table returns `SQLITE_IO_ERROR`. On a valid table the savepoint functions check for an explicit transaction before validating the name. Without one they return `SQLITE_NO_TRANSACTION`. The shell rejects malformed SQL names as syntax errors before execution.
- During normal editing, an invalid name returns `SQLITE_INVALID_SAVEPOINT_NAME` and a missing target returns `SQLITE_NO_SAVEPOINT`. Both leave the rows and savepoints intact. If allocating a savepoint fails, creation returns `SQLITE_IO_ERROR` and you can retry.
- If the first allocation for a split fails before any rows or links move, earlier edits remain usable and you can retry. If a split or repair fails after changing the tree, restore an earlier savepoint or roll back fully before continuing. The engine blocks `SAVEPOINT`, `RELEASE` and `COMMIT` while the tree may be incomplete.
- After an incomplete journal entry, further writes, savepoint operations and commit fail. Even a valid update or delete that matches no rows returns `SQLITE_IO_ERROR` in this state. Use full rollback or close the table.
- If journal finalization or removal fails during an explicit `COMMIT`, retry `COMMIT` or roll back the whole transaction. Writes and savepoint operations stay blocked. Once full rollback starts, only rollback can be retried.
- If commit fails after journal removal, the transaction has already ended. Check the stored result on reopen before retrying a write. POSIX builds sync the journal, database and directory at the [commit boundaries](architecture.md#persistence-and-error-boundaries). Other builds use stream flushing and offer no power-loss guarantee.

## Writing

```c
SqliteResult table_insert(Table *table, const Row *row);
SqliteResult table_update(Table *table, const Row *row, int set_username, int set_email);
SqliteResult table_delete(Table *table, int id);
```

`table_insert` validates the row (positive id, field lengths), then inserts it in key order, splitting nodes as needed. `table_update` rewrites the row with the given id in place: `row.username` and `row.email` are applied only where the matching `set_` flag is nonzero, and the id itself cannot be changed. `table_delete` removes one row and maintains the tree's occupancy floors (docs/btree.md, section 5).

```c
SqliteResult table_delete_where_text(Table *table, int field, const char *value);
SqliteResult table_update_where_text(Table *table, const Row *changes, int set_username,
                                     int set_email, int field, const char *value);
```

The text predicate forms apply to **every** row whose username (`field` 1) or email (`field` 2) equals `value` in one transaction. The engine collects all matching IDs before changing rows. In a writable transaction, zero matches returns `SQLITE_OK`. A value longer than the field's maximum simply matches nothing. These functions back the shell's `WHERE username = '...'` and `WHERE email = '...'` forms for UPDATE and DELETE.

Inside an explicit transaction, a multi-row write prepares the matching leaves before applying the first change. If writing a journal entry for a matching leaf fails, earlier pending edits remain visible and the failed statement has changed no rows. A damaged journal still requires full rollback. For a later error during tree repair, follow the [transaction error guidance](#handling-errors).

## Reading

```c
SqliteResult table_find(const Table *table, int id, Row *row);
size_t table_size(const Table *table);
TableCursor *table_scan_begin(const Table *table);
SqliteResult table_scan_next(TableCursor *cursor, Row *row);
void table_scan_close(TableCursor *cursor);
void table_print_tree(const Table *table);
```

`table_find` descends the tree and copies the row out, or returns SQLITE_ROW_NOT_FOUND. `table_size` returns the stored row count. A scan walks the leaf chain in key order: `table_scan_next` returns SQLITE_OK per row and SQLITE_ROW_NOT_FOUND at the end, which is the normal way a scan finishes, not a failure. `table_print_tree` prints the tree's shape (keys per node) to stdout; it backs the shell's `.btree` command and is meant for inspection and teaching.

## Internal headers

`include/btree.h`, `include/pager.h`, and `include/parser.h` are the internal layering of the engine (B-tree over pager, statement parser), exposed as headers because the translation units are separate, not as public API. Their contracts mirror the table API's (the B-tree has its own result enum with the same shape), but they may change without notice. Embedders should program to `sqlite.h` only.

## A complete program

examples/embed.c is a complete, runnable program against this API: it opens a database, inserts three rows inside one transaction, finds one by id, scans all of them, and closes. Build it with `make examples`, run `./build/embed`. docs/getting-started.md walks through it.
