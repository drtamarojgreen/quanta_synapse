#!/usr/bin/env python3
"""Keep the SDD tooling in testing_kb.tissql in step with artifacts/sdd/.

testing_kb.tissql is written by hand, except for the block between the
"BEGIN GENERATED SDD TOOLING" and "END GENERATED SDD TOOLING" markers, which
this script writes from the files in artifacts/sdd/ (card runner, Makefile,
environment fact detection, .gitignore, health cards and their facts files)
and the general SDD guidance below.

    python3 knowledge_base/templates/testing/sync_artifacts.py          # rewrite the block
    python3 knowledge_base/templates/testing/sync_artifacts.py --check  # fail if stale
"""

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TEMPLATES = os.path.dirname(HERE)
sys.path.insert(0, TEMPLATES)

from build_json_templates import AUTHORED, insert, schema  # noqa: E402

SQL = os.path.join(HERE, "testing_kb.tissql")
BEGIN = "-- BEGIN GENERATED SDD TOOLING (sync_artifacts.py; edit artifacts/sdd/ instead)"
END = "-- END GENERATED SDD TOOLING"
TEMPLATE = "testing"

ARTIFACTS = [
    {"artifact": "sdd-card-runner-source", "file": "card_runner.cpp", "sort_order": 9,
     "name": "Card runner (source)",
     "location": "tests/sorrel/sdd/card_runner.cpp",
     "purpose": (
         "Runs the cards whose @Situation, @Is and @Needs hold, checks each measured value "
         "against its @Results threshold from the card's facts file, and prints the health "
         "table and overall health."),
     "format": (
         "C++17, standard library and POSIX only. ./card_runner [environment_facts] "
         "[--list] [--json results.json] [--baseline]."),
     "conventions": (
         "@Results operators: == != >= <= > <; the right-hand side is a fact name or a literal. "
         "Keys ending in _score are health scores (0-100), weighted by each card's weight fact. "
         "--baseline writes the measured scores into the facts files as baseline_<key>. "
         "Exits non-zero if any card failed or is not compiled.")},
    {"artifact": "sdd-makefile", "file": "Makefile", "sort_order": 10,
     "name": "SDD Makefile",
     "location": "tests/sorrel/sdd/Makefile",
     "purpose": (
         "Compiles card_runner and every card, detects the environment and runs the cards: "
         "make run (results.json for sdd-record), make baseline."),
     "format": "GNU make; FACTS=<file> selects a hand-written environment facts file.",
     "conventions": (
         "Cards are rebuilt when a header in cards/ changes. "
         "Card binaries are named after their source without .cpp.")},
    {"artifact": "sdd-detect-facts", "file": "detect_facts.sh", "sort_order": 11,
     "name": "Environment fact detection script",
     "location": "tests/sorrel/sdd/detect_facts.sh",
     "purpose": (
         "Writes facts/detected.facts from probes of the real environment (tools, platform), "
         "which @Is and @Needs are checked against."),
     "format": "bash; prints a facts file on stdout (Situation: blocks of 'Is key = value' lines).",
     "conventions": (
         "Project probes go in detect_facts.local.sh. "
         "Card configuration and thresholds belong in the card's own facts file, not here.")},
    {"artifact": "sdd-gitignore", "file": "gitignore", "sort_order": 12,
     "name": "SDD .gitignore",
     "location": "tests/sorrel/sdd/.gitignore",
     "purpose": "Keeps compiled cards, the runner binary, detected facts and results.json out of version control.",
     "format": "gitignore patterns.",
     "conventions": "Card sources, headers and the per-card facts files (with their baselines) stay tracked."},
    {"artifact": "sdd-health-header", "file": "sdd_health.h", "sort_order": 13,
     "name": "Health card support header",
     "location": "tests/sorrel/sdd/cards/sdd_health.h",
     "purpose": (
         "Shared code of the health cards: reads the card's facts (SDD_FACTS_FILE, "
         "SDD_FACT_<key> overrides), scans source files, recognises comment lines, "
         "scores densities and prints values and findings."),
     "format": "C++17 header, standard library only.",
     "conventions": (
         "A card exits 2 when it cannot measure (missing fact, scan root or files), "
         "so it never passes vacuously.")},
]

