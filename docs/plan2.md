# Plan 2: remaining work

State on 2026-12-11, after adding the C++ knowledge base connector and the
`kb_review` application. Nothing is committed yet.

## 1. Finish verification of the last changes

The final full run (`scripts/coverage.sh`) was stopped before it finished.
Since the last complete green runs, the review code's constants were named
and the SDD hard-coded values card learned to skip C++ raw string literals.
The C++ unit tests (15/15) and the SDD suite (7/7, health 96.2) passed after
those changes; the rest has not been rerun.

- [ ] `scripts/coverage.sh` (Python unit, C++ unit, integration, scenarios,
      end-to-end simulations) and confirm every suite passes.
- [ ] `tests/e2e/run.sh --self-test`.
- [ ] Record the coverage of the new code (Connector.cpp, Review.cpp,
      ReviewApp.cpp, ReviewHtml.cpp, kb_review.cpp, bridge.py) in
      `docs/knowledge_base.md`.

The SDD baseline was recorded and the hard-coded values threshold raised to
75 (`tests/sorrel/sdd/facts/hardcoded_values.facts`, `sorrel_checkins.md`).

## 2. Record the work in the knowledge base

- [ ] `record-task` for the C++ connector and `kb_review` work, with lessons:
      publishing from inside a subscriber deadlocked the C++ connector
      (callbacks now run without the lock); `\r\n` becomes `\r\r\n` in a
      pseudo-terminal; raw string literals and multi-line `constexpr` lists
      were false positives for the hard-coded values card.
- [ ] `sdd-record` the latest SDD run.
- [ ] Add a `sorrel_checkouts.md` milestone for the connector and review app.

## 3. Known gaps

- **Duplicate lessons from agents that skip the knowledge base.** The
  end-to-end simulations show them; `kb_review` now reports them as
  duplicate entries and can merge them, but nothing prevents them when they
  are recorded. Consider checking for an existing active entry with the same
  normalised title in `record_task(promote_lessons=True)` (both languages).
- **Review logic exists only in C++.** Python agents get findings by running
  `kb_review report --json`. If a Python API is wanted, wrap that command
  rather than duplicating the logic, or expose review over the connector
  (`kb.review.request`).
- **The legacy C++ `QuantaSynapse` class** sleeps 1 s in `connect()` and its
  heartbeat thread can delay `disconnect()` by up to 5 s; it also prints on
  construction and destruction. It works for the connector (which does not
  need `connect()`), but should be cleaned up if it is used in services.
- **`kb_review` interactive mode** has no mouse support, no editing of entry
  text, and treats every code point as one column (wide CJK characters and
  emoji misalign columns).
- **Calibration in `kb_review`** uses the reviewed tasks only (median of at
  least 5 per agent); `estimate` additionally falls back from agent+project
  to agent, project and all tasks. The numbers can differ.
- **PHP and Go test framework templates** remain unexecuted (no toolchains
  were available).
- **quanta_tissu fixes** are in `quanta/quanta_tissu-robustness-and-test-tooling.patch`
  and not upstream; the knowledge base rules about unpatched TissDB apply
  until they are.
- **quanta_tissu's own SDD cards** still report true/false; they could be
  converted to measuring cards with `sdd-init --update` plus facts files.

## 4. Housekeeping

- [ ] Stop the installed knowledge base server when done:
      `scripts/kb_server.sh stop` (data stays in `.kb/`).
- [ ] Review and commit the work in logical pieces (connector, review app,
      card fixes, docs), on a branch.
