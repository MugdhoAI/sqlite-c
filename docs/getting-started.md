# Getting started

Two paths into the system: the interactive shell for exploring, and the C API for embedding. Every command and output below was produced by running the current build; if you follow along and see something different, that is a bug in this document or in the engine, and either is worth reporting.

## Build

Requirements: a C11 compiler and GNU Make. There are no other dependencies.

```bash
make          # builds build/sqlite-c and the test binaries
make test     # runs the full suite
```

## Path 1: the shell

```bash
./build/sqlite-c
```

The shell stores its database in `build/sqlite.db`, creating it on first use. A session:

```text
db > INSERT INTO users VALUES (1, 'alice', 'alice@example.com');
db > INSERT INTO users VALUES (2, 'bob', 'bob@example.com');
db > INSERT INTO users VALUES (3, 'carol', 'carol@example.com');
db > SELECT * FROM users WHERE username = 'bob';
2 | bob | bob@example.com
db > UPDATE users SET email = 'bob@newmail.com' WHERE id = 2;
```

Statements on their own commit by themselves. Group them with BEGIN and the group becomes atomic; ROLLBACK undoes the whole group:

```text
db > BEGIN;
db > DELETE FROM users WHERE id = 1;
db > SELECT * FROM users;
2 | bob | bob@newmail.com
3 | carol | carol@example.com
db > ROLLBACK;
db > SELECT * FROM users;
1 | alice | alice@example.com
2 | bob | bob@newmail.com
3 | carol | carol@example.com
```

The `.btree` meta command prints the tree's shape. With three rows it is a single leaf:

```text
db > .btree
B tree:
leaf (rows 3)
  1
  2
  3
db > .exit
```

Insert a few thousand rows (inside one transaction, unless you want to watch durable commits being priced one by one) and run `.btree` again to see internal nodes and separators. `.help` lists the full command surface; docs/api.md and the README's Supported commands section describe the grammar. When you are ready to understand what the shell is sitting on, docs/btree.md teaches the storage engine itself.

## Path 2: embed the engine

The engine is a library as well as a shell. examples/embed.c is a complete program: it opens `build/example.db`, inserts three rows inside one explicit transaction, finds one by id, scans the table in key order, and closes.

```bash
make examples
./build/embed
```

Its real output:

```text
found: 2 | bob | bob@example.com
1 | alice | alice@example.com
2 | bob | bob@example.com
3 | carol | carol@example.com
rows stored: 3
```

Read the source alongside docs/api.md: every function it calls is documented there with its contract, including the two habits worth copying from it. It checks the `SqliteResult` of every call, and it treats the scan's SQLITE_ROW_NOT_FOUND as the normal end of rows rather than an error.

## Where to go next

- docs/btree.md: how the B-tree splits, merges, and reuses pages, with worked examples.
- docs/file-format.md: the byte level format, including the rollback journal.
- docs/benchmarks.md: the engine measured against SQLite, wins and losses.
- docs/architecture.md: how the shell, parser, table API, B-tree, and pager fit together.
- CONTRIBUTING.md: how to build, test, and propose changes.
