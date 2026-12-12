# Sorrel SDD Checkins

## Active Task: SDD verification of the QuantaSynapse knowledge base

### Requirements
Each requirement is measured by a card with a facts file (`make -C tests/sorrel/sdd run`); restrictions are in `sdd_restrictions.md`, thresholds and baselines in `facts/`.
- No placeholder markers in code (`measure_placeholders`, `placeholder_score >= 98`).
- Hosts, ports, paths, URLs and numbers are configuration or named constants; no credentials (`measure_hardcoded_values`, `hardcoded_values_score >= 75`, `hardcoded_credentials <= 0`).
- Source files stay short (`measure_source_length`, `source_length_score >= 95`, longest file <= 2000 lines).
- Tests assert specific values (`measure_assertion_strength`, `assertion_strength_score >= 95`).
- Errors are never swallowed silently (`measure_error_handling`, `error_handling_score >= 95`).
- Functions stay modular in size and parameter count (`measure_modularity`, `modularity_score >= 80`, `longest_function_lines <= 400`).
- Complexity stays bounded and code blocks are not duplicated (`measure_maintainability`, `maintainability_score >= 84`).
- Lines stay concise, nesting stays shallow and statements are not packed (`measure_legibility`, `legibility_score >= 90`).
- Python uses only the standard library, C++ only standard and POSIX headers; generated templates are current and valid; the SDD tooling equals its knowledge base artifacts (`measure_project_structure`).
- The health cards detect every planted finding (`measure_health_card_detection`, `detection_score >= 100`, no false positives).
- Runtime behaviour: `tests/scenarios/run_all.sh` (persistence, CLI exit codes, ODF round trip, template edit protection, idempotent install).

### Deferred Work
- No card covers the C++ `kb_cli` beyond the C++ unit and integration suites.
- Hard-coded values score 67.9: mostly magic numbers (timeouts, buffer sizes, JSON/UTF-8 code points) and the default host and port repeated in the Python and C++ clients. Raising it means naming them; raise `min_score` with each improvement.
- `__main__.py` (644 lines), `odf.py` and `KnowledgeBase.cpp` exceed 500 lines.
- The PHP and Go test framework templates are not executed (no toolchain available); they need `scripts/verify_test_framework_templates.py` on a machine with php/composer and go.
- Task timings: checked on 2026-12-11 against an external clock (HTTPS Date header, offset method): the local clock tracks real time (drift -0.14s over 100s, within ±1.2s), so recorded durations are real elapsed time. An earlier note here claimed the opposite without measuring it. What task records miss is time outside tasks (17% of the SDD session: initial planning and re-planning); see `timer` and `time-report`.

### Current Sip: Empirical health cards
- [x] Health cards in C++ with one facts file each: placeholders, hard-coded values, source length, assertion strength, error handling.
- [x] Runner: threshold operators, facts in @Results, health table, overall health, `--baseline`.
- [x] Self-test card with planted fixtures; project structure card.
- [x] Store the cards and facts skeletons in the knowledge base (testing template v5) and install them with `sdd-init . --update`.
- [x] Move pass/fail runtime scenarios to `tests/scenarios/`.
- [x] Record baselines; set thresholds just below them.
