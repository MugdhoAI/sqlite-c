# Phase 1 Technical Assessment

**Status:** Phase 1 deliverable for the long term development plan.
**Date:** 2026-12-06
**Scope:** The complete implementation on `main` at commit `35ed7f0` (after v0.1.0).
**Method:** Every source file, header, test, build file, and document was read in full. Claims in the README, `docs/architecture.md`, `docs/file-format.md`, and the in-repo project skill were checked against the code. The build, the full test suite, the sanitizer configuration used by CI, and the benchmark were run. The storage capacity limit was measured with a probe program that inserts rows through the public table API until the engine refuses.

Nothing in this document is planned or aspirational. Every statement below describes the code as it exists.

## Baseline verification

| Check | Result |
| --- | --- |
| Strict build (`-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`) | Clean |
| `make test` (database, pager, parser, shell suites) | All pass |
| Test suite under AddressSanitizer and UBSan (CI flags) | Clean, no reports |
| Benchmark (1,000 inserts plus flush, this machine) | 0.0014 s CPU time, informational only |
| Measured maximum capacity | 1,274 rows, then `database capacity reached` |

The test suite contains 174 assertions across 32 test functions: 10 database tests, 6 pager tests, 16 parser tests, and one shell integration scenario.

## How a query travels through the system

1. `src/main.c` reads one line into a 512 byte buffer. A longer line is drained and rejected with `command too long`. The database file is the hard-coded path `build/sqlite.db`; there is no command line argument.
2. `src/parser.c` pattern matches the line with `sscanf` and string comparisons. It accepts the full INSERT and SELECT forms in upper case or lower case (not mixed case), the legacy short insert form, and the meta commands `.exit`, `.help`, `.btree`. Anything else is a syntax error. IDs are parsed with `strtol` and must be positive and within `int` range.
3. `src/database.c` validates the row (positive ID, non-empty username of at most 32 characters, non-empty email of at most 255 characters), then delegates storage to the B-tree. It also maintains a sorted in-memory copy of every row, which serves `SELECT *` and iteration. Point lookups bypass the copy and query the B-tree directly.
4. `src/btree.c` descends from the root page to the target leaf, binary searches inside the leaf, and inserts in sorted position. A full leaf is split. The first split converts the root page into an internal node and copies the old leaf into a newly allocated page.
5. `src/pager.c` serves pages from a fixed cache of 100 page pointers, loading from the file on demand. Nothing reaches the file until a flush or a close writes whole 4096 byte pages with `fwrite` and `fflush`.

On open, the engine validates the entire tree before accepting a database: metadata magic and version, node types and counts, parent pointers, key ordering, separator values, the leaf chain, reachability of every allocated page, and the metadata row count. Opening a large database costs a full scan of its pages.

## Verified feature inventory

- Interactive shell with `.help`, `.btree`, `.exit`.
- `INSERT INTO users VALUES (id, 'username', 'email')` and the legacy `insert id username email` form.
- `SELECT * FROM users` and `SELECT * FROM users WHERE id = n`.
- Duplicate ID rejection, field validation, and typed error results at every layer.
- Leaf splitting with separator maintenance and a linked leaf chain for ordered scans.
- Structural validation on open, with corruption reported as a distinct result.
- Persistence across close and reopen, covered by tests.
- A 1,000 row insertion benchmark and CI with strict warnings and sanitizers.

## Verified capacity

| Quantity | Value | Source |
| --- | ---: | --- |
| Page size | 4,096 bytes | `PAGE_SIZE` |
| Row cell size | 293 bytes | 4 + 33 + 256 |
| Rows per leaf | 13 | (4096 - 12) / 293, confirmed by split tests |
| Internal cells per node | 510 | (4096 - 12) / 8 |
| Maximum pages | 100, including metadata | `TABLE_MAX_PAGES` |
| Maximum rows | **1,274** | 98 leaf pages x 13, measured by probe |

The tree has at most two levels: one internal root and its leaf children. The internal root could address 511 leaf children, but the 100 page limit is reached first, so the page limit is always the binding constraint. The table API allocates its in-memory row array for 1,300 rows (`TABLE_MAX_PAGES * 13`), which is slightly more than the 1,274 the storage layer can hold; the storage limit always triggers first, so the difference is harmless but imprecise.

