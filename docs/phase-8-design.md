# Phase 8 design: contributor ecosystem

**Status:** Implemented, shipped in the Phase 8 pull request; the seeded issues, the v0.3.0 milestone, and the v0.2.0 release were created alongside it.

Phase 8 of the long term plan: prepare the repository for external development. The plan's deliverables: contribution guidelines (shipped in Phase 7), beginner friendly real value issues, labels (bugs, features, tests, docs), scoped milestones, review expectations, CI requirements, and predictable releases. The standard is the plan's own: welcoming, and technically disciplined. The deliverable is a repository where an outside contributor can make a meaningful, reviewable contribution without guessing how the project works.

## Ground truth (audited 2026-12-06)

- CONTRIBUTING.md, issue templates, and a PR template exist (Phase 7). Review expectations and the release process are not yet written down anywhere.
- The repository has no labels beyond GitHub's defaults, no milestones, and no open issues filed as contributor work. The defaults (bug, documentation, enhancement, good first issue, help wanted, question) already cover most of the plan's taxonomy; the one plan category with no default is "tests", which issues will carry in their titles and bodies instead of inventing process around a missing label.
- Releases: v0.1.0 exists. Everything since (multi level B-tree, the full SQL surface, transactions, benchmarks, the teaching documentation) is unreleased, which makes "predictable releases" the phase's most concrete gap.
- The GitHub connector available to this project can file issues and read labels, but cannot create labels, milestones, or releases. Those three are prepared completely here and created through the repository's web interface as part of the phase's execution, or handed to the maintainer as a one minute checklist if the interface route fails. Nothing in the design depends on pretending otherwise.

## Decisions

### D1: Seed issues that are real, scoped, and honest about difficulty

Six issues, each drawn from the project's own verified record, each with context, the files it touches, and acceptance criteria a reviewer can check:

1. **Build the examples in CI** (good first issue, CI). Phase 7's example is verified by hand today; CI never builds it, so it can rot silently. Acceptance: a CI step builds `make examples` and runs the binary against a fresh database.
2. **Document the legacy short insert form** (good first issue, docs). The parser accepts `insert 1 alice alice@example.com` (no INTO, no VALUES, unquoted fields) and tests pin it, but no document describes it. Acceptance: the grammar documentation covers it with an example that runs.
3. **A fault injection seam for pager failures** (tests, help wanted). The Phase 2 assessment documented that read failure and allocation failure paths cannot be tested without a seam. Acceptance: tests exercise at least the read failure path through the seam, with no production behavior change.
4. **Single descent update** (enhancement). A Phase 6 benchmark follow up: the update path descends the tree twice. Acceptance: one descent, suite green, benchmark numbers reported on the PR.
5. **Commit sync audit** (enhancement). The other Phase 6 follow up: about six syncs per commit against SQLite's three. Determine which the durability argument in docs/file-format.md actually requires; remove only what is provably redundant. Acceptance: the protocol argument updated in the docs, crash tests green. Explicitly not a first issue: it is the deepest item on the list.
6. **A macOS CI job** (CI). The durability layer's non POSIX fallback (fflush only) has never been compiled by CI. Acceptance: a macOS job that builds and runs the suite, with any POSIX only test expectations gated honestly rather than deleted.

Difficulty labels are honest: only 1 and 2 carry "good first issue", because only they are actually good first issues.

### D2: One scoped milestone

**v0.3.0** holds issues 3 to 6: engine health and the two benchmark follow ups. Issues 1 and 2 stay unmilestoned as standing newcomer work. One milestone, scoped to real work, beats a wall of empty ones.

### D3: A code of conduct

CODE_OF_CONDUCT.md adopts the Contributor Covenant, version 2.1, the standard text used across open source, with enforcement contact through the maintainer's GitHub profile. A small project does not need a bespoke code; it needs the recognized one, present before the first stranger arrives rather than after the first incident.

### D4: Review expectations and the release process, written down

CONTRIBUTING.md gains two sections:

- **Review expectations**: what a review checks (correctness against the tests, the strict warning flags, documentation updated in the same PR, one logical change), what CI must show (build, suite, sanitizer job, all green), and the maintainer's commitment (a first response within a week; silence beyond that is a process failure, not a contributor failure).
- **Releases**: versions tag states of the engine on main, notes summarize behavior changes and always call out file format changes explicitly (a format version bump is the headline, never a footnote), and a release is cut when a phase or a milestone completes rather than on a calendar.

### D5: Cut v0.2.0

The current main is a different engine from v0.1.0 and the release record should say so. v0.2.0's notes cover, since v0.1.0: the multi level B-tree with failure atomic splits (129,480 rows measured), the tokenizer and recursive descent parser with UPDATE, DELETE with occupancy maintenance and page reuse, text predicates, transactions with the rollback journal and crash recovery, the published SQLite comparison, and the teaching documentation. Migration guidance is one honest line: the format is still version 1, and a v0.1.0 database opens and grows unchanged (verified in Phase 3); there is nothing to migrate.

## Non-goals

- No invented work. Every seeded issue traces to the assessment, the benchmarks, or a phase record; if it cannot be traced, it is not filed.
- No community management machinery (bots, label automation, stale issue policies). A project with zero external contributors needs an open door, not a turnstile system.
- No Phase 9 material (identity, articles, launch). The release in D5 is the bridge: Phase 9 announces what Phase 8 made ready.

## Risks

- **Issues nobody picks up**: acceptable and expected for a while; the issues double as the project's public record of known work, which is itself Phase 9 material.
- **A milestone that becomes a promise**: v0.3.0 is scoped as "next", with no date attached anywhere public.
