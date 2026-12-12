#!/usr/bin/env bash
# Shared helpers for knowledge base template installer scripts.

step() { printf '\n==> %s\n' "$*"; }
fail() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }

kb_init_env() {
    command -v python3 >/dev/null || fail "python3 is required"
    export QS_KB_HOME
    export PYTHONPATH="$REPO_DIR/python${PYTHONPATH:+:$PYTHONPATH}"
    KB=(python3 -m quanta_synapse.knowledge_base)
}

kb_validate_sql_file() {
    local sql_file="$1"
    local out
    if ! out="$("${KB[@]}" load-sql "$sql_file" --dry-run 2>&1)"; then
        printf '%s\n' "$out" | grep -v '^\s*\[dry-run\]' >&2
        fail "$(basename "$sql_file") is invalid; nothing was changed"
    fi
    printf '    %s\n' "$(printf '%s\n' "$out" | grep 'statements valid')"
}

kb_ensure_running() {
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
}
