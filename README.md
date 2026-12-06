<p align="center">
  <img src="docs/images/sqlite-c-hero.svg?v=2" alt="sqlite-c: Small. Simple. Powerful. A compact relational database engine in C11." width="100%">
</p>

<h1 align="center">MugdhoAI / <a href="https://github.com/MugdhoAI/sqlite-c">sqlite-c</a></h1>

<p align="center">
  <a href="https://github.com/MugdhoAI/sqlite-c/actions/workflows/ci.yml"><img src="https://github.com/MugdhoAI/sqlite-c/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <a href="https://github.com/MugdhoAI/sqlite-c/releases/tag/v0.1.0"><img src="https://img.shields.io/badge/release-v0.1.0-blue" alt="Release v0.1.0"></a>
  <a href="https://github.com/MugdhoAI/sqlite-c/blob/main/LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT License"></a>
  <img src="https://img.shields.io/badge/language-C11-00599C" alt="C11">
</p>

**sqlite-c** is a relational database engine built from scratch in C11, small enough to study end to end and complete enough to show how a real engine works: a multi level B-tree over fixed size pages, a hand written SQL parser, and its own persistent file format. Statements run inside transactions protected by a rollback journal, so a crash mid commit leaves the database fully before or fully after the change, never in between. It stores over 129,000 rows in a single table, a figure measured by its own scale tests, and every capability listed here is covered by the test suite.

This project uses its own database file format. It is **not compatible with SQLite database files** and is not intended to replace SQLite. It exists to make the mechanisms inside SQLite class engines explicit, in code you can read in an afternoon.

<table>
  <tr>
    <td align="center" width="20%"><strong>SQL Support</strong><br><sub>INSERT, SELECT, UPDATE, DELETE, transactions</sub></td>
    <td align="center" width="20%"><strong>B-Trees</strong><br><sub>Multi level, splits at any depth</sub></td>
    <td align="center" width="20%"><strong>Page Storage</strong><br><sub>4096-byte pages, up to 10,000 pages</sub></td>
    <td align="center" width="20%"><strong>Built-in Tests</strong><br><sub>Unit, scale and randomized model tests</sub></td>
    <td align="center" width="20%"><strong>Simple API</strong><br><sub>Small C interface</sub></td>
  </tr>
</table>

## Why this project exists

Database engines hide several systems problems behind a simple API:

- How rows are represented on disk
- How fixed size pages are loaded and flushed
- How records remain ordered as the tree grows
- How a B tree routes lookups and handles leaf splits
- How persistence survives closing and reopening the database
- How a SQL command becomes an operation on stored data
- How low level C code is tested for correctness and memory errors

sqlite-c makes those mechanisms explicit in a small codebase that can be built, tested, and inspected end to end.

## Demo

Build and launch the interactive shell:

```bash
make
./build/sqlite-c
```

Example session:

```text
db > INSERT INTO users VALUES (1, 'alice', 'alice@example.com');
db > INSERT INTO users VALUES (2, 'bob', 'bob@example.com');
db > SELECT * FROM users;
1 | alice | alice@example.com
2 | bob | bob@example.com
db > SELECT * FROM users WHERE id = 2;
2 | bob | bob@example.com
db > UPDATE users SET email = 'bob@newmail.com' WHERE id = 2;
db > SELECT * FROM users WHERE id = 2;
2 | bob | bob@newmail.com
db > DELETE FROM users WHERE id = 1;
db > SELECT * FROM users;
2 | bob | bob@newmail.com
db > BEGIN;
db > INSERT INTO users VALUES (3, 'carol', 'carol@example.com');
db > ROLLBACK;
db > SELECT * FROM users;
2 | bob | bob@newmail.com
db > BEGIN;
db > INSERT INTO users VALUES (3, 'carol', 'carol@example.com');
db > COMMIT;
db > SELECT * FROM users;
2 | bob | bob@newmail.com
3 | carol | carol@example.com
db > .btree
...
db > .exit
```

![sqlite-c interactive shell demo](docs/images/demo.svg)

The database is persisted to `build/sqlite.db`, so data can be written, the process closed, and the database reopened later.

Every statement runs inside a transaction. BEGIN, COMMIT and ROLLBACK group statements explicitly; a statement on its own is committed by itself. A rollback journal makes each commit atomic, and recovery at open resolves an interrupted commit, so the file always holds one complete state or the other. Durable commits cost real syncs to disk, so bulk loads belong inside one explicit transaction, the way the benchmark loads its rows.

![sqlite-c persistence demonstration](docs/images/persistence.png)

## Benchmarks

Against SQLite 3.45.1, measured under an identical durability contract (docs/benchmarks.md has the full methodology and table): SQLite loads and writes 1.3x to 2.3x faster and its file is 7.9x smaller, because variable length records pack roughly 102 rows per page against 13 fixed size rows here. sqlite-c reads faster on this workload shape, 13.5x on point lookups and 5.1x on full scans, a gap verified not to be a page cache artifact. Both numbers are this machine's; the document says exactly what was measured and what it does and does not claim.

## What is implemented

| Component | Implementation |
| --- | --- |
| Language | C11 |
| SQL surface | INSERT, SELECT, UPDATE and DELETE with id and text predicates, plus BEGIN, COMMIT and ROLLBACK |
| Storage | Persistent fixed size pages |
| Page size | 4096 bytes |
| Index structure | Multi level B tree with leaf and internal pages |
| Persistence | Journal protected commits, synced to disk, with crash recovery at open |
| Shell | Interactive command line interface |
| Validation | Row fields, duplicate keys, and persisted B tree structure |
| Testing | Database, B tree, pager, and parser tests |
| Benchmarking | 1,000 row insertion benchmark |
| CI | Strict compiler warnings, benchmark smoke test, ASan and UBSan |

