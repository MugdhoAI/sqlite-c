# Phase 5 Design: Transactions and Durability

**Status:** Implemented. Shipped in the Phase 5 pull request, with the full test suite and the sanitizer build green.
**Date:** 2026-12-06
**Depends on:** `docs/assessment.md` (Phase 1), `docs/phase-3-design.md` and `docs/phase-4-design.md` (implemented).
**Format impact:** None on the database file. The journal is a sidecar file next to the database; format version stays 1.

## Purpose

Phase 4 made the engine functionally complete for one table. Phase 5 makes its writes trustworthy. Today a statement mutates the page cache the moment it runs, the file is written only at flush or close with `fflush` and no `fsync`, and there is no undo: a crash loses everything unflushed, and once anything is flushed there is no boundary that says which changes belong together. This phase adds the three guarantees a real database is expected to keep: atomicity (a transaction lands completely or not at all), durability (once COMMIT reports success, the work survives a crash), and rollback (an explicit undo of everything since BEGIN).

## Current state, verified against the code

- `src/pager.c` loads pages lazily into a growable cache and writes a page only when `pager_flush` is called for it; `btree_flush` and close flush every loaded page. There is no dirty tracking, no `fsync` anywhere, and the pager does not retain the database filename.
- Every mutation flows through one accessor, `page_for` in `src/btree.c`. The read accessor `const_page_for` currently forwards to it. All page writes in the engine pass this single point, which is what makes journaling practical without scattering hooks through the B-tree.
- `write_metadata` updates page 0 through the same accessor, so row count, root page, and freelist state are ordinary page content as far as journaling is concerned. The same values are also cached in the `BTree` struct, which any rollback must restore alongside the pages.
- The architecture document states the gap plainly: the engine has no transaction boundary, and a failed operation after mutating cached pages may leave the in memory state unsuitable for continued use.

## References

- SQLite, Atomic Commit In SQLite (sqlite.org, the rollback mode document): the commit sequence this design follows. Before images are written to a rollback journal, the journal is synced with its header page count still zero, the count is then written and the journal synced a second time, the database pages are written and synced, and deleting the journal is the commit instant. The two stage journal sync is the point: a journal whose entries are not durable can never be mistaken for an authoritative one.
- SQLite, Database File Format, the rollback journal format (sqlite.org/fileformat2.html): a header carrying a magic number, the original database size in pages, and a page count, followed by page records of page number, original content, and a checksum. D2 adopts this shape with a simpler checksum, specified exactly so tests can construct journals independently.
- CMU 15-445/645, recovery notes (the Phase 3 and 4 reference course): physical logging with before images, and the write ahead rule that the log record describing a change must be durable before the change itself can reach the database file. D3 states how this engine enforces that rule structurally.

## Decisions

### D1. A rollback journal, not a write ahead log

The engine adopts SQLite's rollback design: a sidecar file named by appending `-journal` to the database filename, holding before images of pages a transaction is about to modify. The alternatives were considered and set aside for stated reasons. A write ahead log inverts the flow (new page images appended, the database file updated later by checkpointing); it earns its complexity when readers and a writer must run concurrently, which this engine explicitly does not support. Shadow paging would replace the allocation and freelist machinery Phase 4 just built. The rollback journal fits the engine as it stands: single connection, in place page updates, one choke point for mutation.

### D2. The journal format, specified exactly

Header, 32 bytes, all integers unsigned 32 bit little endian like the database format: magic `0x4A4E4C31` at offset 0, journal format version 1 at offset 4, the original database page count at offset 8, the entry count at offset 12 (zero until the journal is finalized, see D3), and a checksum at offset 16 (meaningful only when the entry count is nonzero). Each entry follows: a page number, then the page's full 4096 byte before image. The checksum is FNV-1a 32 bit over the original page count, the entry count, and each entry's page number and image bytes, in file order. Recovery accepts a journal only when the magic and version match, the entry count is nonzero, every entry's page number is below the original page count, and the checksum recomputes exactly. Anything else is an unfinished journal and is handled by D5.

