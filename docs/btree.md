# How the B-tree works

This document teaches the storage engine's central structure. It assumes you have read the README's architecture overview; the byte layouts it refers to are specified in docs/file-format.md, and the numbers used throughout (page size 4096, header 16 bytes, row cell 293 bytes) are the implementation's real constants.

## 1. A page is a node

Every page after page 0 is one B-tree node. A node is either a **leaf**, holding rows, or **internal**, holding routing information. Both share a 16 byte header: a type byte at offset 0, the parent page number at offset 4, and the cell count at offset 8. Offset 12 differs: a leaf stores the next leaf's page number there, an internal node stores its rightmost child.

A leaf cell is one whole row: a 4 byte id, 33 bytes of username, 256 bytes of email, 293 bytes in total. A leaf therefore holds at most (4096 - 16) / 293 = **13 rows**.

An internal cell is 8 bytes: a child page number and a separator key, where the separator is the largest key stored in that child. An internal node holds at most (4096 - 16) / 8 = **510 cells**, which means 511 children, the 511th being the rightmost child at offset 12, which has no separator of its own.

```text
internal node                          leaf node
+-----------------------------+        +-----------------------------+
| hdr | sep cells (8 bytes)   |        | hdr | row cells (293 bytes) |
|     | child 7 -> keys <= 40 |        |     | id 41 | 'dana' | ...    |
|     | child 9 -> keys <= 90 |        |     | id 55 | 'eli'  | ...    |
|     | rightmost child 12    |        |     | next leaf -> page 14      |
+-----------------------------+        +-----------------------------+
```

One page number is special: the **root**. The metadata page stores it, a new database starts with root page 1, and the root page number never changes for the life of the file. Section 4 explains how the tree grows without moving it.

## 2. A lookup, step by step

`table_find` for id 55 in the tree above:

1. Read the root page number from the metadata page and load that page.
2. The root is internal. Binary search its separators for the first separator greater than or equal to 55: 40 is too small, 90 qualifies, so descend into child 9. (A key larger than every separator goes to the rightmost child.)
3. Child 9 is a leaf. Binary search its 13 or fewer cells for id 55 and copy the row out.

That is the whole read path: one page per tree level, binary search within each page. Point lookups never copy rows during the descent; the cursor reads the cell in place. A full scan does something cheaper still: it descends once to the leftmost leaf, then follows the leaf chain at offset 12 from leaf to leaf, never touching internal nodes again.

## 3. Insert, and the leaf split

Rows land in leaves, in key order. Insert id 58 into a leaf that already holds 13 rows and the leaf must split:

1. Before anything changes, the insert **reserves** every page the split cascade could need (the new leaf, and room for ancestors to split all the way up). If the file cannot provide them, the insert fails with the tree untouched. This preflight exists because a split that succeeds in a leaf and then fails in a full parent would leave an unreferenced page behind; the reservation makes splits failure atomic.
2. The 14 rows are divided: the existing leaf keeps the first 7, a new leaf takes the last 7, and the leaf chain is relinked (the new leaf inherits the old leaf's next pointer).
3. The parent gains a cell: the new child, with a separator equal to the largest key remaining in the original leaf. If the split leaf was on the right edge of its parent, the ancestors' separators are updated up the whole rightmost spine, not just one level.

Inserting in ascending order therefore leaves a trail of half full leaves on the right edge (7 rows each), which is why the measured capacity, 129,480 rows, is below the dense packing figure of 13 rows per leaf.

## 4. Internal splits, and the root that never moves

When a parent is itself full (510 cells), it splits too: its cells divide between two internal nodes, the middle separator is promoted into the grandparent, and the children's parent pointers are updated. This cascades up as far as the reservation in section 3 allowed for.

The root is the one node that cannot gain a sibling, because the metadata page points at it. So when the root must split, it splits **in place**:

- A root **leaf** that splits: its contents are copied to a newly allocated page, and the root page is rewritten as an internal node with two children.
- A root **internal** node that splits: two new pages take its divided cells, and the root page is rewritten holding just the promoted middle separator and the two children.

Either way the root keeps its page number, and opening the database stays trivial: read the metadata, go to the root.

## 5. Delete: floors, redistribution, merging

Deletion is the mirror discipline, and it maintains a guarantee insertion does not: **occupancy floors**. A non root leaf holds at least 7 rows and a non root internal node at least 256 children at the end of any delete. When removing a row drops a node below its floor, the delete repairs it before returning:

1. **Redistribute**: if an adjacent sibling holds more than the floor, rows (or child subtrees, for internal nodes) move across, and the parent's separator is updated. No page is freed.
2. **Merge**: if both siblings sit at the floor, the node merges with one of them, the parent loses a cell, and the emptied page is freed. The parent may now be below its own floor, so the repair cascades up.
3. **Root absorption**: if the cascade leaves the root with a single child, the root absorbs that child's contents in place (a leaf's rows, or an internal node's cells) and the child page is freed. A non root internal node reduced to one child is likewise collapsed out of its parent.

A freed page is zeroed, chained onto the freelist in the metadata page (head at offset 16, count at offset 20), and handed out again by the next allocation before the file is ever extended. Deleting half of a 100,000 row database and inserting again therefore reuses pages instead of growing the file, which the benchmarks document confirms: the file size after deleting 50,000 rows is byte identical to the size before.

Two honest qualifications. The floors are a **delete path guarantee, not a file validity condition**: insertion splits deliberately create 7 row leaves next to fuller ones, so the validator on open does not check floors. And a separator that named a deleted maximum is repaired as part of the same delete, by redistribution, merge, or an explicit separator fix up the right spine of the affected subtree.

## 6. What validation proves on open

Opening a database walks the whole tree and the freelist and checks the invariants the rest of the engine relies on: node types and counts in bounds, parent pointers correct, keys strictly increasing in every leaf, every separator equal to the maximum key of the child to its left, the leaf chain matching the in order traversal, every leaf at the same depth, the walked row count equal to the metadata's, and **exactly once accounting**: every allocated page is reachable from the root exactly once, or on the freelist exactly once, with the chain's walked length equal to its stored count. A file that fails any of this is rejected as corrupt before a single statement runs. The checks do not promise to detect every possible corruption of row contents; they prove the structure the engine is about to trust.

## Where to go next

- docs/file-format.md for the byte level layouts and the rollback journal format.
- docs/architecture.md for how the parser, table API, B-tree, and pager fit together.
- docs/benchmarks.md for what this structure costs and earns, measured against SQLite.
