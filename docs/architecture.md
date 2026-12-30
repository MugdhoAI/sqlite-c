# Architecture

## Scope

sqlite-c is a small educational relational database engine written in C11. It uses a project specific file format and is not compatible with SQLite database files.

The implementation separates command parsing, the table API, B tree storage, and page based file access.

## Data flow

```text
interactive shell (src/main.c)
        |
        v
SQL subset parser (src/parser.c)
        |
        v
table API (src/database.c)
        |
        v
B tree (src/btree.c)
        |
        v
pager (src/pager.c)
        |
        v
database file
```

## Shell

`src/main.c` reads one command at a time into a 512 byte buffer, rejects commands that exceed the buffer, parses the command, and dispatches the resulting statement. The shell supports `.help`, `.btree`, and `.exit`.

The SQL surface covers INSERT in two forms (the full `INSERT INTO users VALUES ...` form and a retained legacy short form), SELECT for all rows, by id, or by a username or email equality predicate, UPDATE of username and/or email by id, and DELETE by id with a required WHERE clause.

## Parser

`src/parser.c` is a tokenizer plus a recursive descent parser for the SQL subset. Keywords are case insensitive, whitespace is free, and text literals support the SQL doubled quote escape. It checks that supported commands have no unexpected trailing input. It is a real parser for a small grammar, not a general SQL grammar.

The parser returns a typed `Statement`. It does not access storage.

## Table API

`src/database.c` exposes the public `Table` interface declared in `include/sqlite.h`.

Responsibilities include validating row fields, opening and closing the pager and B tree, translating storage errors, and exposing insert, lookup, cursor based iteration, flush, and close operations.

The B tree is the only representation of the stored rows. Table iteration runs through a scan cursor over the leaf chain, so opening a database does not load rows into memory and inserts do not maintain a second copy.

## B tree

`src/btree.c` stores rows in sorted leaf pages. Internal pages store child page numbers and separator keys. A separator is the maximum key in the child to its left.

The tree grows to any depth. When the initial root leaf splits, the original root page is converted into an internal root and the old leaf contents are copied to a newly allocated child page. Later, any full node on the insertion path can split: leaf splits add a child to the parent, internal splits divide a node's children between two nodes, and a full root splits into two new child pages while the root page itself is rewritten in place, so the root page number never changes.

Splits are failure atomic. Before a split cascade begins, the insert counts the pages the worst case cascade needs and refuses with a capacity error if they do not fit, so a failed insert leaves the tree exactly as it was.

Deletion is the mirror discipline. Removing a row maintains separators, and a node that drops below its occupancy floor (7 rows for a leaf, 256 children for an internal node) is repaired on the spot: a sibling that can spare rows or child subtrees redistributes them, otherwise the nodes merge and the freed page joins the freelist. The repair cascades up internal levels. A root left with a single child absorbs that child's contents, and a non root internal node left with a single child is collapsed out of its parent, so the root page number never changes in either direction of growth or shrinkage. The occupancy floor is a delete path guarantee, not a file validity condition: insert splits at the edges deliberately produce full and nearly empty leaves side by side, and the validator does not reject them.

Leaf pages are linked in key order. Full table reads start at the leftmost leaf and follow this linked list. Point lookup descends from the root using separator keys.

On open, validation checks node types and counts, page references, parent pointers, key ordering, separator values, that every leaf sits at the same depth, leaf chain order, the metadata row count, and full page accounting: every allocated page must be reachable from the root exactly once or sit on the freelist exactly once, with the freelist chain, its stored count, and its membership all verified. This is meaningful structural validation, not a guarantee that every possible malformed byte sequence or corrupt row field will be detected.

## Pager

`src/pager.c` owns the database `FILE *`, tracks file length and page count, and keeps loaded pages in a growable array of page pointers that doubles on demand. Pages are allocated and loaded on demand. A flush writes an entire 4096 byte page and calls `fflush`.

The pager tracks dirty pages in a bitmap, retains the database filename, and owns the transaction journal described in the file format document. While a transaction is active, the first mutable hand out of a page that existed when the transaction began appends that page's before image to the journal; pages allocated during the transaction need no entry because recovery truncates the file back to its original page count. The pager never writes database pages during a transaction except inside the commit sequence, and a flush requested mid transaction is deferred. It does not implement a page replacement policy or a write ahead log.

## Page allocation and capacity

Page zero is reserved for metadata. Allocation pops the head of the freelist before appending a new page, so delete and insert cycles reach a steady file size instead of growing the file forever. The total database limit is 10,000 pages, including metadata. Measured with ascending inserts, that holds 129,480 rows; the exact count depends on the insertion order because it follows the split pattern.

## Persistence and error boundaries

Every mutating statement runs inside a transaction: an explicit one opened with BEGIN, or an implicit one the table layer opens and commits around a single statement. Beginning a transaction first flushes the loaded pages so the cache and the file agree on the baseline the journal protects. Commit finalizes the journal (entry count and checksum written and synced), writes the dirty pages, syncs the database file, and deletes the journal; the deletion is the commit point, and COMMIT reports success only after it. Rollback replays the journal restore routine shared with crash recovery and discards the page cache. A crash at any point resolves to exactly one of the two states, which the crash tests verify with forged journals and a killed shell process.

Durability rests on POSIX `fsync` of the journal, the database, and the containing directory at the points the commit sequence requires, and is claimed for POSIX builds. On other platforms the same code degrades to `fflush` only and makes no durability claim.

## Tests and build

The Makefile builds the shell, database tests, pager tests, parser tests, and a benchmark. The database tests cover insertion, update, deletion with occupancy repair and page reuse, transactions, rollback, crash recovery, persistence, ordering, leaf splits, duplicate keys, lookup, row validation, a randomized mixed workload checked against an independent model, and selected malformed database structures. Parser tests cover supported commands, characterization of the grammar the tokenizer replaced, trailing input, and numeric overflow. Pager tests cover a basic page write and read round trip. A shell integration test checks oversized command handling and end to end transcripts for every verb.

The database and pager test binaries are built with `PAGER_TEST_FAULTS`. Use `pager_test_fail_next(PAGER_TEST_FAULT_PAGE_READ)` to simulate a short read of the next uncached existing page, or `PAGER_TEST_FAULT_PAGE_ALLOC` to fail the next page-buffer allocation. The selected fault is consumed once; cache hits do not consume it. `PAGER_TEST_FAULT_NONE` clears an armed fault. The seam is deliberately limited to the page buffer and database page read, not journal I/O or every allocator in the engine. Tests check that a failed page is not cached, a failed table insert reports `SQLITE_IO_ERROR` and rolls back, and the original database bytes and rows survive reopening. The shell, benchmark and normal engine builds do not compile in the fault state or setter.

GitHub Actions runs the test suite, a strict warning build, a benchmark smoke test, and a test build with AddressSanitizer and UndefinedBehaviorSanitizer.

## Current boundaries

The implementation does not provide variable length records, general SQL beyond the documented subset, savepoints, a write ahead log, concurrent access, or SQLite file compatibility.
