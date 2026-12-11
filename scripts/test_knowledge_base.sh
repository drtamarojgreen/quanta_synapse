#!/usr/bin/env bash
# Integration tests for the knowledge base Python and C++ interfaces.
#
# Starts a throwaway TissDB server (temporary data directory, free port),
# runs both test suites against it, checks that data written in one language
# is readable from the other, and restarts the server in between to verify
# that everything persists. Your real knowledge base is never touched.
#
#   scripts/test_knowledge_base.sh [--tissdb PATH]
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
QS_KB_HOME="${QS_KB_HOME:-$REPO_DIR/.kb}"
TISSDB_BIN="${QS_KB_TISSDB_BIN:-}"
# scripts/coverage.sh builds an instrumented copy of the C++ interface and points here.
CPP_BUILD="${QS_KB_CPP_BUILD:-$REPO_DIR/cpp/build}"
if [[ "${1:-}" == "--tissdb" ]]; then TISSDB_BIN="$2"; fi
if [[ -z "$TISSDB_BIN" ]]; then
    for candidate in "$QS_KB_HOME/bin/tissdb" "$REPO_DIR/../quanta_tissu/tissdb/build/tissdb"; do
        if [[ -x "$candidate" ]]; then TISSDB_BIN="$candidate"; break; fi
    done
fi
[[ -x "$TISSDB_BIN" ]] || { echo "TissDB binary not found; run scripts/install_knowledge_base.sh or pass --tissdb PATH" >&2; exit 1; }
# The server is started from a temporary directory: a relative path would no longer resolve.
TISSDB_BIN="$(cd "$(dirname "$TISSDB_BIN")" && pwd)/$(basename "$TISSDB_BIN")"

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/qs_kb_test.XXXXXX")"
SERVER_PID=""
cleanup() {
    if [[ -n "$SERVER_PID" ]] && kill -0 "$SERVER_PID" 2>/dev/null; then
        kill -TERM "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    rm -rf -- "${TMP_DIR:?}"
}
trap cleanup EXIT

PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')"
export QS_KB_HOST=127.0.0.1 QS_KB_PORT="$PORT" QS_KB_TEST_PORT="$PORT" QS_KB_DB=kb_test
export PYTHONPATH="$REPO_DIR/python${PYTHONPATH:+:$PYTHONPATH}"

start_server() {
    (cd "$TMP_DIR" && exec "$TISSDB_BIN" --port "$PORT" --data-dir "$TMP_DIR/data" \
        </dev/null >>"$TMP_DIR/tissdb.log" 2>&1) &
    SERVER_PID=$!
    for _ in $(seq 1 50); do
        if ! kill -0 "$SERVER_PID" 2>/dev/null; then
            grep -v '\[INFO\]' "$TMP_DIR/tissdb.log" | tail -n 5 >&2
            echo "TissDB failed to start" >&2; exit 1
        fi
        python3 -c "import urllib.request,sys; urllib.request.urlopen('http://127.0.0.1:$PORT/_health', timeout=1)" \
            2>/dev/null && return 0
        sleep 0.2
    done
    echo "TissDB did not become healthy" >&2; exit 1
}

stop_server() {
    kill -TERM "$SERVER_PID"
    wait "$SERVER_PID" 2>/dev/null || true
    SERVER_PID=""
}

FAILED=0
section() { printf '\n========== %s ==========\n' "$*"; }

section "Building C++ interface"
if [[ -z "${QS_KB_CPP_BUILD:-}" ]]; then make -C "$REPO_DIR/cpp" --no-print-directory >/dev/null; fi

section "Starting TissDB ($TISSDB_BIN) on port $PORT"
start_server

section "Python tests"
export QS_KB_PY_TASK_FILE="$TMP_DIR/py_task_id"
(cd "$REPO_DIR/python" && python3 -m tests.test_knowledge_base) || FAILED=1
(cd "$REPO_DIR/python" && python3 -m tests.test_documents_and_budget) || FAILED=1
(cd "$REPO_DIR/python" && python3 -m tests.test_cli) || FAILED=1
PY_TASK_ID="$(cat "$QS_KB_PY_TASK_FILE" 2>/dev/null || true)"
unset QS_KB_PY_TASK_FILE

section "C++ tests (reads Python task $PY_TASK_ID)"
CPP_OUT="$TMP_DIR/cpp_test.out"
QS_KB_PY_TASK_ID="$PY_TASK_ID" "$CPP_BUILD/test_knowledge_base" | tee "$CPP_OUT" || FAILED=1
CPP_TASK_ID="$(sed -n 's/^CPP_TASK_ID=//p' "$CPP_OUT")"
CPP_SDD_PROJECT="$(sed -n 's/^CPP_SDD_PROJECT=//p' "$CPP_OUT")"
SDD_STATUS="$(cd "$REPO_DIR/python" && python3 -m quanta_synapse.knowledge_base sdd-status --project "$CPP_SDD_PROJECT" 2>&1 || true)"
if [[ -n "$CPP_SDD_PROJECT" && "$SDD_STATUS" == *"health  82.5"* && "$SDD_STATUS" == *"- b: x"* ]]; then
    echo "  - PASS: Python sdd-status reads the SDD run fed through the C++ connector"
else
    echo "  - FAIL: Python sdd-status does not show the C++ connector's SDD run"; FAILED=1
fi

section "Restarting TissDB to verify persistence"
stop_server
start_server
echo "restarted"

section "After restart: Python reads C++ task $CPP_TASK_ID; C++ reads Python task"
(cd "$REPO_DIR/python" && QS_KB_CPP_TASK_ID="$CPP_TASK_ID" python3 -c '
import sys
from tests.test_knowledge_base import test_integration_reads_cpp_task, test_integration_setup_and_seed
test_integration_setup_and_seed()
test_integration_reads_cpp_task()
print("  - PASS: Python read C++ task after restart")
from tests.test_knowledge_base import _real_kb, testing_template_counts
kb = _real_kb()
expected = testing_template_counts()
counts = {c: len(kb.client.select(c, {"template": "testing"})) for c in expected}
assert counts == expected, (counts, expected)
print("  - PASS: testing template rows persisted across restart")
') || FAILED=1
# Capture before grep: with pipefail, grep -q closing the pipe early can fail kb_cli.
KB_CLI_TASK="$("$CPP_BUILD/kb_cli" get "$PY_TASK_ID" 2>&1 || true)"
grep -q '"py-agent"' <<<"$KB_CLI_TASK" \
    && echo "  - PASS: kb_cli read Python task after restart" \
    || { echo "  - FAIL: kb_cli could not read Python task after restart"; FAILED=1; }
KB_CLI_BRIEFING="$("$CPP_BUILD/kb_cli" briefing quanta_tissu 2>&1 || true)"
grep -q 'seed-rule-tissdb-no-indexes' <<<"$KB_CLI_BRIEFING" \
    && echo "  - PASS: kb_cli briefing includes seeded rules" \
    || { echo "  - FAIL: kb_cli briefing missing seeded rules"; FAILED=1; }

section "Result"
if [[ $FAILED -eq 0 ]]; then
    echo "SUCCESS: all knowledge base integration tests passed"
else
    echo "FAILURE: some knowledge base tests failed (server log: kept below)"
    grep -vE '\[(INFO|DEBUG)\]|^No suitable index' "$TMP_DIR/tissdb.log" | tail -n 20
fi
exit $FAILED
