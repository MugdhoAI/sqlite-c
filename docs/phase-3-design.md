# Phase 3 Design: Multi-Level B-Tree and Page Allocation

**Status:** Implemented and merged in Phase 3. This document remains as the design record the implementation was built and reviewed against.
**Date:** 2026-12-06
**Depends on:** `docs/assessment.md` (Phase 1), Phase 2 completion.
**Format impact:** None. The on-disk format does not change; format version stays 1.

## Purpose

Remove the two structural ceilings of the current engine: the tree that cannot grow past one internal root, and the 100 page storage limit. After this phase the B-tree grows through multiple internal levels, page allocation is dynamic, and the practical capacity rises from 1,274 rows to well over 100,000 rows, with every new behavior proven by tests.

Out of scope, deliberately: DELETE and page reuse (nothing can free a page until DELETE exists, which is Phase 4), transactions (Phase 5), and any new SQL.

## References

Designs are grounded in published, proven work, not invented:

- **SQLite, Database File Format** (sqlite.org/fileformat2.html): interior b-tree pages hold N keys with N+1 child pointers, the rightmost pointer stored in the page header, the same layout this codebase already uses. Its freelist design (trunk pages listing free leaf pages, counts in the file header) is the reference for page reuse when Phase 4 makes reuse possible; Phase 3 does not build it, because nothing can free a page yet.
- **CMU 15-445/645, Tree Indexes lecture notes** (15445.courses.cs.cmu.edu): a B+ tree is perfectly balanced, every leaf sits at the same depth, and every non-root node is at least half full. Insertion splits a full leaf by redistributing entries evenly and promoting a separator to the parent; an internal node split pushes a separator up one level; splits propagate only along the single root-to-leaf path being inserted into, so the tree grows taller by exactly one level at a time, at the root.
- **This codebase's own assessment** (`docs/assessment.md`): the verified layout, the separator convention, and risk R1 (split failure atomicity), which this design closes.

One deliberate deviation from the textbook: sqlite-c separators are the **maximum key of the left child**, not the first key of the right child copied up. The format already works this way, existing databases depend on it, and the validator enforces it. Phase 3 preserves this convention at every level; when an internal node splits, the new parent entry for the left half takes its separator from the maximum key of the left half's subtree, exactly as `internal_insert` already computes it today.

## Design decisions

### D1. Dynamic pager cache, page limit raised to 10,000

The pager holds a fixed array of 100 page pointers; that array is the real capacity limit. Replace it with a dynamically grown pointer array (capacity doubles on growth, pages stay lazily loaded). `TABLE_MAX_PAGES` becomes 10,000 pages, about 40 MB of file, chosen as a round, documented bound that keeps validation memory trivial while lifting capacity by two orders of magnitude. The limit remains an implementation limit, not a format field, so no format change is needed.

### D2. The root page never moves

Today the first split keeps the root on its original page by copying the old root into a new child page. Generalize that trick to every root split, leaf or internal: copy the root page into a freshly allocated page, update the parent pointer of every child of the copied page to point at the copy, then rewrite the original root page as an internal node with exactly those two children. The metadata's root page number stays valid for the life of the database, and the tree grows taller by one level, at the root only, as the references prescribe.

### D3. Recursive splits along one path

Insertion descends to the leaf as today. A split returns the new right sibling to the caller level, which inserts the (left, right) pair into the parent; if the parent overflows (511 children), it splits the same way, up to the root. Internal splits redistribute children evenly (255/256), keep separator semantics from the references above, and fix the parent pointers of every moved child. Only the insertion path is touched; no tree-wide rebalancing exists or is needed.

### D4. Failure-atomic splits (closes R1)

A split is performed in two phases. First, **reserve**: compute the tree height, take the worst case page need (one new page per level on the path, plus one for a possible root copy), and allocate every needed page before any page content changes. If the reservation cannot be satisfied within the page limit, the insert fails with `BTREE_TABLE_FULL` and the tree is untouched. Second, **rewrite**: perform the splits using only the reserved pages, so no allocation can fail mid-split. The remaining theoretical failure, memory exhaustion inside the pager while loading an already reserved page, is documented as out of scope for this phase; the page-exhaustion case, the only realistic one, is fully atomic and gets a regression test.

### D5. A validator for any depth