# Health cards: (name, card file, facts file, artifact key prefix, what it measures)
HEALTH_CARDS = [
    ("measure_placeholders", "PlaceholdersCard.cpp", "placeholders.facts", "sdd-placeholders",
     "Marker words and phrases of unfinished work (listed in its facts) per 1000 lines of code; placeholder_score."),
    ("measure_hardcoded_values", "HardcodedValuesCard.cpp", "hardcoded_values.facts", "sdd-hardcoded-values",
     "Credentials, URLs, IP addresses, absolute paths, ports and magic numbers written into code, "
     "weighted per category, per 1000 lines; hardcoded_values_score and hardcoded_credentials."),
    ("measure_source_length", "SourceLengthCard.cpp", "source_length.facts", "sdd-source-length",
     "Share of code in lines beyond max_lines of over-long files; source_length_score and longest_file_lines."),
    ("measure_assertion_strength", "WeakAssertionsCard.cpp", "weak_assertions.facts", "sdd-weak-assertions",
     "Share of strong assertions in test files: tautologies, bare truthiness, existence and "
     "non-emptiness checks and Python tests without assertions are weak; assertion_strength_score."),
    ("measure_error_handling", "ErrorHandlingCard.cpp", "error_handling.facts", "sdd-error-handling",
     "Exception handlers that swallow errors without an explaining comment, "
     "or catch everything; error_handling_score."),
    ("measure_modularity", "ModularityCard.cpp", "modularity.facts", "sdd-modularity",
     "Function length beyond max_function_lines and parameter count beyond max_parameters "
     "across source files; modularity_score and longest_function_lines."),
    ("measure_maintainability", "MaintainabilityCard.cpp", "maintainability.facts", "sdd-maintainability",
     "Cyclomatic branching complexity per function beyond max_complexity "
     "and repeated normalized code blocks; maintainability_score."),
    ("measure_legibility", "LegibilityCard.cpp", "legibility.facts", "sdd-legibility",
     "Over-long lines, deep nesting inside functions and packed multi-statement lines; legibility_score."),
    ("measure_health_card_detection", "HealthSelfTestCard.cpp", "health_selftest.facts", "sdd-health-selftest",
     "Runs every health card on fixtures with planted findings and on clean fixtures; "
     "detection_score and false_positives (weight 0: not part of overall health)."),
]
for _i, (_card, _src, _facts, _key, _what) in enumerate(HEALTH_CARDS):
    ARTIFACTS.append({
        "artifact": _key + "-card", "file": _src, "sort_order": 20 + 2 * _i,
        "name": f"Health card {_card}", "location": f"tests/sorrel/sdd/cards/{_src}",
        "purpose": _what,
        "format": f"C++17 card using cards/sdd_health.h; configured by facts/{_facts}.",
        "conventions": "Shared tooling: replaced by sdd-init --update. Tune the facts file, not the card."})
    ARTIFACTS.append({
        "artifact": _key + "-facts", "file": "facts/" + _facts, "sort_order": 21 + 2 * _i,
        "name": f"Facts for {_card}", "location": f"tests/sorrel/sdd/facts/{_facts}",
        "purpose": f"Scan roots, patterns, scoring parameters and thresholds of {_card}.",
        "format": "Situation: Default block of 'Is key = value' lines; # comment lines.",
        "conventions": (
            "Project-owned once written (never replaced by --update). Paths are relative to "
            "repo_root, which is relative to tests/sorrel/sdd. make baseline records the "
            "measured score as baseline_<key>.")})

