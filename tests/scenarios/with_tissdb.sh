#!/usr/bin/env bash
# Sourced by the scenario scripts in tests/scenarios: a throwaway TissDB for one scenario.
#
#   source "$(dirname "$0")/with_tissdb.sh"
#   tissdb_start            # free port, temporary data directory, exports QS_KB_* for the CLI
#   tissdb_restart          # SIGTERM, then start again on the same data
#   kb <command> ...        # python3 -m quanta_synapse.knowledge_base against it
#   check "<what>" <cmd>    # run cmd; print PASS/FAIL; failures make the scenario exit 1
#
# The installed knowledge base (.kb/) is never used. Everything is removed on exit.
set -uo pipefail

SUPPORT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SUPPORT_DIR/../.." && pwd)"
SCENARIO_DIR="$(mktemp -d)"
TISSDB_PID=""
SCENARIO_FAILURES=0
export PYTHONPATH="$REPO/python${PYTHONPATH:+:$PYTHONPATH}"
export QS_KB_DB="kb_scenario"
unset QS_KB_HOME QS_KB_TOKEN

TISSDB_BIN="$("$SUPPORT_DIR/find_tissdb.sh" "$REPO")" || { echo "no TissDB binary found"; exit 1; }

_cleanup() {
    if [[ -n "$TISSDB_PID" ]] && kill -0 "$TISSDB_PID" 2>/dev/null; then
        kill -TERM "$TISSDB_PID" 2>/dev/null
        wait "$TISSDB_PID" 2>/dev/null
    fi
    rm -rf -- "${SCENARIO_DIR:?}"
}
trap _cleanup EXIT

tissdb_start() {
    if [[ -z "${QS_KB_PORT:-}" || "${QS_KB_PORT_OWNED:-}" != 1 ]]; then
        QS_KB_PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')"
        export QS_KB_PORT QS_KB_PORT_OWNED=1
    fi
    (cd "$SCENARIO_DIR" && exec "$TISSDB_BIN" --port "$QS_KB_PORT" --data-dir "$SCENARIO_DIR/data" \
        </dev/null >>"$SCENARIO_DIR/tissdb.log" 2>&1) &
    TISSDB_PID=$!
    for _ in $(seq 1 50); do
        python3 -c "import urllib.request; urllib.request.urlopen('http://127.0.0.1:$QS_KB_PORT/_health', timeout=1)" \
            2>/dev/null && return 0
        kill -0 "$TISSDB_PID" 2>/dev/null || break
        sleep 0.2
    done
    echo "TissDB did not start:"; tail -n 5 "$SCENARIO_DIR/tissdb.log"
    exit 1
}

tissdb_restart() {
    kill -TERM "$TISSDB_PID"
    wait "$TISSDB_PID" 2>/dev/null
    TISSDB_PID=""
    tissdb_start
}

kb() { python3 -m quanta_synapse.knowledge_base "$@"; }
export -f kb  # usable inside `bash -c` checks

check() {
    local what="$1"; shift
    local out
    if out="$("$@" 2>&1)"; then
        echo "PASS $what"
    else
        echo "FAIL $what"
        printf '%s\n' "$out" | tail -n 8 | sed 's/^/     /'
        SCENARIO_FAILURES=$((SCENARIO_FAILURES + 1))
    fi
}

# check_exit "<what>" <expected-status> <cmd...>
check_exit() {
    local what="$1" expected="$2"; shift 2
    "$@" >/dev/null 2>&1
    local status=$?
    if [[ $status -eq $expected ]]; then
        echo "PASS $what (exit $status)"
    else
        echo "FAIL $what: exit $status, expected $expected"
        SCENARIO_FAILURES=$((SCENARIO_FAILURES + 1))
    fi
}

scenario_result() { exit $(( SCENARIO_FAILURES > 0 ? 1 : 0 )); }
