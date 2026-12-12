#!/usr/bin/env bash
# Install knowledge base templates by name (or path to a .tissql file).
#
#   scripts/install_kb_template.sh odf_documents task_budgeting
#   scripts/install_kb_template.sh --list
#   scripts/install_kb_template.sh --dry-run task_budgeting
#
# A name is looked up as knowledge_base/templates/**/<name>.tissql. The
# knowledge base is installed or started first if needed. Re-running replaces
# a template's rows; entries agents edited since installation are protected
# unless --force is given.
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEMPLATES_DIR="$REPO_DIR/knowledge_base/templates"
QS_KB_HOME="${QS_KB_HOME:-$REPO_DIR/.kb}"
DRY_RUN=0
FORCE=0
BASE_INSTALL=1
BASE_ARGS=()
NAMES=()

usage() {
    cat <<EOF
Usage: $(basename "$0") [options] <template-name|file.tissql>...

Options:
  --list              list available templates and exit
  --dry-run           validate only; change nothing
  --force             replace template entries even if agents edited them
  --home DIR          knowledge base install directory (default: \$QS_KB_HOME or <repo>/.kb)
  --no-base-install   fail instead of installing the knowledge base if it is missing
  --port PORT, --db NAME, --tissu-dir DIR
                      passed to install_knowledge_base.sh when it has to run
  -h, --help          show this help
EOF
}

list_templates() {
    find "$TEMPLATES_DIR" -name '*.tissql' | sort | while read -r f; do
        desc="$(sed -n 's/^-- @description: //p' "$f" | head -n 1)"
        printf '  %-28s %s\n' "$(basename "$f" .tissql)" "$desc"
    done
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --list)            echo "Available templates:"; list_templates; exit 0 ;;
        --dry-run)         DRY_RUN=1; shift ;;
        --force)           FORCE=1; shift ;;
        --home)            QS_KB_HOME="$2"; shift 2 ;;
        --no-base-install) BASE_INSTALL=0; shift ;;
        --port|--db|--tissu-dir) BASE_ARGS+=("$1" "$2"); shift 2 ;;
        -h|--help)         usage; exit 0 ;;
        -*) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
        *)  NAMES+=("$1"); shift ;;
    esac
done
[[ ${#NAMES[@]} -gt 0 ]] || { usage >&2; echo; echo "Available templates:"; list_templates; exit 2; }

# shellcheck disable=SC1091
source "$REPO_DIR/scripts/kb_install_common.sh"
kb_init_env

FILES=()
for name in "${NAMES[@]}"; do
    if [[ -f "$name" ]]; then
        FILES+=("$(cd "$(dirname "$name")" && pwd)/$(basename "$name")")
        continue
    fi
    match="$(find "$TEMPLATES_DIR" -name "$name.tissql" | head -n 1)"
    [[ -n "$match" ]] || fail "no template named '$name' (see --list)"
    FILES+=("$match")
done

step "Validating"
python3 "$TEMPLATES_DIR/build_json_templates.py" --check >/dev/null \
    || fail "generated templates are stale; run python3 knowledge_base/templates/build_json_templates.py"
python3 "$TEMPLATES_DIR/test_frameworks/build.py" --check >/dev/null \
    || fail "generated templates are stale; run python3 knowledge_base/templates/test_frameworks/build.py"
for f in "${FILES[@]}"; do
    kb_validate_sql_file "$f"
done
[[ $DRY_RUN -eq 1 ]] && { step "Dry run complete; nothing was changed"; exit 0; }

kb_ensure_running

step "Loading"
for f in "${FILES[@]}"; do
    LOAD_ARGS=(load-sql "$f")
    [[ $FORCE -eq 1 ]] && LOAD_ARGS+=(--force)
    "${KB[@]}" "${LOAD_ARGS[@]}" | grep -E "rows removed|created collection"
done

step "Installed templates"
"${KB[@]}" templates