FACTS = [
    ("platform", "Operating system kernel name, lower case (linux, darwin).", "uname -s"),
    ("arch", "Machine architecture (x86_64, aarch64).", "uname -m"),
    ("python3_available", "python3 is on PATH.", "command -v python3"),
    ("gpp_available", "g++ is on PATH (C++ cards and builds).", "command -v g++"),
    ("make_available", "make is on PATH.", "command -v make"),
    ("git_available", "git is on PATH.", "command -v git"),
    ("node_available", "node is on PATH.", "command -v node"),
    ("docker_available", "docker is on PATH and its daemon answers.", "docker info"),
    ("curl_available", "curl is on PATH.", "command -v curl"),
    ("network_available",
     "An HTTPS URL is reachable; probed only when SDD_NETWORK_PROBE_URL is set.",
     "curl -sfI $SDD_NETWORK_PROBE_URL"),
]
FACTS_SOURCE = "detect_facts.sh (artifact sdd-detect-facts)"

# Configuration facts shared by the health cards' facts files.
CARD_FACTS = [
    ("repo_root", "Repository root, relative to tests/sorrel/sdd (default ../../..)."),
    ("roots", "Directories or files to scan, relative to repo_root, space separated. A missing root fails the card."),
    ("extensions", "File extensions to scan (with the dot); Makefile-like files by name."),
    ("skip_dirs", "Directory names never entered (.git, node_modules, build, ...)."),
    ("exclude", "Path substrings of files to leave out (e.g. tests/sorrel/sdd/)."),
    ("name_pattern", "ECMAScript regex the file name must match (test files for the assertion card)."),
    ("min_score", "Lowest acceptable score: @Results <key>_score >= min_score."),
    ("baseline_<key>", "Score measured by `make baseline`; the health table shows the change against it."),
    ("full_score_density", "Findings per 1000 lines of code still scoring 100 (density-scored cards)."),
    ("zero_score_density", "Findings per 1000 lines of code scoring 0 (density-scored cards)."),
    ("weight", "Weight of the card's scores in the overall health (default 1; 0 leaves them out)."),
    ("max_details", "How many findings the card lists (default 10)."),
]

