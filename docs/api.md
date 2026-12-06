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
| SQLITE_IO_ERROR | A file operation failed, including a commit that could not be made durable. |
| SQLITE_CORRUPT | The file failed validation on open. |
| SQLITE_NESTED_TRANSACTION | `table_begin` was called inside an open transaction. |
| SQLITE_NO_TRANSACTION | `table_commit` or `table_rollback` was called with no transaction open. |

## Opening and closing

```c
Table *table_open(const char *filename, SqliteResult *result);
SqliteResult table_close(Table *table);
void table_destroy(Table *table);
```

`table_open` creates the file if it does not exist, replays or discards a leftover rollback journal (crash recovery), and validates the whole tree before returning. On failure it returns NULL and stores the reason in `*result`. `table_close` closes the table and reports persistence failures; a transaction still open at close is rolled back. `table_destroy` is `table_close` without the report, kept for callers that cannot act on it. Prefer `table_close`.

## Transactions

```c
SqliteResult table_begin(Table *table);
SqliteResult table_commit(Table *table);
SqliteResult table_rollback(Table *table);
```

Every statement runs inside a transaction. Called outside an explicit transaction, `table_insert`, `table_update`, and the delete functions wrap themselves in one and commit before returning, so a successful return means the change is durable. Inside `table_begin` ... `table_commit`, statements join the open transaction and nothing is durable until the commit. `table_rollback` restores the exact state at `table_begin`, in memory and on disk. A failed statement inside an explicit transaction does not end the transaction; the caller chooses whether to continue or roll back. Nested `table_begin` is an error (SQLITE_NESTED_TRANSACTION), as are commit and rollback with none open (SQLITE_NO_TRANSACTION); there are no savepoints.

Durability, on POSIX builds: a commit syncs the journal, the database file, and the containing directory with `fsync` before returning. A crash therefore leaves the database fully before or fully after the commit, and recovery at the next `table_open` finishes the decision. The full protocol is specified in docs/file-format.md.

```c
SqliteResult table_flush(Table *table);
```

`table_flush` writes any cached pages to the file. Inside a transaction the flush is deferred until commit, because writing database pages before the journal is finalized would break the recovery protocol; outside a transaction it is rarely needed, since statements commit on their own.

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

The text predicate forms apply to **every** row whose username (`field` 1) or email (`field` 2) equals `value`, atomically, in one transaction: matches are collected first, then applied, so the predicate is evaluated against the state at the start of the statement. Zero matches is SQLITE_OK, not an error. A value longer than the field's maximum is legal and simply matches nothing. These back the shell's `WHERE username = '...'` and `WHERE email = '...'` forms for UPDATE and DELETE.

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