The storage design supports up to 10,000 pages and a multi level B tree: internal nodes split, the tree grows one level at a time at the root, and inserts reserve the pages a split cascade needs before changing anything, so a failed insert never leaves a partial split behind. Measured with ascending inserts on the development machine, a database holds 129,480 rows before reporting table full.

## Architecture

```text
                 Interactive shell
                       │
                       ▼
                    Parser
                       │
                       ▼
                  Table API
                       │
                       ▼
                     B tree
                  ┌────┴────┐
                  │         │
             Leaf pages  Root index
                  │
                  ▼
                 Pager
                  │
                  ▼
             Database file
```

![sqlite-c architecture](docs/images/architecture.svg)

### Shell

`src/main.c` owns the interactive loop. It reads commands, invokes the parser, executes the resulting statement, and prints results.

### Parser

`src/parser.c` converts the supported SQL commands into typed statements. Keeping parsing separate from storage means the SQL surface can grow without changing the page format.

### Table API

`src/database.c` validates rows and exposes the public table operations used by the shell and tests. It maintains the ordered in memory result view used by the shell. Use `table_close` when the caller needs to detect persistence failures; `table_destroy` remains a compatibility wrapper.

The persistent source of truth is the B tree.

### B tree

`src/btree.c` stores rows in ordered leaf pages.

Leaf pages contain fixed size row cells and a pointer to the next leaf. The current internal root stores child page numbers and separator keys. When a leaf becomes full, it is split and the new sibling is inserted into its parent.

The root remains stable when the first leaf split occurs by converting the original root page into an internal node and moving the previous leaf contents into a new child page.

On open, the engine checks database metadata and B tree structure, including node types and capacities, page references, parent links, key ordering, separator values, leaf links, and the metadata row count. These checks reject the malformed metadata and B tree structures covered by the implementation; they do not guarantee detection of every possible corrupt row field or malformed database file.

![B tree leaf split and root internal node](docs/images/btree-split.svg)

### Pager

`src/pager.c` manages fixed size 4096 byte pages backed by the database file. Pages are loaded into memory on demand and flushed back to disk when required.

Page zero stores database metadata. The remaining pages contain B tree nodes.

### File format

The database format is private to sqlite-c.

The metadata page currently stores:

```text
magic
format version
root page number
row count
```

B tree pages use a compact fixed layout designed to keep the storage implementation understandable.

## Performance

The benchmark inserts 1,000 rows through the public table API, then flushes the database pages. It reports process CPU time from `clock()`, including both the insert loop and the flush but excluding database opening. It is intended for repeatable local comparisons rather than as a claim of production database performance.

The current write path keeps modified pages in the pager cache during inserts and persists them during an explicit flush. This avoids performing a file write and fflush for every inserted row.

Run it with:

```bash
make benchmark
```

![sqlite-c benchmark](docs/images/benchmark.png)

Record benchmark results only from the current build and environment. Do not compare numbers across machines without noting the compiler, operating system, and build flags.

## Testing and verification

The test suite covers:

- Insert and read behavior
- Persistence across close and reopen
- B tree leaf splitting
- Ordered traversal
- Duplicate key rejection
- Point lookup
- Input validation
- Rejection of malformed metadata and B tree structures covered by the tests
- Pager behavior
- SQL parser overflow handling
- Oversized shell command rejection
- Checked close and persistence errors

Run the full test suite:

```bash
make test
```

Run the benchmark:

```bash
make benchmark
```

CI also builds with strict warnings and runs the tests with:

- AddressSanitizer
- UndefinedBehaviorSanitizer
- `-Wall`
- `-Wextra`
- `-Wpedantic`
- `-Wconversion`
- `-Wshadow`
- `-Werror`

## Installation

Requirements:

- C11 compatible compiler
- GNU Make

Build:

```bash
make
```

Run:

```bash
./build/sqlite-c
```

Clean generated files:

```bash
make clean
```

## Supported commands

Meta commands:

```text
.help
.btree
.exit
```

SQL subset:

```sql
INSERT INTO users VALUES (1, 'alice', 'alice@example.com');

SELECT * FROM users;

SELECT * FROM users WHERE id = 1;
```

A legacy short insert form is also retained for quick experiments.

## Engineering trade offs

### Fixed size pages

Using 4096 byte pages keeps the pager and B tree layout predictable. The trade off is that the current implementation has a deliberately small capacity and does not attempt to model SQLite's full page management system.

### Fixed size rows

Rows use fixed size username and email fields. This makes serialization straightforward and keeps B tree cells simple, at the cost of unused space for short values.

### Project specific file format

The on disk format is intentionally simple instead of matching SQLite's format. This keeps the implementation focused on database engineering concepts rather than compatibility work.

### Root only internal routing

The current implementation supports an internal root with multiple leaf children. Splitting deeper internal levels is deferred. This is a conscious scope boundary rather than an attempt to claim a production ready B tree implementation.

### Small SQL grammar

The parser handles only the commands needed by the current storage engine. A larger SQL grammar would add complexity without improving the project's core storage objective.

## Repository layout

```text
sqlite-c/
├── include/       public interfaces
├── src/           database, B tree, pager, parser, shell
├── tests/         database, pager, and parser tests
├── bench/         insertion benchmark
├── docs/          architecture notes and visual documentation
├── .github/       CI workflow
├── Makefile       build, test, and benchmark targets
└── README.md
```

## Future work

The next meaningful extensions are:

- Optimization driven by the Phase 6 benchmarks in docs/benchmarks.md
- Variable length records, the open format v2 question
- Savepoints and nested transaction scopes
- A write ahead log mode for concurrent readers
- Tutorials and a contributor ecosystem
- Additional indexes and query execution paths

## License

MIT