## Confirmed limitations

- No internal node splitting. Tree height is capped at two levels, enforced by the validator, which rejects any internal node that is not the root.
- Append-only page allocation. No free list, no page reuse.
- No UPDATE or DELETE. No transactions, rollback, write-ahead log, or crash recovery. No concurrency.
- Nothing is written to the database file during a session until flush or close. A process crash loses every change since the database was opened.
- Flush uses `fflush` only. There is no `fsync`, so even a clean close does not promise the data reached stable storage after an operating system crash or power loss.
- Fixed-size rows in a single hard-coded table shape (id, username, email).
- The parser is exact pattern matching, not a grammar. Mixed case keywords, extra clauses, and most real SQL are syntax errors.
- The shell always opens `build/sqlite.db`.

## Risk register

These are findings for later phases, recorded with their evidence. They are not all confirmed defects.

- **R1, split failure atomicity (structural).** `split_leaf` rewrites the old leaf and the new leaf in memory before the parent update runs. If the parent update then fails, the in-memory tree no longer matches the parent structure and rows can be lost from the leaf chain. In the current two level shape the failure paths after the rewrite are practically unreachable (the parent has room whenever a page was available for the split), so this is a latent weakness, not a live bug. It becomes a real hazard the moment internal nodes can split. Phase 3 must design splits to be failure atomic, and Phase 2 should pin the current behavior with a test.
- **R2, session durability.** Writes exist only in memory until close (see limitations). Any future durability claim requires the Phase 5 transaction work; until then the limitation must stay documented, which it now is in three places.
- **R3, open cost.** Full tree validation on every open is O(pages). Correct and desirable at this scale; worth measuring before Phase 3 raises the page limit by orders of magnitude.
- **R4, dual representation.** The table API's in-memory row array duplicates the B-tree and is maintained with an O(n) shift on every insert. It is consistent today (verified by the ordered read tests), but every future write operation (UPDATE, DELETE) must maintain both representations or retire one.
- **R5, dead result code.** `PARSER_INVALID_ID` is declared and has a message string, but `parse_statement` never returns it; invalid IDs surface as `PARSER_SYNTAX_ERROR`. Minor, but the error vocabulary should match reality.
- **R6, split distribution at the edges.** Inserting at the start of a full leaf splits 1/13 and at the end splits 13/1, while middle inserts split 7/6. This favors sequential workloads and is a deliberate looking behavior, but it is undocumented and untested at the boundaries. Phase 2 should pin it with tests before Phase 3 builds on the split code.
- **R7, trailing unallocated pages.** The validator requires every page below the pager's page count to be reachable from the root. A file with an extra zeroed page appended is rejected as corrupt. Whether that strictness is the intended behavior for a file extended by a crashed write should be decided and tested explicitly.

## Existing project documents, verified

- `docs/architecture.md` and `docs/file-format.md` are accurate against the code, with one clarification applied alongside this assessment: the architecture document said a full internal root returns a capacity error; in practice the 100 page limit is always reached first.
- The in-repo project skill at `.agents/skills/sqlite-c/SKILL.md` already exists and is consistent with the code, including its own audit priorities, which agree with R1, R5 (error mapping), and the Phase 2 testing gaps above. The long term plan described the skill as a post Phase 1 creation; in reality it already exists, so Phase 1 closes by verifying it rather than creating it.

## Phase 1 completion check

The phase is done when every existing operation can be explained and traced, and what is correct, incomplete, or risky is identified. Against that bar:

- Every module and test has been read and traced end to end (above).
- The feature inventory and limitations are verified against code and by measurement, not copied from earlier documents.
- Risks are recorded with the code evidence behind each one.

**Phase 2 takes, in order:** pager and file I/O failure testing, page allocation and boundary tests (including the 1,274 row capacity and R7), B-tree invariant and split distribution tests (R6, R1), malformed file expansion, memory ownership and cleanup checks, and the small error vocabulary correction (R5). No new SQL features before this baseline is pinned.
