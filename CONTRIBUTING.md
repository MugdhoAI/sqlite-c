# Contributing

Thanks for your interest. sqlite-c is an educational database engine: contributions that make the engine more correct, clearer, or better taught are the ones that fit. This guide covers the mechanics; the project's [.agents skill](.agents/skills/sqlite-c/SKILL.md) and the phase design documents in docs/ describe the engineering standards in depth.

## Build and test

Requirements: a C11 compiler and GNU Make. No other dependencies.

```bash
make          # build the shell and test binaries into build/
make test     # run the full suite
make benchmark
```

Before proposing a change, also run the suite the way CI does, under the sanitizers:

```bash
make clean
make test CFLAGS="-std=c11 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"
```

The project's warning flags are strict and treated as errors. Code that does not compile cleanly under them is not ready. (When switching between sanitizer and normal builds, run `make clean` first; stale objects from one flag set break the other's links.)

## How changes land

- One logical change per pull request. Refactors, behavior changes, and documentation for different concerns travel separately.
- Small commits with messages that say what changed and why.
- Pull requests are merged with a regular merge, never squashed, so every commit survives into main.
- Every behavior change comes with tests, and the tests should fail without the change. The suite includes scale and randomized model tests; if your change touches the B-tree, the pager, or transactions, expect those to be the interesting ones.
- If your change alters behavior, the file format, or the API, update the documentation in the same pull request: README.md, docs/architecture.md, docs/file-format.md, or docs/api.md, whichever a reader would consult.

## Reporting bugs

Use the bug report template and include the smallest reproduction you can find, starting from an empty database where possible. A database file that demonstrates the problem, especially one left behind by a crash, is worth more than a long description.

## Scope

The engine is deliberately small: one table, fixed size rows, a small SQL grammar, no concurrency. Changes that deepen the existing mechanisms (correctness, durability, teaching value) are in scope; growing the surface toward a general purpose database is not, unless a phase of the long term plan calls for it.
