#!/usr/bin/env bash
# Line coverage of the knowledge base code from all its test suites.
#
#   scripts/coverage.sh [--json report.json] [--missing <file substring>] [--quick]
#
# Python: every Python process started by the suites is traced through
# scripts/coverage/sitecustomize.py (standard library only); executed lines
# of python/quanta_synapse are merged. C++: the interface is built with
# --coverage into cpp/build-cov and summarised with gcov. Suites run: Python
# unit tests, the integration tests (throwaway TissDB, Python and C++), and
# the runtime scenarios and the end-to-end simulations; --quick runs only the Python
# unit and C++ unit tests.
# Test output is kept in cpp/build-cov/logs/.
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JSON="" MISSING="" QUICK=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --json) JSON="$2"; shift 2 ;;
        --missing) MISSING="$2"; shift 2 ;;
        --quick) QUICK=1; shift ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done

WORK="$(mktemp -d "${TMPDIR:-/tmp}/qs_coverage.XXXXXX")"
trap 'rm -rf -- "${WORK:?}"' EXIT
export QS_COV_ROOT="$REPO_DIR/python/quanta_synapse" QS_COV_OUT="$WORK/python"
export PYTHONPATH="$REPO_DIR/scripts/coverage:$REPO_DIR/python${PYTHONPATH:+:$PYTHONPATH}"

COV_BUILD="$REPO_DIR/cpp/build-cov"
LOGS="$COV_BUILD/logs"   # kept after the run, for diagnosing failures
find "$COV_BUILD" -name '*.gcda' -delete 2>/dev/null || true
rm -rf -- "${LOGS:?}"; mkdir -p "$LOGS"
make -C "$REPO_DIR/cpp" --no-print-directory BUILD=build-cov CXXFLAGS="-std=c++17 -O0 -g --coverage" >/dev/null

failed=0
echo "== Python unit tests"
(cd "$REPO_DIR/python" && python3 run_tests.py >"$LOGS/python_unit.log" 2>&1) || { failed=1; tail -5 "$LOGS/python_unit.log" || true; }
echo "== C++ unit tests"
"$COV_BUILD/test_knowledge_base" >"$LOGS/cpp_unit.log" 2>&1 || { failed=1; tail -5 "$LOGS/cpp_unit.log"; }
if [[ $QUICK -eq 0 ]]; then
    echo "== Integration tests"
    QS_KB_CPP_BUILD="$COV_BUILD" "$REPO_DIR/scripts/test_knowledge_base.sh" >"$LOGS/integration.log" 2>&1 \
        || { failed=1; grep -E "FAIL" "$LOGS/integration.log" | head || true; }
    echo "== Runtime scenarios"
    QS_KB_CPP_BUILD="$COV_BUILD" "$REPO_DIR/tests/scenarios/run_all.sh" >"$LOGS/scenarios.log" 2>&1 || { failed=1; grep FAIL "$LOGS/scenarios.log" || true; }
    echo "== End-to-end simulations"
    QS_KB_CPP_BUILD="$COV_BUILD" "$REPO_DIR/tests/e2e/run.sh" >"$LOGS/e2e.log" 2>&1 || { failed=1; grep FAIL "$LOGS/e2e.log" || true; }
fi

(cd "$REPO_DIR/cpp" && for obj in "$COV_BUILD"/src/knowledge_base/*.o "$COV_BUILD"/tools/*.o; do
    gcov -n -o "$(dirname "$obj")" "$obj" 2>/dev/null
done) >"$WORK/gcov.txt"

args=(--python-data "$WORK/python" --gcov-summary "$WORK/gcov.txt")
[[ -n "$JSON" ]] && args+=(--json "$JSON")
[[ -n "$MISSING" ]] && args+=(--missing "$MISSING")
python3 "$REPO_DIR/scripts/coverage/report.py" "${args[@]}"
if [[ $failed -ne 0 ]]; then
    echo "warning: some tests failed; coverage is from the tests that ran (logs: $LOGS)" >&2
    exit 1
fi