ENTRIES = [
    {"key": "sdd-empirical-health", "kind": "rule", "priority": 9,
     "title": "SDD cards measure and score the codebase; facts hold the thresholds",
     "body": (
         "An SDD card is a C++ program that measures a property of the codebase (placeholders, "
         "hard-coded values, source length, assertion strength, error handling, ...), prints the "
         "measured values and a 0-100 <key>_score, and lists the worst findings. It does not decide "
         "pass or fail: its @Results compare the values with thresholds in its facts file "
         "(facts/<card>.facts), e.g. `@Results placeholder_score >= min_score`. card_runner reports "
         "every score and the weighted overall health."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-facts-per-card", "kind": "rule", "priority": 8,
     "title": "Give every SDD card its own facts file",
     "body": (
         "Declare it with `// @Facts <name>.facts`. It holds the card's scan roots, patterns, "
         "scoring parameters and thresholds as `Is key = value` lines, so a project tunes a card "
         "by editing text, never the card. Environment facts (tools, platform) are generated "
         "separately by detect_facts.sh into facts/detected.facts and only select which cards run "
         "(@Is, @Needs)."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-baseline-ratchet", "kind": "guideline", "priority": 7,
     "title": "Record a baseline and raise thresholds as health improves",
     "body": (
         "Run `make baseline` once the suite is set up: the measured scores are written to the "
         "facts files as baseline_<key> and every later run shows the change. Set min_score a "
         "little below the baseline so new problems fail the run, and raise it whenever the code "
         "improves; never lower it to make a run pass."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-self-test-cards", "kind": "rule", "priority": 8,
     "title": "Prove every measuring card can detect what it measures",
     "body": (
         "A card that never finds anything looks the same as a healthy codebase. Keep a self-test "
         "card (measure_health_card_detection) that plants a known number of findings in temporary "
         "fixtures, runs the cards on them and requires detection_score = 100 and no false "
         "positives on clean fixtures. Add fixtures when you add a pattern."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-generate-facts", "kind": "rule", "priority": 7,
     "title": "Generate environment facts instead of writing them",
     "body": (
         "detect_facts.sh (run by `make run`) probes the environment. Hand-written environment "
         "facts drift: in quanta_tissu they said the web backend was running when it was not, "
         "so cards ran against nothing."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-start-from-kb", "kind": "instruction", "priority": 7,
     "title": "Start an SDD suite from the knowledge base artifacts",
     "body": (
         "Run `python3 -m quanta_synapse.knowledge_base sdd-init <repo>`: it writes "
         "sdd_restrictions.md, the checkins and checkouts, card_runner, the Makefile, "
         "detect_facts.sh, .gitignore, the health cards with sdd_health.h and one facts file "
         "per card. Adjust roots and thresholds in the facts files, run "
         "`make -C tests/sorrel/sdd baseline`, then add project cards for project requirements."),
     "tags": ["testing", "sdd", "knowledge-base"]},
    {"key": "sdd-cards-cpp-only", "kind": "rule", "priority": 6,
     "title": "Write SDD cards in C++",
     "body": (
         "Cards and the runner are C++17 with the standard library and POSIX only, so the suite "
         "builds anywhere g++ and make exist. A card may call scripts or tools (a project's own "
         "checker, a generator's --check) and count what they report."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-local-probes", "kind": "guideline", "priority": 5,
     "title": "Put project-specific environment probes in detect_facts.local.sh",
     "body": (
         "detect_facts.sh holds the standard environment facts (kb_sdd_facts) and sources "
         "detect_facts.local.sh, so the shared script can be updated from the knowledge base "
         "without losing a project's probes."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-record-results", "kind": "instruction", "priority": 6,
     "title": "Record SDD runs and health in the knowledge base",
     "body": (
         "After `make run`, store the results with `sdd-record --project <p> --results "
         "tests/sorrel/sdd/results.json`. `sdd-status` shows the latest overall health and "
         "scores of every project, and `sdd-status --project <p> --history` the trend."),
     "tags": ["testing", "sdd", "knowledge-base"]},
    {"key": "sdd-behaviour-elsewhere", "kind": "guideline", "priority": 5,
     "title": "Keep behaviour tests out of the SDD suite",
     "body": (
         "Pass/fail behaviour checks (a scenario works, a suite passes) belong to unit, "
         "integration or BDD tests (quanta_synapse: tests/scenarios/run_all.sh). "
         "The SDD suite measures structure and robustness and scores them."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-tune-facts-first", "kind": "guideline", "priority": 6,
     "title": "Fix a card's misreport in its facts first, in the card only when it is general",
     "body": (
         "When a health card reports something acceptable, decide which it is. A project "
         "convention (a documented development token, XML namespace URLs, HTTP status codes, "
         "a template directory) goes in the card's facts file (allowed, allowed_numbers, exclude, "
         "assertion_helpers) with a comment saying why. A pattern that is wrong for every project "
         "(a #define of a CHECK macro counted as an assertion, `assert a == b and c is not None` "
         "counted as weak, a helper `def testing_counts()` counted as a test) is fixed in the "
         "card in the knowledge base artifact, with a clean fixture in the self-test card so it "
         "stays fixed."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-scope-scans", "kind": "guideline", "priority": 6,
     "title": "Scope each card's scan to the code it judges",
     "body": (
         "List the code directories as roots instead of the whole repository once the layout is "
         "known. Exclude the SDD suite and the sources of shared SDD tooling (they name the "
         "patterns they look for), vendored and generated code. Scan tests only for assertion "
         "strength; exclude them from the hard-coded values card, where fixtures legitimately "
         "hold literal values."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-density-small-codebases", "kind": "guideline", "priority": 5,
     "title": "Expect harsh density scores on small codebases",
     "body": (
         "Density scores count findings per 1000 lines, so one magic number in a 15-line file "
         "scores 0. In a young or small repository, judge by the counts and the findings list, "
         "raise zero_score_density, or set min_score from the first baseline; tighten the facts "
         "as the code grows."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-scores-are-codebase-health", "kind": "rule", "priority": 6,
     "title": "Name only codebase properties *_score",
     "body": (
         "card_runner averages every value ending in _score into the overall health. A check of "
         "the checkers (a self-test's detection rate) or a pass/fail consistency count is not "
         "codebase health: name it *_rate, or give its card weight 0 in its facts file."),
     "tags": ["testing", "sdd"]},
    {"key": "sdd-explain-ignored-errors", "kind": "guideline", "priority": 5,
     "title": "Say why when a handler turns an error into a default",
     "body": (
         "`except ValueError: return None` hides a failure unless the reader knows the caller "
         "treats None as 'unknown'. Put that reason in a comment on the handler; "
         "measure_error_handling counts handlers without one as silent. In quanta_synapse this "
         "was the only kind of finding the card reported."),
     "tags": ["testing", "sdd", "error-handling"]},
    {"key": "sdd-conditions-and", "kind": "guideline", "priority": 4,
     "title": "Combine card preconditions with several @Is lines",
     "body": (
         "All @Is and @Needs lines of a card must hold for it to run. Use @Is for environment "
         "state (python3_available == true) and @Needs for required tools."),
     "tags": ["testing", "sdd"]},
]


def generated_block():
    out = [BEGIN, "-- Portable SDD tooling: write these files with",
           "--   python3 -m quanta_synapse.knowledge_base artifact <artifact> --output <location>"]
    for a in ARTIFACTS:
        with open(os.path.join(HERE, "artifacts", "sdd", a["file"]), encoding="utf-8") as f:
            content = f.read()
        out.append(insert("kb_test_artifacts", {
            "template": TEMPLATE, "artifact": a["artifact"], "method": "sdd",
            "sort_order": a["sort_order"], "name": a["name"], "location": a["location"],
            "purpose": a["purpose"], "format": a["format"], "conventions": a["conventions"],
            "skeleton": content}) + "\n")
    for i, (fact, meaning, probe) in enumerate(FACTS, 1):
        out.append(insert("kb_sdd_facts", {"template": TEMPLATE, "fact": fact, "sort_order": i,
                                           "meaning": meaning, "probe": probe, "source": FACTS_SOURCE}) + "\n")
    for i, (fact, meaning) in enumerate(CARD_FACTS, len(FACTS) + 1):
        out.append(insert("kb_sdd_facts", {"template": TEMPLATE, "fact": fact, "sort_order": i,
                                           "meaning": meaning, "probe": "",
                                           "source": "health card facts files (facts/<card>.facts)"}) + "\n")
    for e in ENTRIES:
        out.append(insert("kb_entries", {
            "template": TEMPLATE, "template_key": e["key"], "kind": e["kind"], "title": e["title"],
            "body": e["body"], "scope": schema.GLOBAL_SCOPE, "tags": schema.encode_tags(e["tags"]),
            "priority": e["priority"], "status": "active", "author": f"template:{TEMPLATE}",
            "source_task": "", "superseded_by": "", "version": 1, "created_at": AUTHORED,
            "updated_at": AUTHORED}) + "\n")
    out.append(END)
    return "\n".join(out)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    with open(SQL, encoding="utf-8") as f:
        text = f.read()
    if BEGIN not in text or END not in text:
        print(f"error: markers not found in {SQL}", file=sys.stderr)
        return 1
    start = text.index(BEGIN)
    end = text.index(END) + len(END)
    new = text[:start] + generated_block() + text[end:]
    if new == text:
        if args.check:
            print("testing_kb.tissql SDD tooling is up to date")
        return 0
    if args.check:
        print("testing_kb.tissql SDD tooling is stale (run sync_artifacts.py)", file=sys.stderr)
        return 1
    with open(SQL, "w", encoding="utf-8") as f:
        f.write(new)
    print("updated testing_kb.tissql")
    return 0


if __name__ == "__main__":
    sys.exit(main())
