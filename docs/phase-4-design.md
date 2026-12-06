# Phase 4 Design: A Real SQL Surface, DELETE, and Page Reuse

**Status:** Implemented and merged in Phase 4. This document remains as the design record the implementation was built and reviewed against.
**Date:** 2026-12-06
**Depends on:** `docs/assessment.md` (Phase 1), Phase 2 completion, `docs/phase-3-design.md` (implemented).
**Format impact:** Two previously zero fields in the metadata page gain meaning (freelist head and count). Format version stays 1; see D4 for the compatibility reasoning.

## Purpose

Phase 3 made the storage engine grow. Phase 4 makes the database usable as a database: a real parser instead of pattern matching, two new verbs (DELETE and UPDATE), a third predicate form for SELECT, and page reuse, because a database that can only grow its file even as rows are deleted is not finished. DELETE is also the missing half of the Phase 3 design: the freelist was deferred there precisely because nothing could free a page until DELETE existed.

## Current state, verified against the code

- The parser (`src/parser.c`, 179 lines) is `sscanf` pattern matching. Each statement form exists in an upper case and a lower case variant, enumerated by hand. Mixed case, extra whitespace, or a trailing semicolon fails. There is no tokenizer and no string literal syntax.
- The grammar is INSERT (two forms, one legacy), SELECT all, and SELECT by id. `Statement` carries a `Row` and a `where_id`; there is no way to express a text predicate or a second verb.
- There is no delete path at any layer. Pages are append only; the validator requires every page in the file to be reachable from the root, so a freed page would read as corruption today.
- The validator rejects empty non root leaves, so removing the last row of a leaf is inseparable from removing the leaf itself.
- UPDATE needs no storage surgery: cells are fixed size and the key never changes, so an update is a located cell rewrite.

## References

- SQLite, DELETE documentation (sqlite.org/lang_delete.html): the grammar this design subsets, and the behavior when WHERE is present or absent.
- SQLite, Database File Format, the free page list (sqlite.org/fileformat2.html, sections 1.3.8 and the freelist description): the file header stores the first freelist trunk page and the total freelist count; trunk pages hold an array of free page numbers. D4 adopts the header fields and simplifies the page structure, with the difference and the reason stated.
- CMU 15-445/645, Tree Indexes notes (the Phase 3 reference): deletion in a B+ tree maintains balance by redistributing or merging underfull nodes. D3 adopts exactly that, with one precision about how the floor interacts with this engine's insert split distributions.

## Decisions

### D1. A tokenizer and recursive descent parser replace pattern matching

Tokens: keywords (matched case insensitively), identifiers, integers, string literals in single quotes with a doubled quote as the escape, and the punctuation `( ) , = ; *`. One statement per input, optional trailing semicolon, flexible whitespace. The accepted grammar, stated exactly:

- `INSERT INTO users VALUES (<int>, '<text>', '<text>')`, plus the two insert forms the current shell accepts, kept working unchanged (the legacy short form included; removing it would break existing shell transcripts for no benefit).
- `SELECT * FROM users` and `SELECT * FROM users WHERE <predicate>`, where a predicate is `id = <int>`, `username = '<text>'`, or `email = '<text>'`.
- `DELETE FROM users WHERE id = <int>`. The WHERE clause is required in this phase, a deliberate safety choice: SQLite permits an unqualified DELETE that empties the table, and an educational shell should not make that one typo away.
- `UPDATE users SET <assignments> WHERE id = <int>`, where assignments set `username` and/or `email` to text literals.

The rewrite is behavior preserving first: characterization tests pin the current accepted and rejected inputs before the parser is replaced, and the existing parser and shell tests stay green throughout.

### D2. DELETE removes one row by id, and maintains separators

A new `btree_delete` descends to the leaf, removes the cell, and decrements the row count. Removing a row can lower the maximum key of a subtree, so the separator maintenance mirrors the insert path: if the removed key was the leaf's maximum, the new maximum is written into the parent's separator cell, climbing the rightmost spine exactly as `update_parent_separator` does for inserts. Deleting a missing id reports row not found and changes nothing.

### D3. Deletion maintains occupancy: redistribute, merge, collapse

Deleting a row can underflow its leaf, and underflow is repaired on the spot, the way the references teach. The floors: a non root leaf holds at least 7 rows (half of 13, rounded up); a non root internal node holds at least 256 children. When a delete drops a node below its floor, the delete first tries to redistribute from an adjacent sibling under the same parent that can spare a row or a child subtree. If no sibling can spare, the node merges with a sibling: the combined contents are rewritten into one node, the other page is freed (D4), and the parent loses an entry, which can underflow the parent in turn, so the repair cascades up the same recorded path the insert splits climb. When the root is left with a single child, the root absorbs the child's contents into the root page and frees the child page, the mirror image of root growth in Phase 3, so the root page number never changes (the Phase 3 invariant D2 holds in both directions). When a leaf empties completely it is simply the extreme case of the same machinery: it merges away or is unlinked.

One precision, stated plainly so the design never overclaims: the half full floor is a delete path guarantee, not a file validity condition. Insert splits at the edges deliberately produce 13/1 distributions (append friendly, pinned by tests since Phase 2), so a tree built by inserts alone can hold a leaf below the floor, and the validator does not reject it. What deletion guarantees is local and exact: a delete never leaves its own neighborhood below the floor, empty structure is always removed, and occupancy damage is repaired where it happens instead of accumulating. The alternative, claiming a global invariant the insert path does not keep, would be a lie in the documentation.

