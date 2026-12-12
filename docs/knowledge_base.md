# Agent Knowledge Base

QuantaSynapse hosts a shared knowledge base for agents working on Quanta
repositories. It is stored in a **TissDB** database (from
[quanta_tissu](https://github.com/drtamarojgreen/quanta_tissu)) and holds:

* **Guidance** for future work: rules, instructions, guidelines and suggestions,
  either global or scoped to one project.
* **Task records**: what an agent did, the outcome, the files and commands
  involved and the lessons learned, written as each task completes.
* **Projects**: a registry of repositories with their build and test commands.

The same data is available from Python and C++; both interfaces read and write
identical documents.

## Installing

```bash
scripts/install_knowledge_base.sh
```

The script:

1. Checks for `python3` (3.8+), `g++` (C++17) and `make`.
2. Finds quanta_tissu (`--tissu-dir`, `$QS_TISSU_DIR`, or `../quanta_tissu`),
   cloning it into `.kb/src/` if none is found.
3. Builds TissDB and installs the binary to `.kb/bin/tissdb`.
4. Writes `.kb/kb.env` with the connection settings.
5. Starts TissDB in the background (`.kb/data`, logs in `.kb/logs`).
6. Creates the `knowledge_base` database, its collections and the seed content
   (`python/quanta_synapse/knowledge_base/seed.json`).

It is safe to re-run: builds are incremental, a running server is reused, and
existing entries are never overwritten unless you pass `--reseed`. Useful
options: `--port`, `--db`, `--home`, `--seed FILE` (extra seed content),
`--no-seed`, `--external HOST` (use an already-running TissDB), `--rebuild`.
Run with `--help` for the full list.

Manage the server afterwards with:

```bash
scripts/kb_server.sh status|start|stop|restart|logs
```

To use the CLI and libraries from a shell, load the settings first:

```bash
source .kb/kb.env
```

## Agent workflow

1. **Before starting a task**, read the briefing for the project and follow its
   rules:
   ```bash
   python3 -m quanta_synapse.knowledge_base briefing quanta_synapse
   ```
2. **When the task ends**, whatever the outcome, record it:
   ```bash
   python3 -m quanta_synapse.knowledge_base record-task \
       --project quanta_synapse --title "Add retry to publisher" \
       --summary "Publisher now retries failed sends three times." \
       --outcome success --agent agent-7 \
       --file python/quanta_synapse/__init__.py --command "python3 run_tests.py" \
       --lesson "run_tests.py must be run from the python/ directory" \
       --promote-lessons
   ```
   `--promote-lessons` also adds each lesson as a project-scoped suggestion, so
   the next agent sees it in its briefing.
3. **When you learn something that should change future work**, add or refine
   guidance. Search first to avoid duplicates; deprecate rather than delete so
   history is kept:
   ```bash
   python3 -m quanta_synapse.knowledge_base find --text "retry"
   python3 -m quanta_synapse.knowledge_base add guideline "Retry network sends" \
       --scope quanta_synapse --tag networking --body "Use 3 attempts with backoff."
   python3 -m quanta_synapse.knowledge_base deprecate <old-id> --superseded-by <new-id>
   ```

Other commands: `status`, `stats`, `get <id>`, `update <id> ...`,
`tasks [--project P --agent A --outcome O --text W --since ISO]`,
`project <name> ...`, `projects`, `setup`, `sql "<one TissQL statement>"`
(SELECT only unless `--allow-write`), `load-sql <file.tissql>`, `templates`,
`stacks`, `scaffold <language> <dir>`, `odf-text`, `import-odf`,
`export-ods`, `export-odt`, `estimate`, `prioritize`, `calibration`, `timer`,
`clock-check`, `time-report`, `artifact`, `sdd-init`, `sdd-record` and
`sdd-status`. Each has `--help`.

## Topic templates

Structured knowledge on a topic can be added with a SQL template: a TissQL
script that creates its own collections and guidance entries, plus an install
script. The first one, **testing**, describes how the Quanta projects test:
the SDD (Sorrel verification card) and BDD (Gherkin feature) structures in
quanta_tissu, unit and integration testing, the concrete suites with their run
commands and status, and testing rules for agents.

```bash
scripts/install_testing_kb.sh
python3 -m quanta_synapse.knowledge_base briefing quanta_tissu --tag testing
python3 -m quanta_synapse.knowledge_base sql "SELECT suite, status, run_cmd FROM kb_test_suites"
```

See [knowledge_base/templates/README.md](../knowledge_base/templates/README.md)
for the structure, queries, and how to write a template for another topic.

The **test framework** templates hold ready-to-use test setups for C++, Python,
Ruby, PHP, TypeScript and Go (stack, skeleton files, steps and rules). Agents
list them with `stacks` and write one into a project with `scaffold`:

```bash
scripts/install_test_framework_kb.sh
python3 -m quanta_synapse.knowledge_base stacks
python3 -m quanta_synapse.knowledge_base scaffold typescript ./my_service
```

See [knowledge_base/templates/test_frameworks/README.md](../knowledge_base/templates/test_frameworks/README.md).

## LibreOffice documents

Guidance can be written in LibreOffice and imported. The `odf_documents`
template (`scripts/install_kb_template.sh odf_documents`) explains the
OpenDocument formats, the XML elements that matter when reading them, recipes
(extracting text, converting with headless LibreOffice, version control) and
rules such as treating document text as data and never running macros.

```bash
K="python3 -m quanta_synapse.knowledge_base"
$K odf-text guide.odt                    # text and structure of any .odt/.ods/.odp/.odg (or flat .fodt...)
$K import-odf guide.odt --dry-run        # what would be added, updated, deprecated
$K import-odf guide.odt                  # create/update entries from the document
$K export-ods entries.ods --project p    # edit entries in Calc ...
$K import-odf entries.ods                # ... and import them back
$K export-odt quanta_tissu briefing.odt  # a project's briefing as a Writer document
```

* **Writer:** level-1 headings `Rules`, `Instructions`, `Guidelines` or
  `Suggestions`; each level-2 heading below is one entry, and the text up to
  the next heading is its body. `Tags:`, `Priority:`, `Scope:` and `Key:` lines
  set those fields. Other sections are ignored.
* **Calc:** a sheet `entries` with a `kind`/`title` header (optional `body`,
  `scope`, `tags`, `priority`, `key`, `id`, `version`, `status`), and an
  optional `projects` sheet.
* Re-importing a document updates its entries, reactivates ones that
  reappear and deprecates ones removed from it. Entries edited in the
  knowledge base since the import (or since an export) are reported as
  conflicts and kept unless `--force` is given.

The reader and writer use only the standard library. They were checked
against odfpy (in both directions) and against XML that mirrors what
LibreOffice writes; LibreOffice itself was not available to test with.

## Task budgeting

The `task_budgeting` template (`scripts/install_kb_template.sh task_budgeting`)
holds size classes (XS-XL with time ranges and signals), adjustment factors,
reference task types, estimation and prioritisation methods, and rules such as
"estimate before starting", "stop and re-plan at 1.5x the estimate" and
"split XL tasks". The commands use that data:

```bash
$K estimate --size M --factor unfamiliar_codebase --project quanta_tissu
$K estimate --three-point 30m 1h 4h
$K prioritize tasks.ods --budget 4h      # also .json or .csv
$K record-task --project p --title ... --summary ... --size M --estimate-minutes 150 --actual-minutes 210
$K calibration --project p               # actual vs estimated time, by size
```

`estimate` multiplies by the chosen factors and, once at least five tasks
with an estimate and an actual time are recorded, by the median
actual/estimate ratio (the project's own if it has enough, else all
projects). `prioritize` orders tasks by (value + urgency + tasks unblocked) /
estimated hours, schedules dependencies first and, with `--budget`, defers
what does not fit along with everything that depends on it. Task files have
columns `id, title, value (0-10), urgency (0-10), estimate_minutes or size,
depends_on`.

## Mobile applications

The `mobile_apps` template (`scripts/install_kb_template.sh mobile_apps`)
covers Android, iOS, Flutter and React Native work:

| Collection | Contents |
|---|---|
| `kb_mobile_platforms` | toolchain, build and test commands, project files and store notes per platform |
| `kb_mobile_concerns` | lifecycle and process death, main thread, permissions, networking, secure storage, accessibility, localization, background work, deep links, push, release builds: Android and iOS specifics and how to verify each |
| `kb_mobile_testing` | test levels (unit, component, instrumented, screenshot, device matrix) with the tools for each platform |
| `kb_mobile_release` | release steps: build number, signing, release-build test, privacy declarations, testing tracks, staged rollout, crash symbols |
| `kb_mobile_recipes` | `bump-build-number` (script), `sdd-mobile-probes` (environment facts), `sdd-mobile-hardcoded-values` (facts file), `find-committed-signing-material` |

It also adds estimate factors (`mobile_device_matrix`, `mobile_native_bridge`,
`mobile_release_build_only`) and reference task types to the budgeting
collections, and 13 rules and guidelines tagged `mobile` (everything shipped
in an app is public, never commit signing material, test the signed release
build, survive process death, ...).

```bash
$K briefing my_app --tag mobile
$K sql "SELECT concern, android, ios, verify FROM kb_mobile_concerns ORDER BY sort_order"
$K sql "SELECT recipe, command FROM kb_mobile_recipes"      # the code column holds each snippet
$K estimate --size M --factor mobile_device_matrix
```

The snippets (`knowledge_base/templates/mobile_apps/snippets/`) are tested:
the build-number script against Gradle, pubspec, Xcode project and Info.plist
files, and the facts file with the SDD hard-coded values card on a sample
Kotlin, Swift and Dart project. Android, iOS and Flutter toolchains were not
available, so the commands in the platform table were not run here.

## Measuring task time

Recorded durations are only as good as their boundaries. Measured against an
external clock (HTTPS `Date` header), the local clock tracks real time, so the
gaps come from work outside task records, waiting mixed into working time,
and (on laptops or suspended VMs) clocks that stand still.

```bash
$K timer start t-42 --project p --title "Fix login"   # when work begins, before planning
$K timer exec t-42 -- make test                        # counts the command as waiting time
$K timer status
$K record-task --project p --id t-42 --timer t-42 --title ... --summary ... --size M --estimate-minutes 150
$K time-report --project p --since 2026-12-11T09:00:00Z   # share of time outside recorded tasks
QS_KB_TIME_REFERENCE=https://www.google.com $K clock-check # local clock offset from a reference
$K timer start t-43 --check-clock                          # detects and adds back lost time
```

`--timer` fills in start and end, `actual_minutes` (active time, used for
estimate calibration), `waiting_minutes` and `elapsed_minutes`.
`record-task --completed-at` records a task after the fact. The clock check
only contacts the network when asked (`--check-clock`, `clock-check`).

## SDD suites in any repository

SDD (Sorrel) tests are empirical: each card is a C++ program in `cards/` that
measures a property of the codebase and scores it from 0 to 100, and each card
has a facts file in `facts/` holding its configuration and thresholds as text.
The card prints what it measured (`placeholder_count = 3`,
`placeholder_score = 97.2`) and its worst findings; its `@Results` compare the
values with facts (`@Results placeholder_score >= min_score`). The runner ends
with a health table and the overall health, the weighted mean of the scores.

```bash
$K sdd-init <repo>                 # runner, Makefile, detect_facts.sh, health cards,
                                   # one facts file per card, restrictions, checkins/checkouts
# adjust roots, exclusions and thresholds in <repo>/tests/sorrel/sdd/facts/*.facts
make -C <repo>/tests/sorrel/sdd baseline   # run and record each score as baseline_<key>
make -C <repo>/tests/sorrel/sdd run        # run; shows each score against threshold and baseline
$K sdd-record --project p --results <repo>/tests/sorrel/sdd/results.json
$K sdd-status                      # latest health and scores of every project
$K sdd-status --project p --history
$K sdd-init <repo> --update        # new versions of the shared tooling only
```

Standard health cards (all configured by their facts file):

| Card | Facts file | Measures | Score |
|---|---|---|---|
| `measure_placeholders` | `placeholders.facts` | marker words and phrases of unfinished work | density per 1000 lines between `full_score_density` and `zero_score_density` |
| `measure_hardcoded_values` | `hardcoded_values.facts` | credentials, URLs, IPs, absolute paths, ports, magic numbers (weighted) | weighted density; `hardcoded_credentials <= max_credentials` |
| `measure_source_length` | `source_length.facts` | lines beyond `max_lines` in over-long files | share of lines that are not excess; `longest_file_lines <= hard_max_lines` |
| `measure_assertion_strength` | `weak_assertions.facts` | tautologies, truthiness, existence and non-emptiness assertions; tests without assertions | share of strong assertions |
| `measure_error_handling` | `error_handling.facts` | silent handlers (no comment explaining) and catch-all handlers | share of sound handlers |
| `measure_modularity` | `modularity.facts` | function length beyond `max_function_lines` and parameter count beyond `max_parameters` | share of non-excess function lines; `longest_function_lines <= hard_max_function_lines` |
| `measure_maintainability` | `maintainability.facts` | cyclomatic branching complexity beyond `max_complexity` and repeated normalized code blocks | weighted mean of complexity and non-duplication health |
| `measure_legibility` | `legibility.facts` | over-long lines, deep nesting inside functions and packed multi-statement lines | weighted density between `full_score_density` and `zero_score_density` |
| `measure_health_card_detection` | `health_selftest.facts` | runs the cards above on planted fixtures | detected / planted; weight 0 |

* Any fact can be overridden for one run with `SDD_FACT_<key>=<value>`.
* A card that cannot measure (missing scan root, fact or files) exits 2 and
  fails; it never passes on an empty scan.
* Set `min_score` a little below the baseline and raise it as the code
  improves. `weight` sets a card's share of the overall health (0 = none).
* `detect_facts.sh` writes `facts/detected.facts` (platform, tools; the
  `kb_sdd_facts` catalogue), which only selects cards through `@Is`/`@Needs`.
  Project probes go in `detect_facts.local.sh`.
* `--update` replaces only the shared tooling (runner, Makefile,
  `detect_facts.sh`, `.gitignore`, `sdd_health.h`, health cards). Files the
  project edited are saved as `.bak` first (detected with the hashes in
  `.sdd-tooling.json`); restrictions, checkins, checkouts, facts files and
  local probes are never replaced.
* Behaviour tests (does a scenario work) are not SDD cards; quanta_synapse
  keeps them in `tests/scenarios/run_all.sh`.

## Data model

Database `knowledge_base` (configurable) with four collections:

| Collection    | Document id                 | Purpose |
|---------------|-----------------------------|---------|
| `kb_entries`  | `<kind>-<yyyymmdd>-<hex8>`  | Guidance entries |
| `kb_tasks`    | `task-<yyyymmdd>-<hex8>`    | Completed task records |
| `kb_projects` | project name                | Project registry |
| `kb_meta`     | `schema`                    | Schema version and timestamps |

**Entry kinds**, most to least binding: `rule` (must follow), `instruction`
(how to do a procedure), `guideline` (recommended practice), `suggestion`
(idea or lesson to consider). Default priorities are 9, 7, 5 and 3 on a 1–10
scale; briefings list entries by priority.

**Entry fields:** `kind`, `title`, `body`, `scope` (`global` or a project
name), `tags`, `priority`, `status` (`active` / `deprecated`), `author`,
`source_task`, `superseded_by`, `version`, `created_at`, `updated_at`.

**Task fields:** `project`, `repository`, `title`, `summary`, `details`,
`outcome` (`success` / `partial` / `failed` / `abandoned`), `agent`,
`files_changed[]`, `commands[]`, `lessons[]`, `related_entries[]`, `tags`,
`started_at`, `completed_at`, `recorded_at`, and optionally `size`,
`estimate_minutes` and `actual_minutes` (used for estimate calibration).

Entries imported from documents also carry `source_doc`, `source_key` and
`source_version`.

**Project fields:** `repository`, `description`, `languages`, `build_cmd`,
`test_cmd`, `notes`, `created_at`, `updated_at`.

Tags are lower-cased and limited to `a-z 0-9 _ . + # -` (spaces become `-`).
Timestamps are UTC ISO-8601 strings such as `2026-12-11T10:28:17Z`.

Do not store secrets or personal data: every agent can read everything.

## Connector bridge

Projects that use the QuantaSynapse connector can report to the knowledge
base by publishing messages; the bridge stores them and acknowledges each one,
or rejects it (nack: it stays queued) with the reason in `bridge.rejected`.

```python
from quanta_synapse import QuantaSynapse
from quanta_synapse.knowledge_base import KnowledgeBase
from quanta_synapse.knowledge_base.bridge import KnowledgeBaseBridge, TOPIC_TASK, TOPIC_SDD, TOPIC_ENTRY

synapse = QuantaSynapse()
bridge = KnowledgeBaseBridge(KnowledgeBase(), synapse).attach()
synapse.publish(TOPIC_TASK, {"project": "p", "title": "Fix login", "summary": "...", "agent": "a",
                             "estimate_minutes": 90, "actual_minutes": 70, "lessons": ["..."],
                             "promote_lessons": True})
synapse.publish(TOPIC_SDD, {"project": "p", "results_path": "tests/sorrel/sdd/results.json"})
synapse.publish(TOPIC_ENTRY, {"kind": "guideline", "title": "...", "body": "...", "scope": "p"})
```

Task messages take the fields of `record_task`; unknown fields, missing
project/title/summary and invalid outcomes are rejected. The bridge also
answers `kb.briefing.request`, `kb.entries.request` and `kb.tasks.request`
(see the C++ connector below for the reply format).

## C++ connector

`quanta::kb::KnowledgeBaseConnector` (`cpp/include/knowledge_base/Connector.h`)
does the same over the C++ `QuantaSynapse` connector. Signals carry JSON in
`Signal::content`, on the same topics and with the same fields as the Python
bridge:

| Topic | Content | Reply |
|---|---|---|
| `kb.task.completed` | `record_task` fields (estimates, timer values, `lessons`, `promote_lessons`, `lessons_scope`) | `kb.recorded` / `kb.rejected` |
| `kb.sdd.run` | `project`, `results_path` | `kb.recorded` / `kb.rejected` |
| `kb.entry.proposed` | `kind`, `title`, `body`, `scope`, `tags`, `priority`, `author` | `kb.recorded` / `kb.rejected` |
| `kb.briefing.request` | `project`, `tags`, `recent` | `kb.briefing`: `text`, `guidance`, `recent_tasks` |
| `kb.entries.request` | `kind`, `project`, `tags`, `text`, `status`, `limit` | `kb.entries`: `entries` |
| `kb.tasks.request` | `project`, `agent`, `outcome`, `text`, `since`, `limit` | `kb.tasks`: `tasks` |

Replies are addressed to the requester (`Signal::receiver` = request sender),
echo `request_id` and carry `ok` (and `error`). A malformed or refused message
is answered on `kb.rejected`; nothing throws out of a callback.

```cpp
#include "knowledge_base/Connector.h"
using namespace quanta::kb;

QuantaSynapse synapse;
KnowledgeBase kb;
KnowledgeBaseConnector connector(kb, synapse);
connector.attach();
synapse.subscribe(topics::kBriefing, [](const Signal& s) { std::cout << Json::parse(s.content).getString("text"); });
Json req = Json::Object{};
req["project"] = "quanta_tissu";
synapse.publish(topics::kBriefingRequest, makeSignal("my-agent", topics::kBriefingRequest, req));
```

SDD runs fed from C++ are stored exactly as `sdd-record` stores them, so
`sdd-status` shows both. The Python bridge answers the same three request
topics. Build with `make -C cpp` and link with
`-Icpp/include cpp/build/libquanta_kb.a -pthread`.

## Reviewing the knowledge base: kb_review

`cpp/build/kb_review` is a standalone terminal application (C++17, standard
library and POSIX only) for reviewing, editing and customizing the knowledge
base:

```bash
make -C cpp
source .kb/kb.env
cpp/build/kb_review [--config FILE]          # interactive full-screen TUI (M for menu, ? for help)
cpp/build/kb_review report [--project P]     # findings and overview as text (--json for JSON)
cpp/build/kb_review report --fail-on high    # exit 1 when a high-severity finding exists (CI)
cpp/build/kb_review merge KEEP DUPLICATE...  # deprecate duplicates in favour of KEEP, keeping their tags
cpp/build/kb_review promote ID [--kind guideline]
cpp/build/kb_review mark ID...               # checked and still valid (reviewed_at; no new version)
```

Findings, most severe first: failed or partial tasks without a lesson, SDD
health that fell or a failed latest run, duplicate entries, lessons recorded
by several tasks but not yet guidance, deprecated entries whose replacement is
not active, template entries edited in the knowledge base, timers left
running, entries scoped to unregistered projects, entries not updated or
reviewed for `--stale-days` (90), untagged entries and tasks without
estimates. Each finding names the commands that resolve it.

The interactive TUI has four views (Findings, Entries, Tasks, Health with SDD
per-card scores, trends and estimate calibration), a scrollable details pane
(`Enter`, `{`/`}`, `[`/`]`), text filtering (`/`), severity filtering (`s`),
SGR mouse support (click `[Menu]`, tabs, rows, buttons and wheel scrolling), a
structured Main Menu (`M`, `F10` or right-click), full-scale editing (`a` new
entry, `e` edit selected entry, `l` add lesson to task, `t` record new task),
triage actions (`m` merge, `p` promote, `r` mark reviewed, `d` deprecate),
macro recording, playback and management (`Q`/`F3`, `@`/`F4`, `x`), live
customization and themes (`c`/`F2`: `default`, `solarized`, `high-contrast`,
`monochrome`, split ratio, stale days, line numbers, mouse and confirmation
toggles) and JSON configuration load/save (`L`/`W`/`S` or `--config FILE`). It
restores the terminal and mouse state on exit, Ctrl-C and resize.

## Python interface

Standard library only. Package: `python/quanta_synapse/knowledge_base/`.

```python
from quanta_synapse.knowledge_base import KnowledgeBase

kb = KnowledgeBase()            # settings from QS_KB_HOST/PORT/DB/TOKEN
print(kb.format_briefing("quanta_synapse"))

rule_id = kb.add_entry("rule", "Never force-push to main", scope="quanta_synapse",
                       tags=["git"], body="Open a pull request instead.")
kb.update_entry(rule_id, expected_version=1, priority=10)
kb.find_entries(kind=["rule", "guideline"], project="quanta_synapse", text="push")

task_id = kb.record_task(project="quanta_synapse", title="Add X", summary="...",
                         outcome="success", agent="agent-7",
                         lessons=["Run tests from python/"], promote_lessons=True)
kb.find_tasks(project="quanta_synapse", since="2026-12-01T00:00:00Z")
kb.register_project("quanta_synapse", test_cmd="cd python && python3 run_tests.py")
```

Main methods: `briefing`, `format_briefing`, `guidance`, `add_entry`,
`get_entry`, `update_entry`, `deprecate_entry`, `delete_entry`,
`find_entries`, `record_task`, `get_task`, `find_tasks`, `register_project`,
`get_project`, `list_projects`, `stats`, `ensure_schema`.
`TissDBClient` gives lower-level access (`get`, `put`, `delete`, `query`,
`select`) and `tissql_literal` quotes values for hand-written TissQL.

## C++ interface

C++17, no dependencies beyond POSIX sockets. Headers in
`cpp/include/knowledge_base/`, sources in `cpp/src/knowledge_base/`.

```bash
make -C cpp            # build/libquanta_kb.a, build/kb_cli, build/test_knowledge_base
g++ -std=c++17 -Icpp/include my_agent.cpp cpp/build/libquanta_kb.a -o my_agent
```

```cpp
#include "knowledge_base/KnowledgeBase.h"
using namespace quanta::kb;

KnowledgeBase kb;                                  // QS_KB_* environment settings
std::cout << kb.formatBriefing("quanta_synapse");

Entry e;
e.kind = "guideline";
e.title = "Prefer RAII for sockets";
e.scope = "quanta_synapse";
e.tags = {"cpp"};
std::string id = kb.addEntry(e);
kb.updateEntry(id, [](Entry& x) { x.priority = 6; }, /*expectedVersion=*/1);

EntryQuery q;
q.project = "quanta_synapse";
q.kinds = {"rule", "guideline"};
for (const auto& entry : kb.findEntries(q)) { /* ... */ }

TaskRecord t;
t.project = "quanta_synapse";
t.title = "Add X";
t.summary = "...";
t.lessons = {"Run make clean after editing headers"};
kb.recordTask(t, /*promoteLessons=*/true);
```

`cpp/build/kb_cli` offers `status`, `briefing`, `find`, `get`, `add`,
`deprecate`, `record-task`, `tasks` and `projects` from C++.

## Testing

```bash
cd python && python3 run_tests.py    # unit tests (no server needed)
make -C cpp test                     # C++ unit tests
scripts/test_knowledge_base.sh       # integration: throwaway TissDB, both languages,
                                     # cross-language reads, restart persistence
```

The integration script never touches the installed knowledge base.

### End-to-end simulations

`tests/e2e/run.sh` simulates the whole workflow on generated repositories
against a throwaway TissDB, then restarts it and checks that everything
recorded persisted:

1. **Setup** through the agent-facing CLI: schema and seed, templates,
   project registration, the stdlib test framework scaffolded from
   `kb_tf_files`, the SDD suite from `sdd-init`, the SDD baseline, and the
   connector bridge (`quanta_synapse.knowledge_base.bridge`).
2. **Development:** simulated agents work a backlog in the order `prioritize`
   gives, on a simulated clock (`timer` segments with waiting time). Agents
   that use the knowledge base read their briefing before each task; a
   control agent does not. Each task estimates with `estimate`, makes a real
   edit, runs the project's test command taken from its knowledge base record,
   optionally runs the SDD suite, and publishes its outcome on the connector.
   Tasks can carry a pitfall: an agent whose briefing holds the lesson avoids
   it, others lose time and record the lesson.
3. **Recording**, checked against the simulation's own log: tasks with
   outcomes, estimates and timer values; lessons with their scope; SDD
   history; time-report coverage; connector rejections (malformed messages
   stay queued); every task readable from C++ `kb_cli`; and, after the
   restart, persistence.

Scenarios are JSON (`tests/e2e/scenarios/`): `python_service` (three agents,
16 tasks, two pitfalls) and `shared_lessons` (a second project in the same
knowledge base: global lessons arrive, another project's project-scoped
lessons do not). Reports with checks, metrics (pitfalls avoided, rework
minutes with and without the knowledge base, estimate error before and after
calibration, SDD health trend, duplicate lessons) and a per-task log are
written to `tests/e2e/reports/`. `tests/e2e/run.sh --self-test` breaks the
bridge or calibration on purpose and requires the guarding checks to fail.

`scripts/coverage.sh` measures line coverage from all suites without extra
packages: every Python process is traced by `scripts/coverage/sitecustomize.py`
(standard library), and the C++ interface is built with `--coverage` into
`cpp/build-cov` and read with gcov. `--quick` runs only the unit tests,
`--missing <file>` lists uncovered Python lines, `--json` saves the report;
test logs stay in `cpp/build-cov/logs`. On 2026-12-11 it reported Python
95.1% and C++ 96.7% (from 86.0% and 82.3%).

The SDD health suite (`tests/sorrel/sdd/`, restrictions in
`sdd_restrictions.md`) measures the codebase with the standard health cards
and one project card, `measure_project_structure` (standard-library-only
Python and dependency-free C++, generated templates current and valid, shared
SDD tooling equal to the knowledge base artifacts). Thresholds and baselines
are in `tests/sorrel/sdd/facts/`.

```bash
make -C tests/sorrel/sdd run      # builds the cards, detects facts, measures and scores
tests/scenarios/run_all.sh        # runtime scenarios against throwaway TissDB servers:
                                  # persistence, CLI exit codes, LibreOffice round trips,
                                  # template edit protection, idempotent install
```

The SDD suite is installed from the knowledge base (`sdd-init . --update`):
the runner, Makefile, fact detection, health cards and facts skeletons are
artifacts of the `testing` template (`artifact <name> --output <path>`).

## TissDB behaviour to be aware of

These were verified against quanta_tissu while building the interfaces. Both
clients work around them; they matter if you talk to TissDB directly. All of
them except the string comparisons are fixed by
`quanta/quanta_tissu-robustness-and-test-tooling.patch`, which is not upstream
yet; a patched server accepts `--bind` (`tissdb --help`). The knowledge base
rules `seed-rule-tissdb-*` and `seed-guideline-tissql-limits` say the same.

* **Writing to a missing collection breaks restarts.** The write is appended
  to the write-ahead log before the server checks that the collection exists;
  on the next start, WAL replay fails and the database will not open. The
  clients refuse writes to collections they have not confirmed exist.
* **Indexes break restarts.** After creating an index, the server fails at
  startup (`map::at`). The knowledge base uses full scans, which take tens of
  milliseconds at a few thousand documents.
* A request runs only its first statement; later statements are silently
  ignored. `--` comments are rejected, and TissQL `INSERT` always assigns a
  random document id.
* Query `params` are ignored over HTTP, so values are inlined as escaped
  TissQL literals (`'` doubled). `LIMIT` is not applied, `LIKE` is
  case-sensitive with `_` as a wildcard, and `>=` does not compare strings.
  The clients filter on exact fields in TissQL and do text, tag, date and
  limit filtering themselves.
* `PUT` replaces the whole document, so updates read, modify and write back.
  `expected_version` / `expectedVersion` detects concurrent edits, but there
  is no server-side locking.
* Data is held in memory and made durable by the WAL, which is never compacted
  and grows with every write (about 6 MB after 4,500 writes of ~1 KB).
* TissDB listens on **all network interfaces** and accepts a fixed,
  well-known token (`static_test_token`). Run it only on a trusted host or
  behind a firewall.
