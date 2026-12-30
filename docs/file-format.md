# sqlite-c File Format Specification

**Status:** Describes the current implementation on the audited main branch. This is not a compatibility promise. The format is private to sqlite-c and is not SQLite compatible.

## General properties

- Page size: 4096 bytes.
- Page numbers: zero based.
- Page zero: metadata.
- Pages one and above: B tree nodes.
- Maximum page count: 10,000, including page zero. This is an implementation limit, not a format field, so raising it does not change the format.
- Integer encoding: unsigned 32 bit little endian for persisted IDs, pointers, counts, and metadata values.
- Allocation: freed pages join a freelist chained through the metadata page and are reused before the file grows.
- Format version: 1.

The pager loads and flushes complete pages. It does not provide page level checksums or versioning. Crash protection lives in the rollback journal, a sidecar file described below, not in the database file itself.

## Metadata page (page 0)

| Offset | Size | Field | Meaning |
| --- | ---: | --- | --- |
| 0 | 4 | Magic | 0x53514c43 |
| 4 | 4 | Format version | 1 |
| 8 | 4 | Root page | B tree root page number |
| 12 | 4 | Row count | Number of stored rows |
| 16 | 4 | Freelist head | First free page number, zero when the list is empty |
| 20 | 4 | Freelist count | Number of free pages |

The remaining bytes are currently unused and initialized to zero for a new database.

A free page stores the next free page number in its first four bytes, zero at the end of the chain. The rest of a free page is zeroed when the page is freed.

A new database starts with root page 1, containing an empty leaf.

## Common B tree node header

| Offset | Size | Field |
| --- | ---: | --- |
| 0 | 1 | Node type: 1 leaf, 2 internal |
| 1 | 3 | Unused padding |
| 4 | 4 | Parent page number |
| 8 | 4 | Cell count |

The parent page number is zero for the root. Page number zero is reserved for metadata and is also used as the null page pointer.

## Leaf node layout

Leaf nodes use a 16 byte header. Offset 12 stores the next leaf page number. Zero means there is no next leaf.

Cells begin at offset 16. Each cell is one fixed size row:

| Cell offset | Size | Field |
| --- | ---: | --- |
| 0 | 4 | ID, unsigned 32 bit little endian |
| 4 | 33 | Username bytes, including terminator |
| 37 | 256 | Email bytes, including terminator |

Each row cell occupies 293 bytes. With a 16 byte header, a 4096 byte page holds at most 13 rows.

IDs are accepted by the table API as positive C `int` values. The B tree stores their 32 bit representation. Persisted rows are deserialized into the fixed width username and email buffers, with the final byte of each buffer forced to a null terminator.

## Internal node layout

Internal nodes also use a 16 byte header. Offset 12 stores the rightmost child page number.

Cells begin at offset 16. Each cell is 8 bytes:

| Cell offset | Size | Field |
| --- | ---: | --- |
| 0 | 4 | Child page number |
| 4 | 4 | Separator key |

A separator key is the maximum key stored in the child referenced by that cell. The rightmost child has no separator cell of its own.

The page layout can physically hold up to 510 cells. Internal nodes split when full, so the tree grows to any depth; the format itself sets no depth limit.

## Tree invariants checked on open

The current validator checks, among other things:

- The root points to an existing non metadata page.
- Every referenced node has the expected parent page.
- Node types and cell counts are within supported bounds.
- Leaf keys are positive, within the supported signed integer range, and strictly increasing.
- Internal child key ranges are ordered.
- Stored separators equal the maximum key in the child to their left.
- Leaf next pointers match the in order traversal of the tree.
- Every allocated non metadata page is either reachable from the root exactly once or on the freelist exactly once. The freelist chain stays within the file, has no cycles, and its walked length equals the stored freelist count.
- The number of rows found equals the metadata row count.

These checks do not make the format self repairing and do not guarantee detection of every possible corruption pattern.

## Rollback journal

A transaction writes a journal file next to the database, named by appending `-journal` to the database filename. The database format does not change; the journal is a sidecar and format version stays 1.

Header, 32 bytes, all integers unsigned 32 bit little endian: magic `0x4A4E4C31` at offset 0, journal format version 1 at offset 4, the original database page count at offset 8, the entry count at offset 12 (zero until the journal is finalized), and a checksum at offset 16. Each entry follows the header: a page number, then that page's full 4096 byte before image. The checksum is FNV-1a 32 bit over the original page count, the entry count, and each entry's page number and image bytes, in file order.

The journal is created when a transaction begins, after the loaded pages are flushed so the file matches the baseline the journal protects. The initial header (`entry_count = 0`) is written and flushed with `fflush` (not `fsync`), and the containing directory is synced. Before images are appended as pages are first handed out for mutation. The commit sequence syncs the journal with the entry count still zero, writes the true count and checksum and syncs again, writes the dirty database pages, syncs the database, deletes the journal (the commit point), and syncs the containing directory.