### D3. The write ahead rule, enforced by the pager

All mutation flows through `page_for`; the read accessor `const_page_for` is changed to bypass it, so journaling and dirty marking happen exactly where mutation can happen, and an implementation audit (every write through a page pointer must trace to `page_for`) is part of the work. While a transaction is active, the first time `page_for` hands out a page whose number is below the transaction's original page count, the pager appends that page's before image to the journal and remembers it in a per transaction journaled set. Pages allocated during the transaction need no entry: the header's original page count covers them, because recovery truncates.

The pager never writes database pages while a transaction is active, except inside the commit sequence. A flush requested mid transaction is deferred, not performed; the data is safe in the cache and reaches the file at commit. This is what makes the ordering provable: database writes cannot precede a durable journal, because during a transaction there are no database writes at all until the journal is finalized.

Commit runs SQLite's sequence:

1. Flush and `fsync` the journal with the header count still zero, so the entries are durable but not yet authoritative.
2. Write the true entry count and checksum into the header, flush and `fsync` again. From this instant a crash is recoverable by rolling back.
3. Write every dirty page to the database file (dirty pages are tracked from this phase: a page is dirty when `page_for` has handed it out since the last flush).
4. Flush and `fsync` the database file. From this instant the new state is durable.
5. Delete the journal, and sync the containing directory. The deletion is the commit point: a crash before it resolves to the old state, a crash after it to the new state, and COMMIT reports success only after step 5, so a reported commit is always the durable one.

Creating the journal also syncs the containing directory, so the journal's existence is itself durable before any of this depends on it.

### D4. Transaction control and autocommit

The grammar gains `BEGIN`, `COMMIT`, and `ROLLBACK` as statements. The table API gains `table_begin`, `table_commit`, and `table_rollback`. Beginning a transaction while one is active is an error, as are COMMIT and ROLLBACK with none active; both get distinct result codes with SQLite's messages ("cannot start a transaction within a transaction", "no transaction is active").

Outside an explicit transaction, every mutating statement runs in its own implicit transaction: begin, execute, commit, and roll back if the statement fails. The wrapping lives in the table layer, so API users and the shell get identical semantics, and durability arrives per statement instead of per session. Read only statements open no transaction. Closing a database with a transaction still open rolls it back.

A transaction snapshots what rollback needs beyond pages: the `BTree` struct's root page, row count, and freelist fields, plus the pager's page count. Rollback restores the file from the journal using the same routine as crash recovery (D5), restores the snapshot, and invalidates the page cache, so the next access reloads the restored bytes. One restore routine serves both paths, on purpose.

A statement that fails inside an explicit transaction does not end the transaction; the caller chooses COMMIT or ROLLBACK. The pre existing failure atomicity guarantees (splits reserve their pages before mutating) are unchanged.

### D5. Recovery at open

The pager retains the database filename from this phase and, during open, checks for the journal before any page is read. If a journal is present and valid by D2's checks, the pager replays it: each before image is written back to its page, the file is truncated to the recorded original page count, the database is flushed and synced, and the journal is deleted. If the journal is present but invalid (bad magic, zero count, checksum mismatch, an out of range page), it is deleted and the database is opened untouched. That is safe by D3's construction: the database file is never written before the journal covering those writes is finalized, so an unfinalized journal can only accompany an unmodified database. Recovery runs before B-tree validation, which then audits the restored file exactly as it audits any other.

### D6. fsync, and the honest limits of the durability claim

The pager gains a sync operation: `fflush` plus `fsync` on the file descriptor, and a directory sync for journal creation and deletion. These are POSIX facilities; on platforms without them the sync degrades to `fflush` alone and the durability guarantee is explicitly scoped to POSIX builds, which is what CI runs. The design does not claim more than the hardware contract SQLite itself documents: `fsync` is trusted to mean the bytes are on stable storage, and storage that lies about that defeats any engine.

### D7. What this phase does not do

