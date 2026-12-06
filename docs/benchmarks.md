# Benchmarks: sqlite-c against SQLite

Measured 2026-12-06 with the harness in `bench/compare.c` (`make compare`, see below). Every number here reproduces by running the harness on a comparable machine; expect absolute times to move with the hardware and the ratios to move less.

## Environment

- Machine: AMD EPYC 9D25, 4 vCPUs visible (shared cloud instance, so individual runs vary; medians over 5 repetitions are reported for that reason)
- OS and storage: Linux 7.0.0-44-generic, btrfs
- Compiler: GCC 13.3.0, `-O2`
- sqlite-c: this repository, Phase 5 engine (main at the Phase 6 merge)
- SQLite: 3.45.1, official amalgamation, the same version this machine's `sqlite3` shell reports

## The contract

Both engines run identical workloads over identical logical rows, `(id, 'user<id>', 'user<id>@example.com')`, at a 4096 byte page size. SQLite runs with `journal_mode=DELETE` and `synchronous=FULL`, the durability settings that promise what sqlite-c's journal protocol promises after Phase 5. Both sides are driven through their C APIs (prepared statements against the table API), so the numbers measure storage engines, not SQL parsers. Runs interleave between engines. Every read workload accumulates a checksum over the rows it read; the engines' checksums agreed exactly in every run, or the numbers would not be published.

One adjustment to the Phase 6 design: the autocommit workload runs 500 statements rather than 2,000. On this storage a single durable commit costs tens of milliseconds, so 2,000 statements measure endurance rather than the price of a commit; 500 commits estimate that price tightly (the medians below are stable to within a few percent across repetitions).

## Results

| Workload | sqlite-c (median) | SQLite (median) | Reading |
| --- | --- | --- | --- |
| W1 bulk load, 100,000 inserts, one transaction | 0.272 s | 0.211 s | SQLite 1.3x faster |
| W2 autocommit inserts, 500 statements | 50.66 s (101 ms per commit) | 34.26 s (69 ms per commit) | SQLite 1.5x faster |
| W3 point lookups, 50,000 finds on 100,000 rows | 0.028 s | 0.382 s | sqlite-c 13.5x faster |
| W4 full scan, 100,000 rows in key order | 0.0027 s | 0.0138 s | sqlite-c 5.1x faster |
| W5 updates, 10,000 in one transaction | 0.461 s | 0.257 s | SQLite 1.8x faster |
| W6 mass delete, 50,000 rows in one transaction | 0.482 s | 0.213 s | SQLite 2.3x faster |
| File size after W1 | 31,641,600 bytes | 4,001,792 bytes | SQLite 7.9x smaller |
| File size after W6 | 31,641,600 bytes | 4,001,792 bytes | Neither file shrinks |

## An honest reading

SQLite wins every write workload, and the reasons are structural, not mysterious:

- **Row density.** sqlite-c stores every row in a fixed 293 byte cell, so a leaf page holds 13 rows. SQLite's variable length records average about 40 bytes for these rows and pack roughly 102 per page. The same data therefore lives in 7,725 pages here against 977 in SQLite: a 7.9x larger file, more pages touched by every random write, and more before images written to the journal in W5 and W6. This is the single largest gap and it is the known cost of the fixed size row format (the format v2 question, still open).
- **Syncs per commit.** W2 is bound by `fsync` on this storage (about 10 to 25 ms per write and sync on btrfs). A sqlite-c commit performs about six syncs (journal, journal again after finalizing, database, and two directory syncs); SQLite's commit performs about three. On storage with cheaper syncs this gap narrows; the per commit counts, not the ratio, are the durable fact.
- **Write path maturity.** Even inside one transaction (W1, W5, W6), where syncs are amortized, SQLite is 1.3x to 2.3x faster. Thirty years of optimization show. W6 additionally charges sqlite-c for its Phase 4 design choice: deletion maintains occupancy floors, redistributing and merging as it goes, work SQLite's delete does not do.

sqlite-c wins both read workloads, and that was checked rather than assumed. The first suspicion was a measurement artifact: sqlite-c's pager caches every page it has ever loaded, while SQLite's page cache defaults to 2 MB. Re-running W3 and W4 with SQLite's cache raised to 16 MB (`PRAGMA cache_size=-16000`) moved SQLite only slightly (0.338 s and 0.0124 s), so the gap is not a cache artifact. What remains is the shape of the read path: a lookup here is a direct descent over resident pages ending in fixed offset field access, and a scan is a walk over the leaf chain reading fixed size cells. SQLite executes a prepared statement through its virtual machine and decodes variable length records column by column. On this workload shape, with these row sizes, the simple path is faster. On wider rows, colder caches, or a dedicated (non shared) CPU the ratios will differ; the claim made here is only what the table shows.

After W6 neither file shrinks: both engines keep freed pages for reuse (sqlite-c on its freelist, SQLite on its own), which is the correct behavior for a database file and the reason the W6 sizes match the W1 sizes exactly.

## What this suggests, in order

1. Variable length records (format v2) would attack the largest gap: file size, journal traffic, and write amplification all follow from row density.
2. The commit sequence could be audited for syncs that can be combined without weakening the durability argument.
3. The update path descends the tree twice (find, then rewrite); a single descent that rewrites in place is a contained win.

None of these are done in this phase, by design: Phase 6 measures, later work optimizes.

## Reproducing

```bash
# Download the SQLite amalgamation (3.45.1 used here) from sqlite.org
make compare SQLITE_DIR=/path/to/sqlite-amalgamation-3450100
```

The harness prints medians and minima per workload, both file sizes, and the read checksums. `bench/benchmark.c` remains the engine only smoke benchmark used by CI.