The current validator rejects any internal node that is not the root and sizes its bookkeeping arrays by the compile-time page limit. The new validator walks any depth, records the depth of the first leaf and requires every other leaf at the same depth (the balance invariant from the references), checks non-root nodes are non-empty, and keeps every existing check: parent pointers, key ordering, separator equals left child's maximum, leaf chain order, full reachability, and the metadata row count. Bookkeeping is allocated for the actual page count of the file being opened.

### D6. Delete the in-memory row copy; read through a cursor

The table API keeps a second, in-memory copy of every row: a fixed array of 1,300 rows today, maintained in sorted order with an O(n) shift on every insert, and listed as risk R4 in the assessment because every future write operation must keep two representations consistent. At the new scale the copy would hold over 100,000 rows and bulk loading stays quadratic even with lazy sorting. The copy is the weakest part of the current architecture, and the engines this project is compared against carry the same crutch.

Phase 3 removes it. The B-tree becomes the only representation of the rows, which is what its design already assumes: point lookups already bypass the copy today. In its place the table API exposes a scan cursor over the leaf chain: open a scan, read the current row, advance, close. `table_size` answers from the B-tree's row count. `table_row_at` is removed, and its callers (the shell's print loop and the tests) migrate to the cursor. Consequences, all favorable: inserts stop paying the array shift, opening a database no longer loads every row into memory, memory use stops scaling with the row count, and R4 is closed by construction rather than by discipline.

### D7. Variable-length records: a format v2 decision, deferred on purpose

The strongest engines store variable-length cells with a cell pointer array and in-page free space management; our fixed 293 byte cells waste most of a page on short values and cap a leaf at 13 rows. Adopting that layout is a format change: it invalidates every existing database and would double the risk of this phase, whose subject is tree growth, not record layout. The decision is recorded explicitly so it reads as a choice, not an omission: fixed cells stay for format version 1, and variable-length records are evaluated as the format v2 question at the start of Phase 4, alongside DELETE and page reuse, where record layout changes belong.

## Invariants the implementation must hold

1. Every leaf is at the same depth.
2. Every non-root node holds at least one cell; leaves hold at most 13 rows, internal nodes at most 510 cells (511 children).
3. Every separator equals the maximum key of the child to its left.
4. The leaf chain visits every leaf exactly once, in key order.
5. Every allocated page except page 0 is reachable from the root; the root is always the page named in the metadata.
6. The metadata row count equals the number of rows stored in leaves.
7. A failed insert leaves the tree byte-identical in structure: same pages, same counts, and the database still opens and validates.
8. The B-tree is the only representation of the stored rows; no second in-memory copy exists to drift out of sync.

## Compatibility

Existing databases keep working. The node layouts, the metadata layout, and format version 1 are unchanged; a database written by v0.1.0 opens under the new code and can grow past the old limits. The file format document gains one note: the page limit is an implementation limit and is now 10,000.

## Implementation plan (branch, small commits, PR to merge)

1. Dynamic pager cache (D1 without the limit change), pager tests extended.
2. Page limit 10,000; the two page-limit tests updated to the new bound.
3. Cursor-based table reads (D6): the row copy is deleted, `table_row_at` is removed, the shell and tests migrate to scan cursors.
4. Generalized validator (D5), still against two-level trees, corruption suite extended.
5. Internal node splitting and root growth (D2, D3), with the reservation phase (D4).
6. Scale tests: 20,000 rows inserted ascending, descending, and mixed, verified ordered and findable across reopen (this forces three levels: the third level appears once the root would need a 511th child, above 6,630 rows). A capacity test at the new scale. The R1 regression test: fill the database so the next split cannot reserve its pages, assert the insert reports table full and the database reopens with every prior row intact. And a model-based randomized test: a deterministic seed drives tens of thousands of inserts in random order while a simple sorted in-memory model tracks the expected contents; the tree's full scan and sampled lookups must match the model exactly. This is the testing bar the serious engines set, and it is cheap to build now that reads go through a cursor.
7. Documentation: architecture and file format notes updated in the same change set, README capacity statements corrected, benchmark run at the new scale.

## Risks

- The root-copy step for an internal root must update every grandchild's parent pointer; a miss corrupts silently until the next open. The scale tests reopen the database, which runs the full validator, so a miss fails loudly in tests.
- Deleting the row copy touches every reader of the table API. The migration is mechanical (the shell's print loop and the test suite), and the suite's existing ordered-read assertions become cursor assertions with the same expected values, so coverage is preserved through the change.
- Open-time validation is O(pages); at 10,000 pages it stays trivial, but this is recorded as the known cost that a future phase may need to revisit if the limit rises again.