At open, before any page is read, a present journal is checked: magic and version must match, the entry count must be nonzero, every entry's page number must be below the original page count, and the checksum must recompute exactly. A valid journal is replayed (before images written back, the file truncated to the original page count, synced, journal deleted). An invalid or unfinished journal is deleted and the database opened untouched, which is safe because database pages are never written before the journal covering them is finalized.

## Commit sequence sync audit

A commit originally performed six POSIX `fsync` calls across `pager_txn_begin`, `pager_txn_finalize_journal`, and `pager_txn_commit_finish`. Auditing each sync against the crash and power-loss failure it prevents leaves five `fsync` calls and removes one redundant `fsync` (the initial unfinalized header sync in `pager_txn_begin`), with no change to the journal format or recovery rules.

| # | Location | Target | Failure prevented | Decision |
| --- | --- | --- | --- | --- |
| 1 | `pager_txn_begin` | Journal fd (`entry_count = 0`) | Persisting the initial 32-byte header before the journal directory sync. | **Removed `fsync` (kept `fflush`).** See proof below. |
| 2 | `pager_txn_begin` | Containing directory | Dirty database pages written by `pager_flush_dirty` reaching stable storage before the directory entry for `<db>-journal` is durable. On POSIX, `fsync` on the journal fd does not persist its directory entry, so power loss could leave a torn database with no visible journal to roll back. | **Kept.** |
| 3 | `pager_txn_finalize_journal` (before header rewrite) | Journal fd (all entries + initial header) | Reordering the finalized header (`entry_count > 0`, checksum) ahead of unpersisted or torn entry payloads. Without this barrier, a power loss could leave a finalized header referencing incomplete entries; because the checksum is a 32-bit non-cryptographic FNV-1a hash, checksum verification alone does not rule out a collision replaying corrupted bytes over an untouched database. | **Kept.** |
| 4 | `pager_txn_finalize_journal` (after header rewrite) | Journal fd (finalized header) | Write-ahead violation: dirty database pages written by `pager_flush_dirty` reaching stable storage while the journal header on disk still has `entry_count = 0`. On recovery, `restore_from_journal` would treat the journal as unfinished, delete it, and open a torn database. | **Kept.** |
| 5 | `pager_txn_commit_finish` | Database fd | The `remove()` of `<db>-journal` reaching stable storage before all dirty database pages (including page 0 metadata) are durable, resulting in a torn database or a silently lost commit with no journal left to replay. | **Kept.** |
| 6 | `pager_txn_commit_finish` | Containing directory | Power loss after `COMMIT` returns success while the journal unlink is still only in the directory cache. On reopen, the still-visible finalized journal would be replayed over the committed database, silently reverting a reported commit. | **Kept.** |

### Proof for removing sync #1 (`fsync` in `pager_txn_begin`)

Sync #1 ran on the journal fd immediately after writing the 32-byte header with `entry_count = 0`, before sync #2 synced the parent directory.

1. **Before `pager_txn_finalize_journal` completes, the database file is unmodified.** No database page is written until `pager_flush_dirty`, which runs after sync #4.
2. **Every crash state produced without sync #1 is discarded identically by `restore_from_journal`.** If power fails after sync #2 persists the directory entry but before sync #3 runs, a POSIX filesystem that orders data before metadata or zero-fills newly allocated blocks (e.g. ext4 `data=ordered`, btrfs, XFS, APFS) leaves either a 0-byte journal, a partial/zeroed header, or the 32-byte header with `entry_count = 0` (optionally followed by appended, unfinalized entries). `restore_from_journal` rejects short reads, bad magic, bad version, and `entry_count == 0`, deletes the journal, and opens the untouched database.
3. **Sync #3 covers the same fd before the header becomes authoritative.** The first `sync_stream` in `pager_txn_finalize_journal` calls `fflush` and `fsync` on the exact same `pager->journal_file` descriptor before offset 0 is rewritten with a nonzero `entry_count` and checksum. That guarantees the initial header bytes and all appended before-image entries are durable before the journal can ever be treated as valid.
4. **Why `fflush` stays.** Keeping `fflush(journal)` pushes the 32-byte header out of the stdio buffer into the OS page cache before `sync_parent_directory`, keeping the initial file state consistent on process crashes without paying an `fsync`.
5. **No pre-existing valid journal is exposed.** In single-connection operation, `restore_from_journal` removes any prior journal during `pager_open`, `pager_txn_rollback` removes it on rollback, and `pager_txn_commit_finish` keeps `txn_active` set (blocking a new `pager_txn_begin`) if `remove` fails.

## Durability

Commits follow the protocol above with five POSIX `fsync` calls (journal before finalizing, journal after finalizing, database file, and containing directory on journal creation and deletion), so a reported commit survives a process crash or power loss to the extent the storage stack honors `fsync`. The guarantee is claimed for POSIX builds; other platforms fall back to `fflush` only. The journal protects against interrupted writes, not against media corruption that damages both the database and its journal.
