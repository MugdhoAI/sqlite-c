# Phase 9 design: public release and community growth

**Status:** Implemented. The launch package (article, Show HN and LinkedIn drafts, community notes) is held in the project workspace for the maintainer's review; nothing from it is posted by the campaign.

Phase 9 of the long term plan: once the technical foundation is strong, focus on visibility, earned, not hyped. The plan's deliverables: a clear project identity, technical articles on decisions, demos of internals, release notes and migration guidance, discussions and issue responses, and participation in systems and database communities. The ambition is 1,000 GitHub stars through genuine interest, useful documentation, technical quality, and community participation.

An honest framing first: stars are an outcome, not a deliverable. What this phase can ship is the complete, credible launch package and the public surface that earns attention over time. What it cannot do is schedule other people's interest, and it will not pretend to. The phase completes when the package is in place and live; the star count is reported as it stands, not managed.

## Decisions

### D1: Identity, finished

- The repository About line and topics set to describe the project as it now is (engine, B-tree, transactions, educational), replacing any v0.1.0 era framing.
- The README release badge updated from v0.1.0 to v0.2.0, and the Future work list corrected: tutorials and the contributor ecosystem are done and come off the list; what remains is the real frontier (the Phase 6 follow ups, format v2, savepoints, WAL, indexes).
- GitHub Discussions enabled, so questions have a home that is not the issue tracker. Seeding content is the maintainer's voice and is prepared as drafts for his approval, not posted by this phase.

### D2: One flagship article, written from the record

"Transactions are a protocol, not a feature" (drafted with this design, held in the goal workspace for the maintainer's review): the rollback journal decision, the commit sequence and its commit point, the baseline bug the tests caught, and the published price of durability. It teaches a real lesson from real work, which is the only kind of article this project publishes. Follow ups exist in the record when wanted (the split that almost shipped broken in Phase 3; what the SQLite comparison actually showed), one at a time, each maintainer approved.

### D3: Launch drafts, maintainer posted

Prepared, checked, and held for the maintainer's per post approval, in his voice and under his standing rules (sharp specific hook, proof carrying, link in the body where the click matters, no em dashes):

- A Show HN submission draft (title and first comment) for Hacker News.
- A LinkedIn launch post draft for v0.2.0, paired with the proof the release record provides.
- A communities note: where this project legitimately belongs (Hacker News, r/databases, Lobsters, dev.to), what each community's norms are, and the standing rule that participation means answering questions and being useful there over time, not drive by promotion.

Nothing in D3 is posted by this phase. The maintainer posts, from his accounts, after his review. This boundary is deliberate and matches how every public post in this project has worked.

### D4: Release notes and migration guidance, as a habit

v0.2.0 (cut in Phase 8) set the pattern: plain language notes, format changes headlined, migration stated even when it is "none". Phase 9 confirms the pattern in the release process documentation and points the launch material at the release, so a newcomer lands on current facts.

### D5: The response commitment

Discussions and issue responses are part of the plan's deliverables. The Phase 8 commitment (first response within a week) is the operating rule; this phase adds no automation and no promises beyond it. A small project that answers is worth more than a large one that broadcasts.

## Non-goals

- No purchased, exchanged, or begged stars, no star farming mechanics of any kind. The plan says earned, not hyped; this design treats that as a hard rule, not a slogan.
- No posting on the maintainer's behalf (D3).
- No new engine work. If the launch surfaces a real bug, it enters the tracker like any other report.

## Risks

- **Attention does not arrive on schedule**: the package is built to compound (articles and docs keep working), and the project's own record is the deliverable either way.
- **A launch spike of low quality issues**: the templates, the code of conduct, and the response commitment are already in place from Phases 7 and 8, which is why the phases run in this order.
