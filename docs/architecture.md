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

`src/main.c` reads one command at a time into a buffer sized by `SQLITE_SHELL_INPUT_SIZE`, rejects oversized input and embedded NUL bytes, parses the command, and dispatches the resulting statement. The shell supports `.help`, `.btree`, and `.exit`. The limit shown by `.help` reserves two bytes and excludes the LF or CRLF line ending. The shell reports read errors during scans, including a failed page reload after rollback.

The default buffer is 512 bytes. It grows at compile time if needed to fit `ROLLBACK TO <name>;` with a maximum-length name, newline and terminator. If you set `SQLITE_SHELL_INPUT_SIZE` explicitly, the compiler checks that it can hold that command.

The SQL surface covers INSERT in two forms (the full `INSERT INTO users VALUES ...` form and a retained legacy short form), SELECT for all rows or by equality on id, username or email, and UPDATE and DELETE with a required WHERE clause. The shell dispatches BEGIN, SAVEPOINT, ROLLBACK TO, RELEASE, COMMIT and full ROLLBACK to the [transaction API](api.md#transactions).

## Parser

`src/parser.c` is a tokenizer plus a recursive descent parser for the SQL subset. Keywords are case insensitive, whitespace is free, and text literals support the SQL doubled quote escape. It checks that supported commands have no unexpected trailing input. It is a real parser for a small grammar, not a general SQL grammar.

The parser returns a typed `Statement` without accessing storage. For a named command it checks the token with the same ASCII rules the C API uses in `src/savepoint_name.h` and copies the name into the statement. A malformed name or extra token fails before dispatch.

## Table API

`src/database.c` exposes the public `Table` interface declared in `include/sqlite.h`.

Responsibilities include validating row fields, opening and closing the pager and B tree, translating storage errors, and exposing insert, lookup, cursor based iteration, flush, and close operations.

The B tree is the only representation of the stored rows. Table iteration runs through a scan cursor over the leaf chain, so opening a database does not load rows into memory and inserts do not maintain a second copy.

## B tree

`src/btree.c` stores rows in sorted leaf pages. Internal pages store child page numbers and separator keys. A separator is the maximum key in the child to its left.

The tree grows to any depth. When the initial root leaf splits, the original root page is converted into an internal root and the old leaf contents are copied to a newly allocated child page. Later, any full node on the insertion path can split: leaf splits add a child to the parent, internal splits divide a node's children between two nodes, and a full root splits into two new child pages while the root page itself is rewritten in place, so the root page number never changes.

Before splitting a leaf, the tree checks that enough pages are available for every split up to the root. A capacity error leaves the tree unchanged. If an I/O or allocation error interrupts a split after it has changed the tree, the caller must [restore a savepoint or roll back](api.md#handling-errors).

Deletion is the mirror discipline. Removing a row maintains separators, and a node that drops below its occupancy floor (7 rows for a leaf, 256 children for an internal node) is repaired on the spot: a sibling that can spare rows or child subtrees redistributes them, otherwise the nodes merge and the freed page joins the freelist. The repair cascades up internal levels. A root left with a single child absorbs that child's contents, and a non root internal node left with a single child is collapsed out of its parent, so the root page number never changes in either direction of growth or shrinkage. The occupancy floor is a delete path guarantee, not a file validity condition: insert splits at the edges deliberately produce full and nearly empty leaves side by side, and the validator does not reject them.

Leaf pages are linked in key order. Full table reads start at the leftmost leaf and follow this linked list. Point lookup descends from the root using separator keys.

On open, validation checks node types and counts, page references, parent pointers, key ordering, separator values, that every leaf sits at the same depth, leaf chain order, the metadata row count, and full page accounting: every allocated page must be reachable from the root exactly once or sit on the freelist exactly once, with the freelist chain, its stored count, and its membership all verified. This is meaningful structural validation, not a guarantee that every possible malformed byte sequence or corrupt row field will be detected.

## Named savepoints

In the [rollback example](api.md#undoing-part-of-a-transaction), the insert and update touch the same leaf. The outer journal protects the page as it was at `BEGIN`, before the insert. The savepoint preserves the page after the insert, so rolling back the update keeps Alice's row.

Each B tree owns a stack of savepoints during an explicit transaction. Each entry holds a lowercase ASCII name, root page number, row count, freelist head and count, and a pager snapshot. The tree links a new entry only after capture succeeds. An allocation failure leaves the stack and pending edits intact.

The pager records the owning pager, transaction generation, logical page count and an ordered list of dirty page numbers with their bytes in one allocation. The list also represents the saved dirty set. A page clean at capture can be read back from the database because BEGIN flushed the baseline and commit has yet to write any pages.

- Lookup walks the stack from newest to oldest. Names may repeat and comparisons ignore ASCII case.
- `ROLLBACK TO` validates the snapshot and every destination before changing the cache. It copies back the saved images, restores their dirty bits, evicts pages first dirtied after capture and frees pages beyond the saved extent. It resets the logical page count and tree metadata, then drops newer entries. Restore needs no allocation and the same target can be used again.
- `RELEASE` frees the matching entry and all newer ones while preserving current edits. Ending the transaction or closing the tree frees all remaining entries. No savepoint survives a reopen.

Neither partial rollback nor release rewinds the outer rollback journal or its record of pages already journaled. Full rollback can still restore the pre-BEGIN state after any number of releases. Savepoints add no records to the database or journal.

The tree advances a scan generation when an edit can move rows or rollback restores an earlier view. Cursors check that generation before fetching a page. Read access also checks the logical page count so an obsolete leaf number cannot allocate a discarded page.

For a multi-row UPDATE or DELETE in an explicit transaction, the table collects matching IDs in key order. Before editing any row, the B tree prepares each matching leaf for writing. It uses the last key in that leaf to skip the other IDs on the same page. An error while journaling a later leaf therefore leaves the earlier matches unchanged. Standalone writes already have a dedicated transaction for full rollback.

Deletion acquires both the leaf and metadata page before changing either. Reusing a free page also requires a writable metadata page before unlinking it. If allocation fails before the split changes the tree, earlier work remains usable. A later failure during a split or occupancy repair can leave a partial edit. In that state the tree blocks normal access and commit until a successful restore or full rollback. A damaged outer journal requires full rollback.

Each live savepoint with `d` dirty pages costs `d * PAGE_SIZE` bytes plus page numbers and bookkeeping. For example, 100 dirty pages at 4096 bytes each need 400 KiB of page data per savepoint. Capture and restore scan the logical pages. Deep nesting can copy the same page repeatedly, so release unneeded entries to bound memory use.

## Pager

`src/pager.c` owns the database `FILE *`, tracks file length and page count, and loads pages into a growable array of page pointers. The pager writes whole 4096-byte pages. A batch flush writes the dirty pages in page order and calls `fflush` once at the end.

On POSIX and Windows the pager keeps absolute paths for both files so commit and rollback still find the original journal if the application changes directories. If creation of an empty tree fails, the pager discards its unfinished pages before close. This leaves an empty file ready for another open.

The pager tracks dirty pages in a bitmap. Before the first change to an existing page, it appends the original page image to the [rollback journal](file-format.md). Newly appended pages need no journal entry because recovery truncates the file to its original page count.

During a transaction, the table API defers `table_flush` until commit. A direct call to the internal pager flush functions must finalize the journal before writing a database page. Once finalization starts, the pager disallows further edits and partial rollbacks.

## Page allocation and capacity

Page zero is reserved for metadata. Allocation pops the head of the freelist before appending a new page, so delete and insert cycles reach a steady file size instead of growing the file forever. The total database limit is 10,000 pages, including metadata. Measured with ascending inserts, that holds 129,480 rows; the exact count depends on the insertion order because it follows the split pattern.

## Persistence and error boundaries

Every write joins an explicit transaction or runs in an implicit transaction of its own. BEGIN flushes dirty pages to establish the baseline protected by the journal. Commit finalizes and syncs the journal with its entry count and checksum, writes the dirty pages, syncs the database, removes the journal and syncs the containing directory. Journal removal is the commit point. A final directory sync failure can therefore report an error after the transaction has ended.

An incomplete journal append blocks further edits, savepoint operations and commit. Appending another entry could misalign the before-images needed for recovery. Once finalization starts the pager also blocks edits and partial rollback because database writes may have begun. A full rollback discards the cache and uses the same recovery routine as open. If a batch wrote only new pages, rollback can truncate to the original length. A failed recovery keeps the transaction from starting a new journal over the old one.

Durability rests on POSIX `fsync` of the journal, the database, and the containing directory at the points the commit sequence requires, and is claimed for POSIX builds. On other platforms the same code degrades to `fflush` only and makes no durability claim.

## Tests and build

The Makefile builds the shell, database tests, pager tests, parser tests, and a benchmark. The database tests cover insertion, update, deletion with occupancy repair and page reuse, transactions, rollback, crash recovery, persistence, ordering, leaf splits, duplicate keys, lookup, row validation, a randomized mixed workload checked against an independent model, and selected malformed database structures. Parser tests cover supported commands, characterization of the grammar the tokenizer replaced, trailing input, and numeric overflow. Pager tests cover a basic page write and read round trip. A shell integration test checks oversized command handling and end to end transcripts for every verb.

The database and pager test binaries use `PAGER_TEST_FAULTS`. Calling `pager_test_fail_next` arms a single failure for an uncached page read, page allocation, snapshot allocation, journal image write, journal sync during finalization or journal removal. `PAGER_TEST_FAULT_NONE` clears it. Tests exercise commit retries, retries after allocation failure, rejection of unsafe partial rollback, full recovery and reopening. Shell tests also kill a process with pending changes and check the recovered rows. The production shell and benchmark omit the fault state and setter.

GitHub Actions runs the test suite, a strict warning build, a benchmark smoke test, and a test build with AddressSanitizer and UndefinedBehaviorSanitizer.

## Current boundaries

The implementation does not provide variable length records, general SQL beyond the documented subset, nested BEGIN, a write ahead log, concurrent access, or SQLite file compatibility.