Separator and parent bookkeeping during redistribution and merging reuses the Phase 3 machinery: children are collected into an array, nodes are rewritten from arrays, and every separator is recomputed as a subtree maximum, so there is exactly one place in the codebase that knows how a node is laid out.

### D4. A freelist in the metadata page, SQLite shaped and simplified

The metadata page uses two fields that are zero in every existing database: offset 16 stores the first free page number (zero when empty), offset 20 stores the free page count. Each free page stores the next free page number in its first four bytes. Allocation pops the head of the list before appending a new page, so delete and insert cycles reach a steady file size.

Format version stays 1. The reasoning: the bytes were defined as zero and ignored by every reader, so an older database is a new database with an empty freelist, and nothing about existing pages changes meaning. SQLite's trunk pages exist to record many freed pages compactly after mass frees; at this engine's scale a chain is O(1) per allocation, simpler to validate, and sufficient. The trunk design is the recorded upgrade path if profiling ever argues for it.

### D5. The validator accounts for every page exactly once

Every page from 1 to the file's page count must be either reachable from the root exactly once, or on the freelist exactly once. The validator walks the freelist chain checking bounds, the stored count against the walked count, and that no page appears in both sets or in neither, and that the chain has no cycles. A page that is both free and reachable, a count mismatch, or a cycle is corruption, rejected at open like every other structural fault.

### D6. UPDATE is an in place rewrite, and the key cannot change

`UPDATE` locates the row by id and rewrites the username and/or email in its cell. Fixed size cells and an unchanged key mean no separator, structure, or count impact. Setting `id` is a syntax error by design: changing a primary key is a delete plus an insert, and the grammar should say so rather than imply otherwise.

DELETE and UPDATE accept only the id predicate in this phase, also by design. A text predicate can match many rows, and a multi row mutation that fails halfway leaves the table in a state nobody chose. Single row operations keep failure semantics exact: the operation happened completely or not at all. Multi row predicates belong with transactions, which are Phase 5, where the atomicity exists to make them safe. SELECT keeps its text predicates (D7) because a read cannot half happen.

### D7. Text predicates are scan filters, and the docs will say so

`WHERE username = ...` and `WHERE email = ...` filter through the scan cursor. There is no index on those columns, so these predicates cost a full scan; `docs/architecture.md` will state that plainly next to the grammar, the same honesty standard as the rest of the documentation. Result order remains key order.

## Invariants

1. After any sequence of inserts, updates, and deletes, the database reopens, validates, and reports the exact row count a simple model predicts.
2. A deleted id is not findable, and every remaining row keeps its exact contents and key order.
3. Delete and insert cycles reuse pages: when deletes free at least as many pages as inserts consume, the file's page count does not grow.
4. Deleting every row returns the tree to a single root leaf; the database still opens, validates, and accepts new inserts.
5. Deleting or updating a missing id changes nothing and reports row not found.
6. UPDATE changes only the named fields; id, key order, and row count are untouched.
7. A corrupt freelist (cycle, count mismatch, out of range head, a page both free and reachable) is rejected at open.
8. A delete that underflows a node leaves that node's neighborhood at or above the occupancy floor, or removes the node: after deleting half the rows of a full tree in any order, no reachable non root leaf is empty, and the file's page count reflects the merges, not the historical peak.

## Implementation plan

Small commits on a branch, each verified with the full suite and the sanitizer suite before it moves, merged by pull request with a regular merge.

1. Characterization tests for the current parser, then the tokenizer and recursive descent parser carrying exactly the existing grammar. No behavior change.
2. UPDATE end to end: grammar, `table_update` over a located cell rewrite, shell output, parser and database tests.
3. DELETE storage, in two commits because its halves fail differently. First leaf deletion: row removal, separator maintenance, leaf redistribution and merging, parent entry removal. Then the cascade: internal node redistribution and merging, root absorption, the freelist, and the validator's page accounting.
4. DELETE grammar and shell wiring, with shell transcript tests.
5. SELECT text predicates through the scan cursor.
6. Mixed workload tests: a randomized model test interleaving inserts, deletes, and updates against a simple model (deterministic seed), a steady state page reuse test, a delete everything test, and freelist corruption tests.
7. Documentation: README, architecture, file format, and the project skill describe the new grammar, the freelist fields, and the occupancy rule from D3 stated with its exact scope. The Phase 4 design is marked implemented, as Phase 3's was.

## Risks

- Root absorption must update the parent pointers of the absorbed node's children, the same failure class as root growth in Phase 3. The validator checks every parent pointer on open, and the delete everything test exercises absorption repeatedly, so a miss fails loudly.
- A merge cascade touches every level of the tree in one operation, and a separator recomputed from the wrong subtree misroutes searches without breaking any single page. The guards are the ones Phase 3 established: nodes are only ever rewritten from collected child arrays with separators recomputed as subtree maxima, and the randomized model test reopens and fully scans after mixed delete workloads, so drift has nowhere to hide.
- Freeing a page that is still reachable, or freeing one twice, corrupts silently until the next open. The exactly once accounting in D5 is the guard, and the randomized model test reopens the database so validation runs against the result.
- Separator drift after deleting a leaf maximum would misroute later lookups without failing any single delete. Ordered scans and sampled finds after targeted deletes in step 6 exist to catch exactly this.
- A parser rewrite can quietly change what the shell accepts. Characterization tests land before the replacement (step 1) for that reason.
