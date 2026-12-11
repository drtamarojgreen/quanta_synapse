#!/usr/bin/env bash
# The CLI exits non-zero on every kind of failure and zero on success.
source "$(dirname "$0")/with_tissdb.sh"
tissdb_start
kb setup --no-default-seed >/dev/null
check_exit "status succeeds" 0 kb status
check_exit "get of a missing id fails" 1 kb get no-such-entry
check_exit "invalid entry kind is rejected" 2 kb add commandment "x"
check_exit "empty title is rejected" 1 kb add rule ""
check_exit "sql write without --allow-write is refused" 2 kb sql "DELETE FROM kb_entries WHERE kind = 'rule'"
check_exit "sql on a missing collection fails" 1 kb sql "SELECT * FROM nope"
printf 'not a template' > "$SCENARIO_DIR/bad.tissql"
check_exit "invalid template is rejected" 1 kb load-sql "$SCENARIO_DIR/bad.tissql"
printf 'plain text' > "$SCENARIO_DIR/notes.odt"
check_exit "non-OpenDocument file is rejected" 1 kb import-odf "$SCENARIO_DIR/notes.odt"
check_exit "unknown estimate factor is rejected" 1 kb estimate --size M --factor vibes
check_exit "status against a dead server fails" 1 env QS_KB_PORT=1 python3 -m quanta_synapse.knowledge_base status
kb timer start exit-code-timer >/dev/null
check_exit "timer exec returns the command's exit status" 7 kb timer exec exit-code-timer -- bash -c 'exit 7'
check "timer exec counted the command as waiting" bash -c "kb timer status exit-code-timer | grep -q running"
check_exit "unknown command is rejected" 2 kb no-such-command
scenario_result
