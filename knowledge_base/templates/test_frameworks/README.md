# Test framework templates

Knowledge base templates for implementing a test framework in a new or
existing project, in six languages. Each language template gives an agent:

* the recommended **stack** (unit framework, BDD framework, mocking, coverage,
  runner) with exact install, test, BDD and coverage commands;
* complete **skeleton files** (configuration, small example code, unit tests,
  a feature file with step definitions, coverage settings) that pass as soon
  as they are installed and fail when broken;
* ordered **implementation steps** with a command to check each one;
* **rules and guidelines** for that language, shown in briefings.

A base template adds the language-independent parts: the components every
setup needs, the overall procedure and rules such as "the test command must
exit non-zero when anything fails" and "BDD suites run in strict mode".

| Language | Variant | Stack | Verified here |
|----------|---------|-------|---------------|
| C++ | `standard` | Catch2 v3 (unit + SCENARIO/GIVEN/WHEN/THEN), CMake/CTest, gcov | yes |
| C++ | `minimal` | dependency-free header framework, g++ + make | yes |
| Python | `standard` | pytest, pytest-bdd, pytest-mock, pytest-cov | yes |
| Python | `stdlib` | unittest only, scenario helpers, `run_tests.py` | yes |
| Ruby | `standard` | RSpec, Cucumber (`--strict`), SimpleCov, Rake | yes |
| TypeScript | `standard` | Vitest, cucumber-js (via tsx), `tsc --noEmit` | yes |
| PHP | `standard` | PHPUnit 11, Behat (`--strict`), Composer scripts | **not yet run** |
| Go | `standard` | `testing` (table-driven), godog in `go test` | **not yet run** |

The PHP and Go templates were written without a PHP or Go toolchain available,
so they have not been executed. Run the verification script on a machine
with `php`/`composer` and `go` before relying on them (see below).

## Installing and using

```bash
scripts/install_test_framework_kb.sh                 # base + all six languages
scripts/install_test_framework_kb.sh --language go   # base + one language

source .kb/kb.env
K="python3 -m quanta_synapse.knowledge_base"
$K stacks                                            # list language/variant stacks
$K scaffold python ./my_project                      # write the skeleton
$K scaffold cpp ./engine --variant minimal --project engine
$K find --tag test-framework                         # general rules
$K find --tag go --tag testing                       # rules for one language
$K sql "SELECT step, title, verify_cmd FROM kb_tf_steps WHERE language = 'go' ORDER BY step"
```

`scaffold` writes the files of a stack into the directory (created if
needed), replacing `{{project}}`, `{{Project}}` and `{{PROJECT}}` with the
project name in snake_case, PascalCase and UPPER_CASE (default: the directory
name). It never overwrites existing files unless `--force` is given, and
rejects paths that would leave the destination. It prints the stack's
install and test commands and the steps to follow.

## Data model

All templates share these collections; rows carry `template`, `language`
and `variant` (`'*'` for language-independent rows from the base template).

| Collection | One row per | Key columns |
|------------|-------------|-------------|
| `kb_tf_components` | component of a test setup (base only) | `component`, `purpose`, `requirements`, `why` |
| `kb_tf_languages` | stack (language + variant) | frameworks, `requirements`, `install_cmd`, `test_cmd`, `bdd_cmd`, `coverage_cmd`, `when_to_use`, `alternatives`, `notes` |
| `kb_tf_files` | skeleton file | `path`, `kind` (config, example, unit, bdd-feature, bdd-steps, bdd-support, support, runner), `purpose`, `skeleton` |
| `kb_tf_steps` | implementation step | `step`, `title`, `detail`, `verify_cmd` |

Guidance goes into `kb_entries`, tagged `testing` plus `test-framework` (base)
or the language (`cpp`, `python`, `ruby`, `php`, `typescript`, `go`).

## Editing the templates

The `.tissql` files are generated; do not edit them. The sources are:

```
base/template.json             components, steps, rules (no files)
<language>/template.json       stacks, file kinds and purposes, steps, rules,
                               and verification settings (not installed)
<language>/<variant>/...       skeleton files exactly as they appear in a project
```

After editing:

```bash
python3 knowledge_base/templates/test_frameworks/build.py           # regenerate the .tissql files
python3 knowledge_base/templates/test_frameworks/build.py --check   # (tests run this)
scripts/verify_test_framework_templates.py --language <language>    # prove it still works
scripts/install_test_framework_kb.sh                                # reinstall
```

`build.py` fails if a skeleton file has no entry in `template.json` or the
other way round. To add a language, create `<language>/template.json` and
`<language>/<variant>/` files following an existing language, and add the
language to `ALL_LANGUAGES` in `scripts/install_test_framework_kb.sh`.

## Verification

`scripts/verify_test_framework_templates.py` starts a throwaway TissDB,
installs every template, scaffolds each stack **from the knowledge base** into
a temporary project and then:

1. runs the stack's `install_cmd` and `test_cmd`, which must pass;
2. runs its documented `bdd_cmd` and `coverage_cmd`, which must pass (a
   command is skipped if a tool it needs, such as `gcovr`, is missing);
3. breaks the project on purpose (an undefined BDD step, or a failing test for
   stacks without feature files) and runs `test_cmd`, which must fail.

Stacks whose toolchain is not installed are reported as SKIPPED; pass
`--require-all` to treat that as a failure. Installing packages needs network
access (npm, RubyGems, PyPI, Packagist, the Go module proxy, GitHub for
Catch2).
