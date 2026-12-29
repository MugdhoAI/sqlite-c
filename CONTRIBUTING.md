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

## Review expectations

A review checks, in this order: correctness (does the test suite, including the new tests, actually pin the behavior), the strict warning flags, documentation updated in the same pull request where behavior or format changed, and scope (one logical change, nothing unrelated riding along). CI must be green on every job, including the sanitizer job, before a merge.

The maintainer aims to give a first response to every issue and pull request within a week. Silence longer than that is a process failure on the project's side, not a judgment on the contribution, and a polite ping after a week is welcome.

## Releases

Versions tag states of the engine on main; there is no release branch. Release notes summarize behavior changes in plain language and always call out file format changes explicitly: a format version bump is the headline of its release, never a footnote, and the notes state what happens to databases written by the previous version. A release is cut when a phase of the long term plan or a milestone completes, not on a calendar schedule.

## Winter of Code Social (WOCS) 2026

This project welcomes Winter of Code Social contributors. Register at https://woc.codesocial.tech with the GitHub account you will open pull requests from, then comment on an unassigned issue labelled `wocs` plus exactly one of `level 1`, `level 2`, or `level 3`, briefly explaining your approach, and wait for the maintainer to assign it before starting. Work on one issue at a time and link it in your pull request with `Closes #<number>`. The maintainer reviews every pull request by hand and applies the exact lowercase `wocs` label and one level label before merging, so points are recorded correctly. Tick the WOCS box in the pull request template if you are contributing through the program.

## AI assistance policy

AI tools may help you explore the codebase, understand an issue, draft code or documentation, and prepare tests. You remain responsible for the contribution: review every line, verify factual claims against primary sources, run the relevant checks, and be able to explain the change in review. Disclose AI assistance in your pull request. Do not submit bulk generated, copied, or unreviewed content, and do not use AI to inflate scope or labels. Pull requests that the author cannot explain or verify may be closed.
