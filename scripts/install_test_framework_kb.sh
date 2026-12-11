#!/usr/bin/env bash
# Install the test framework knowledge base templates.
#
# Loads knowledge_base/templates/test_frameworks/test_framework_base.tissql and
# one template per language (C++, Python, Ruby, PHP, TypeScript, Go) into the
# QuantaSynapse knowledge base. Each language template holds the recommended
# stack, complete skeleton files, implementation steps and rules; agents use
# them through `stacks` and `scaffold`.
#
#   scripts/install_test_framework_kb.sh                     # base + all languages
#   scripts/install_test_framework_kb.sh --language go --language python
#   scripts/install_test_framework_kb.sh --dry-run           # validate only
#
# Re-running replaces the templates' rows; entries agents edited since
# installation are protected unless --force is given.
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEMPLATE_DIR="$REPO_DIR/knowledge_base/templates/test_frameworks"
QS_KB_HOME="${QS_KB_HOME:-$REPO_DIR/.kb}"
ALL_LANGUAGES=(cpp python ruby php typescript go)
LANGUAGES=()
DRY_RUN=0
FORCE=0
BASE_INSTALL=1
BASE_ARGS=()

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]

Options:
  --language LANG     install only this language (repeatable; one of: ${ALL_LANGUAGES[*]})
  --dry-run           validate the SQL scripts only; change nothing
  --force             replace template entries even if agents edited them
  --home DIR          knowledge base install directory (default: \$QS_KB_HOME or <repo>/.kb)
  --no-base-install   fail instead of installing the knowledge base if it is missing
  --port PORT, --db NAME, --tissu-dir DIR
                      passed to install_knowledge_base.sh when it has to run
  -h, --help          show this help
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --language)        LANGUAGES+=("$2"); shift 2 ;;
        --dry-run)         DRY_RUN=1; shift ;;
        --force)           FORCE=1; shift ;;
        --home)            QS_KB_HOME="$2"; shift 2 ;;
        --no-base-install) BASE_INSTALL=0; shift ;;
        --port|--db|--tissu-dir) BASE_ARGS+=("$1" "$2"); shift 2 ;;
        -h|--help)         usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done
[[ ${#LANGUAGES[@]} -gt 0 ]] || LANGUAGES=("${ALL_LANGUAGES[@]}")

step() { printf '\n==> %s\n' "$*"; }
fail() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }

command -v python3 >/dev/null || fail "python3 is required"
export QS_KB_HOME
export PYTHONPATH="$REPO_DIR/python${PYTHONPATH:+:$PYTHONPATH}"
KB=(python3 -m quanta_synapse.knowledge_base)

SQL_FILES=("$TEMPLATE_DIR/test_framework_base.tissql")
for lang in "${LANGUAGES[@]}"; do
    f="$TEMPLATE_DIR/test_framework_${lang}.tissql"
    [[ -f "$f" ]] || fail "no template for language '$lang' (expected $f)"
    SQL_FILES+=("$f")
done

# ----------------------------------------------------------- validate first
step "Validating templates"
python3 "$TEMPLATE_DIR/build.py" --check >/dev/null \
    || fail "generated templates are stale; run python3 $TEMPLATE_DIR/build.py"
for f in "${SQL_FILES[@]}"; do
    if ! out="$("${KB[@]}" load-sql "$f" --dry-run 2>&1)"; then
        printf '%s\n' "$out" | grep -v '^\s*\[dry-run\]' >&2
        fail "$(basename "$f") is invalid; nothing was changed"
    fi
    printf '    %s\n' "$(printf '%s\n' "$out" | grep 'statements valid')"
done
if [[ $DRY_RUN -eq 1 ]]; then
    step "Dry run complete; nothing was changed"
    exit 0
fi

# --------------------------------------- knowledge base installed and running
step "Checking the knowledge base"
if [[ -f "$QS_KB_HOME/kb.env" ]]; then
    # shellcheck disable=SC1091
    source "$QS_KB_HOME/kb.env"
fi
if ! "${KB[@]}" status >/dev/null 2>&1; then
    if [[ -f "$QS_KB_HOME/kb.env" && "${QS_KB_EXTERNAL:-0}" != "1" && -x "$QS_KB_HOME/bin/tissdb" ]]; then
        echo "    TissDB is installed but not running; starting it"
        "$REPO_DIR/scripts/kb_server.sh" start
    elif [[ $BASE_INSTALL -eq 1 ]]; then
        echo "    Knowledge base not installed; running install_knowledge_base.sh"
        "$REPO_DIR/scripts/install_knowledge_base.sh" --home "$QS_KB_HOME" \
            "${BASE_ARGS[@]+"${BASE_ARGS[@]}"}"
        # shellcheck disable=SC1091
        source "$QS_KB_HOME/kb.env"
    else
        fail "the knowledge base is not reachable (run scripts/install_knowledge_base.sh)"
    fi
fi
"${KB[@]}" status

# ------------------------------------------------------------------- load
step "Loading templates"
for f in "${SQL_FILES[@]}"; do
    LOAD_ARGS=(load-sql "$f")
    [[ $FORCE -eq 1 ]] && LOAD_ARGS+=(--force)
    "${KB[@]}" "${LOAD_ARGS[@]}" | grep -E "rows removed|created collection"
done

# ----------------------------------------------------------------- verify
step "Installed stacks"
"${KB[@]}" stacks

cat <<EOF

Test framework templates are installed.

  List stacks:        ${KB[*]} stacks
  Scaffold a project: ${KB[*]} scaffold <language> <dir> [--variant <variant>]
  Read the guidance:  ${KB[*]} find --tag test-framework
                      ${KB[*]} find --tag <language> --tag testing
  Verify skeletons:   scripts/verify_test_framework_templates.py
EOF
