# QuantaSynapse

**QuantaSynapse** is a C++ and Python connector tool that links all the Quanta projects into a cohesive system. It provides a unified interface for communication and data exchange between the different modules, enabling them to work together seamlessly.

This project is the central communication bus for the Quanta ecosystem, designed to facilitate interoperability and data sharing among various specialized components.

## Features

*   **Unified Interface:** Provides a single point of access to all Quanta projects.
*   **Standardized Data Exchange:** Implements a common data format (XML-based) for all inter-project communication, ensuring seamless data exchange.
*   **Cross-Language Compatibility:** Connects projects written in C++ and Python.
*   **Asynchronous Communication:** Uses a message queue (like RabbitMQ or ZeroMQ) for robust and scalable asynchronous communication.
*   **Extensible Architecture:** New projects can be easily integrated into the system via lightweight API wrappers.
*   **Ethical Framework Enforcement:** Integrates with `quanta_ethos` to enforce ethical policies by validating all inter-project communication.

## Agent Knowledge Base

QuantaSynapse includes a shared knowledge base, stored in a TissDB database from
`quanta_tissu`, where agents keep rules, instructions, guidelines and suggestions
for future work and record each task as they complete it. Python (standard
library only) and C++ (C++17, no dependencies) interfaces are provided.

```bash
scripts/install_knowledge_base.sh        # build TissDB, start it, create the knowledge base
source .kb/kb.env
K="python3 -m quanta_synapse.knowledge_base"
$K briefing quanta_synapse               # rules, guidance and recent tasks before starting work
$K record-task --project quanta_synapse --title ... --summary ... --lesson ...
```

### Topic templates

Templates add structured knowledge on a topic: their own collections plus
guidance entries that appear in briefings. Install any of them with
`scripts/install_kb_template.sh <name>` (`--list` shows them all).

| Template | What it holds |
|---|---|
| `testing` (install name `testing_kb`) | How the Quanta projects test (SDD, BDD, unit, integration), their suites, and the SDD health suite that `sdd-init` installs |
| `test_framework_*` | Ready-to-use test setups for C++, Python, Ruby, PHP, TypeScript and Go (`stacks`, `scaffold`) |
| `odf_documents` | Working with LibreOffice/OpenDocument files; guidance can be written in Writer or Calc and imported |
| `task_budgeting` | Size classes, factors and methods behind `estimate`, `prioritize` and `calibration` |
| `mobile_apps` | Android, iOS, Flutter and React Native: platforms, concerns, testing levels, release steps, recipes and estimate factors |

### Tools for agents

* **Documents:** `odf-text`, `import-odf`, `export-ods`, `export-odt`.
* **Time and budgets:** `estimate`, `prioritize`, `calibration`; `timer`
  (active and waiting time), `time-report`, `clock-check`.
* **Connectors:** `KnowledgeBaseBridge` (Python) and `KnowledgeBaseConnector`
  (C++) record task outcomes, SDD runs and proposed guidance published on the
  QuantaSynapse connector, and answer briefing, entry and task requests.
* **Review:** `cpp/build/kb_review` is a standalone terminal application for
  reviewing and editing the knowledge base: an interactive full-screen TUI with
  findings, entries, tasks and health views, full entry/task/lesson editing,
  mouse support, a main menu, macro recording and playback, live themes and
  JSON configuration load/save, plus `report` and `report --json`.
* **SDD health:** `sdd-init <repo>` installs C++ cards that measure a code
  base (placeholders, hard-coded values, source length, assertion strength,
  error handling, modularity, maintainability, legibility) and score its health
  against thresholds kept in text facts files; `sdd-record` and
  `sdd-status --history` track the scores per project.

### Testing

```bash
cd python && python3 run_tests.py        # Python unit tests
make -C cpp test                         # C++ unit tests
scripts/test_knowledge_base.sh           # integration: throwaway TissDB, Python and C++
tests/scenarios/run_all.sh               # runtime scenarios (persistence, CLI, documents, install)
tests/e2e/run.sh                         # end-to-end simulations: setup, development, recorded outcomes
make -C tests/sorrel/sdd run             # SDD health suite of this repository
scripts/coverage.sh                      # line coverage of Python and C++ from all of the above
```

See [docs/knowledge_base.md](docs/knowledge_base.md) for the agent workflow,
commands, data model, APIs and testing,
[knowledge_base/templates/README.md](knowledge_base/templates/README.md) for
the templates and how to write one, and
[sdd_restrictions.md](sdd_restrictions.md) for the rules this repository's
code is measured against.

## Development Plan

The development of QuantaSynapse is divided into several phases:

1.  **Phase 1: Core Connector Development:** Focuses on defining the data exchange format and implementing the core C++ and Python connector libraries.
2.  **Phase 2: Project Integration:** Involves creating wrappers for each Quanta project to expose its functionality to the connector and testing the integration.
3.  **Phase 3: System-Level Testing:** Entails developing and running a suite of system-level tests to ensure all projects work together seamlessly.
4.  **Phase 4: Deployment:** Includes creating a deployment package, writing documentation, and releasing the system to users.

## Connected Projects

QuantaSynapse connects the following projects:

*   prismquanta
*   quanta_alarma
*   quanta_cerebra
*   quanta_cogno
*   quanta_dorsa
*   quanta_ethos
*   quanta_glia
*   quanta_lista
*   quanta_memora
*   quanta_occipita
*   quanta_porto
*   quanta_pulsa
*   quanta_quilida
*   quanta_retina
*   quanta_sensa
*   quanta_serene
*   quanta_tissu