No concurrency or locking between processes, no savepoints, no WAL mode, no format version change, and no variable length records; the format v2 question stays open for a later phase, recorded since Phase 3. Multi row write predicates, deferred in Phase 4 because a multi row mutation without atomicity can half happen, become safe the moment D3 and D4 land, and are included as this phase's final step rather than a new phase.

## Invariants the implementation must prove

1. BEGIN, changes, ROLLBACK: the visible state (scan, size, finds) and the on disk state are exactly the pre transaction state, including after splits, merges, and updates inside the transaction, and the database reopens clean.
2. BEGIN, changes, COMMIT: the changes survive close and reopen.
3. A single statement outside BEGIN is atomic and durable: after it reports success, a crash cannot leave half of it behind.
4. A crash mid transaction (journal present, database untouched) recovers to the pre transaction state on the next open.
5. A crash mid commit (journal finalized, some database pages new) recovers to exactly one of the two states: recovery restores the old state while the journal exists; once the journal is deleted the new state is complete. No third outcome exists.
6. Nested BEGIN and COMMIT or ROLLBACK with no active transaction are clean errors that change nothing.
7. A rollback restores row count and freelist exactly: a rolled back insert consumes no id space permanently, a rolled back delete's pages return to the tree, and the file's page accounting validates.
8. An invalid or unfinished journal is removed without touching the database, and the database opens normally.
9. No journal file survives a successful commit, rollback, close, or recovery.

## Implementation plan

1. Pager foundations: retain the filename, dirty page tracking, the sync operations, and journal creation, append, and finalization. The read accessor bypass lands here too, with the mutation path audit.
2. Transaction machinery: begin, commit, and rollback across pager and B-tree, the struct snapshot, cache invalidation, autocommit wrapping in the table layer, and recovery at open.
3. Grammar and shell: BEGIN, COMMIT, ROLLBACK end to end, with the transaction state errors.
4. Crash testing: a subprocess test that kills the shell mid transaction and verifies recovery on the next open, hand constructed journals for the mid commit and invalid journal cases (the format in D2 is specified exactly so a test can forge one), and rollback tests over splits, merges, and updates.
5. Multi row write predicates: DELETE and UPDATE accept username and email predicates, executed inside the statement's transaction.
6. Documentation: the journal format joins the file format document, the architecture document's durability sections are rewritten to describe what now exists, the README states transactions plainly, the benchmark wraps its load in one transaction, and this design is marked implemented.

## Risks and open questions

- The single choke point claim (D3) is the load bearing assumption. If any code path mutates a page obtained read only, journaling misses it and atomicity has a hole. The mitigation is the audit in step 1 plus the crash tests in step 4, which fail loudly if a before image is missing.
- Per statement autocommit makes every statement pay the commit syncs. That is the honest price of durability, and it is what SQLite charges too; bulk work belongs inside an explicit BEGIN, which the documentation must say.
- Directory sync and file truncation are the two least portable operations used. Both sit behind the pager's platform guard, and the degraded behavior is documented rather than silent.

## Implementation notes

Three details were settled by the code and the tests rather than by this document, and are recorded here so the design matches what shipped:

- **Baseline flush at BEGIN.** A transaction can begin while earlier work still sits unflushed in the page cache (a brand new database is the sharp case: its metadata and root pages exist only in memory). Beginning a transaction therefore flushes the loaded pages first, so the file on disk is exactly the baseline the journal's original page count describes. Without it, rollback restored a page count the file had never had.
- **Rollback mechanics.** An explicit rollback reaches the restore routine with an unfinalized journal, which the routine correctly treats as nothing to replay; the rollback itself is carried by discarding the page cache and restoring the B-tree struct snapshot. The replay path does its real work after a crash mid commit and after a failed commit, where the journal is finalized and database pages may already be written. Both paths run the same routine, as D4 intended.
- **Durable commits are priced honestly.** A commit costs several `fsync` operations (measured at about 10 ms per write and sync on the development VM's storage), so bulk loads belong inside one explicit transaction. The scale tests and the benchmark were restructured to do exactly that, which is also the guidance the README gives users.
