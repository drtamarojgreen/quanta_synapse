#!/usr/bin/env bash
# End-to-end simulations: setting up the knowledge base and connector for a
# repository, applying the knowledge base during development, and recording
# the outcomes. A throwaway TissDB is started, the scenarios run in order,
# the server is restarted, and everything recorded is verified again.
#
#   tests/e2e/run.sh                       # all scenarios in tests/e2e/scenarios/
#   tests/e2e/run.sh scenarios/python_service.json
#   tests/e2e/run.sh --self-test           # break the system on purpose; the checks must fail
#
# Reports (checks, metrics, per-task log) are written to tests/e2e/reports/.
# Needs python3, g++, make and git; the installed knowledge base is never used.
source "$(cd "$(dirname "${BASH_SOURCE[0]}")/../scenarios" && pwd)/with_tissdb.sh"
E2E="$REPO/tests/e2e"
cd "$E2E"
SELF_TEST=0
if [[ "${1:-}" == "--self-test" ]]; then SELF_TEST=1; shift; fi
scenarios=("$@")
[[ ${#scenarios[@]} -gt 0 ]] || scenarios=(scenarios/python_service.json scenarios/shared_lessons.json)
REPORTS="$E2E/reports"
if [[ $SELF_TEST -eq 0 ]]; then rm -rf -- "${REPORTS:?}"; fi   # the self-test keeps the last reports
mkdir -p "$REPORTS"

tissdb_start
echo "TissDB on port $QS_KB_PORT; repositories in $SCENARIO_DIR"
if [[ $SELF_TEST -eq 1 ]]; then
    python3 run_e2e.py selftest --port "$QS_KB_PORT" --workdir "$SCENARIO_DIR" --reports "$REPORTS" \
        "${scenarios[0]}" || SCENARIO_FAILURES=$((SCENARIO_FAILURES + 1))
    scenario_result
fi
python3 run_e2e.py simulate --port "$QS_KB_PORT" --db kb_e2e --workdir "$SCENARIO_DIR" --reports "$REPORTS" \
    "${scenarios[@]}" || SCENARIO_FAILURES=$((SCENARIO_FAILURES + 1))
tissdb_restart
python3 run_e2e.py verify --port "$QS_KB_PORT" --db kb_e2e --reports "$REPORTS" \
    || SCENARIO_FAILURES=$((SCENARIO_FAILURES + 1))
echo
if [[ $SCENARIO_FAILURES -eq 0 ]]; then echo "SUCCESS: end-to-end simulations passed"; else echo "FAILURE: see above and $REPORTS"; fi
scenario_result
