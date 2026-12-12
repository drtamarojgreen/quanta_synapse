#!/usr/bin/env bash
# Install the "testing" knowledge base template.
#
# Loads knowledge_base/templates/testing/testing_kb.tissql into the QuantaSynapse
# knowledge base: testing methods (SDD, BDD, unit, integration), the artifacts
# each method uses (with copyable skeletons), the concrete test suites of each
# project, and testing rules/guidelines that appear in agents' briefings.
#
# This script is also the TEMPLATE for installing other topics: copy it,
# change the settings block below, and write a matching .tissql file
# (see knowledge_base/templates/README.md).
#
# Steps:
#   1. Make sure the knowledge base is installed and TissDB is running
#      (runs install_knowledge_base.sh or kb_server.sh start if needed).
#   2. Validate the SQL script (no server contact).
#   3. Load it: create the template's collections, replace its rows.
#   4. Verify row counts and show the topic's guidance.
set -euo pipefail

# ============================ template settings ==============================
TEMPLATE_NAME="testing"
SQL_FILE="knowledge_base/templates/testing/testing_kb.tissql"   # relative to repo
VERIFY_PROJECT="quanta_tissu"   # project whose briefing is shown at the end
VERIFY_TAG="testing"            # tag that selects this topic's guidance
# Collections to count after loading (the template's own + kb_entries).
VERIFY_COLLECTIONS=(kb_test_methods kb_test_artifacts kb_test_suites)
# =============================================================================

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
QS_KB_HOME="${QS_KB_HOME:-$REPO_DIR/.kb}"
DRY_RUN=0
FORCE=0
BASE_INSTALL=1
BASE_ARGS=()

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]

Loads the '$TEMPLATE_NAME' knowledge base template ($SQL_FILE).

Options:
  --sql FILE          load a different .tissql file
  --dry-run           validate the SQL script only; change nothing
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
        --sql)             SQL_FILE="$2"; shift 2 ;;
        --dry-run)         DRY_RUN=1; shift ;;
        --force)           FORCE=1; shift ;;
        --home)            QS_KB_HOME="$2"; shift 2 ;;
        --no-base-install) BASE_INSTALL=0; shift ;;
        --port|--db|--tissu-dir) BASE_ARGS+=("$1" "$2"); shift 2 ;;
        -h|--help)         usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

# shellcheck disable=SC1091
source "$REPO_DIR/scripts/kb_install_common.sh"

[[ "$SQL_FILE" = /* ]] || SQL_FILE="$REPO_DIR/$SQL_FILE"
[[ -f "$SQL_FILE" ]] || fail "SQL script not found: $SQL_FILE"
kb_init_env

# ------------------------------------------------------------ 2. validate first
step "Validating $(basename "$SQL_FILE")"
kb_validate_sql_file "$SQL_FILE"
if [[ $DRY_RUN -eq 1 ]]; then
    step "Dry run complete; nothing was changed"
    exit 0
fi

# ------------------------------------------- 1. knowledge base installed/running
kb_ensure_running

# ------------------------------------------------------------------- 3. load it
step "Loading template '$TEMPLATE_NAME'"
LOAD_ARGS=(load-sql "$SQL_FILE")
[[ $FORCE -eq 1 ]] && LOAD_ARGS+=(--force)
"${KB[@]}" "${LOAD_ARGS[@]}"

# -------------------------------------------------------------------- 4. verify
step "Verifying"
for coll in "${VERIFY_COLLECTIONS[@]}" kb_entries; do
    count="$("${KB[@]}" sql "SELECT COUNT(*) FROM $coll WHERE template = '$TEMPLATE_NAME'" \
        | python3 -c 'import json,sys; rows=json.load(sys.stdin); print(int(rows[0].get("COUNT(*)", 0)) if rows else 0)')"
    printf '    %-20s %s rows\n' "$coll" "$count"
    [[ "$count" -gt 0 ]] || fail "no '$TEMPLATE_NAME' rows found in $coll"
done
"${KB[@]}" templates | grep -A2 "^$TEMPLATE_NAME "

step "Guidance tagged '$VERIFY_TAG' for $VERIFY_PROJECT"
"${KB[@]}" find --project "$VERIFY_PROJECT" --tag "$VERIFY_TAG" --kind rule --kind instruction

cat <<EOF

Template '$TEMPLATE_NAME' is installed.

  Briefing:      ${KB[*]} briefing $VERIFY_PROJECT --tag $VERIFY_TAG
  Methods:       ${KB[*]} sql "SELECT method, name, summary FROM kb_test_methods"
  Suites:        ${KB[*]} sql "SELECT suite, status, run_cmd FROM kb_test_suites WHERE project = '$VERIFY_PROJECT'"
  A skeleton:    ${KB[*]} sql "SELECT skeleton FROM kb_test_artifacts WHERE artifact = 'bdd-step-module'"

Re-run this script after editing $(basename "$SQL_FILE"); it replaces the
template's rows. Entries agents edited since installation are protected
unless you pass --force.
EOF
