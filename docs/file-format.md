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

The journal is created when a transaction begins, after the loaded pages are flushed so the file matches the baseline the journal protects. Before images are appended as pages are first handed out for mutation. The commit sequence syncs the journal with the entry count still zero, writes the true count and checksum and syncs again, writes the dirty database pages, syncs the database, and deletes the journal; the deletion is the commit point.

At open, before any page is read, a present journal is checked: magic and version must match, the entry count must be nonzero, every entry's page number must be below the original page count, and the checksum must recompute exactly. A valid journal is replayed (before images written back, the file truncated to the original page count, synced, journal deleted). An invalid or unfinished journal is deleted and the database opened untouched, which is safe because database pages are never written before the journal covering them is finalized.

## Durability

Commits follow the protocol above with POSIX `fsync` on the journal, the database file, and the containing directory, so a reported commit survives a process crash or power loss to the extent the storage stack honors `fsync`. The guarantee is claimed for POSIX builds; other platforms fall back to `fflush` only. The journal protects against interrupted writes, not against media corruption that damages both the database and its journal.
