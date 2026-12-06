# Phase 7 design: developer experience and documentation

**Status:** Implemented, shipped in the Phase 7 pull request.

Phase 7 of the long term plan: teach the system. The plan's deliverables are architecture docs, file format and page layout specs, B-tree explanations, API docs, build and test instructions, examples and tutorials, and issue and PR templates. The standard is the plan's own: documentation that teaches rather than advertises, good enough that a new developer can understand the project on their own. Phases 1 to 6 built the engine and measured it; this phase makes that work legible to someone who was not in the room.

## References

- The plan itself (Phase 7 deliverables list, quoted above).
- **cstack's "Let's Build a Simple Database"** (cstack.github.io/db_tutorial, read for this design): the reference tutorial for engines in this lineage. Its teaching structure is what this phase adopts: open with the questions the system answers, then teach the B-tree as an incremental sequence (leaf format, search, leaf split, recursive search, scanning, parent updates, internal splits), each step grounded in a working program. The content here is our own engine's; the pedagogy is the lesson taken.
- **SQLite's documentation organization** (sqlite.org/docs.html): reference material separated from explanatory material, each API function documented with its contract. The API doc in D3 follows that split.
- The repository's own verified state (audited 2026-12-06): docs/architecture.md and docs/file-format.md are current through Phase 5; docs/benchmarks.md is current; the README's engineering trade offs are NOT current (see D1); there are no examples, no API reference, no B-tree walkthrough, no contributing guide, and no issue or PR templates (`.github/` holds only the CI workflow).

## Decisions

### D1: Fix documentation drift before adding anything

The audit found the README describing an engine that no longer exists: the "Root only internal routing" trade off says deeper internal splits are deferred (Phase 3 shipped them), and "Fixed size pages" claims a deliberately small capacity (the measured capacity is 129,480 rows). Phase 7 starts by auditing every factual claim in the README and the docs against the code and the measured record, and correcting or removing what does not hold. New documentation written on top of stale documentation would teach the wrong system.

### D2: A B-tree walkthrough that teaches (docs/btree.md)

One document that takes a reader from a page's bytes to a working mental model of the whole tree, in the reference tutorial's incremental order, with this engine's real constants and function names:

1. Page anatomy: the 16 byte node header, leaf cells of 293 bytes (13 per page), internal cells (510 per page), with the offsets from docs/file-format.md.
2. A point lookup traced step by step from the root to a row.
3. Insert and a leaf split as a worked example (the 14th row), including how the parent's separator is maintained up the rightmost spine.
4. Internal node splits and why the root page never moves.
5. Delete: the occupancy floors (7 rows, 256 children), redistribution, merging, root absorption, and the collapse rule, as worked examples.
6. The leaf chain and full scans; the freelist and page reuse.
7. What validation proves on open, and what it deliberately does not check (occupancy floors are a delete path guarantee, not a validity condition).

Diagrams are ASCII, drawn from the real layouts, so they render everywhere the docs do.

### D3: An API reference with contracts (docs/api.md)

Every public function of the table API in include/sqlite.h, documented with its signature, what it does, its ownership and error contract, and its transaction semantics, plus the full error code table. The internal headers (btree.h, pager.h, parser.h) are documented as internal layering in one short section, so a reader knows which surface is the public one. Every contract stated is verified against the implementation, in the same spirit as D1.

### D4: A getting started tutorial and runnable examples (docs/getting-started.md, examples/)

Two paths, both executed verbatim before they ship:

- **The shell path**: build, launch, and one complete session that exercises the surface honestly (insert, select with predicates, update, delete, a transaction that rolls back, .btree and .constants), with the shell's real output.
- **The embedding path**: a complete C program, examples/embed.c, that opens a database through the API, inserts and reads rows inside a transaction, and prints them. `make examples` builds it under the project's strict flags, and the tutorial shows its real output.

A second small example may join it only if it teaches something the first does not; examples are teaching material, not coverage.

### D5: Templates and a contributing guide

- `.github/ISSUE_TEMPLATE/bug_report.md`: version, platform, reproduction steps, expected and actual behavior, and whether the database file can be shared.
- `.github/ISSUE_TEMPLATE/feature_request.md`: the problem, the proposal, and the alternatives considered.
- `.github/pull_request_template.md`: a checklist drawn from how this project actually works (suite passes, sanitizer suite passes, documentation updated where behavior or format changed, one logical change per PR).
- `CONTRIBUTING.md`: build, test (including the sanitizer invocation), the PR flow, and the project's conventions (small commits, regular merges, no unrelated changes). Kept lean on purpose; the wider contributor ecosystem is Phase 8.

### D6: Verification standard for documentation

Documentation is verified like code in this phase:

- Every command and output block in the new tutorials is produced by running it against the built engine, not written from memory.
- The example program compiles under the strict flags and its shown output is its real output.
- Every internal link between the README and the docs resolves.
- The full test suite and the sanitizer suite pass on the merged result; the docs change no engine behavior, and the suite is the proof.

## Non-goals

- No documentation website or generator: the repository stays dependency free, and Markdown in docs/ is the format.
- No API or engine changes. If the audit finds an engine bug, it is reported and fixed separately, not folded into a documentation PR.
- No Phase 8 material (labels, good first issues, code of conduct, outreach); the contributing guide stops at mechanics.
- No rewriting docs/architecture.md or docs/file-format.md beyond the D1 corrections; they are current and this phase links into them rather than duplicating them.

## Risks

- **Tutorial rot**: outputs drift as the engine changes. Mitigated by D6 now and by keeping shown outputs small and stable (row contents and counts, not timings).
- **Teaching the aspirational system**: the failure D1 exists to prevent; the audit precedes all writing.
- **Volume over clarity**: five new files is the whole scope. Anything beyond them needs a reason a reader would thank us for.

## Implementation notes

- The D1 audit corrected the README's B-tree and file format sections, the stale performance and trade off claims, an outdated testing list, and an architecture diagram label. It also caught an error in the audit's own first pass: the shell has no `.constants` command, and the README's meta command list was right all along. Every claim in the new documents was checked against the code for the same reason.
- The getting started tutorial's session and the example program's output are the engine's real output, captured from the build that ships with them, per D6.
