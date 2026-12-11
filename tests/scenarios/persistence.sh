#!/usr/bin/env bash
# Entries, tasks (with estimate fields) and projects survive a server restart.
source "$(dirname "$0")/with_tissdb.sh"
tissdb_start
check "create schema" kb setup --no-default-seed
ID="$(kb add rule "Persisted rule — it's \"quoted\"" --scope sdd_project --tag persistence --body $'line one\nline two')"
check "record task with estimate fields" kb record-task --project sdd_project --title "Persisted task" \
    --summary "s" --id persisted-task --size M --estimate-minutes 90 --actual-minutes 30 --lesson "keep it"
check "register project" kb project sdd_project --test-cmd "make test"
tissdb_restart
check "entry survives restart" bash -c "kb get '$ID' | grep -q 'line one\\\\nline two'"
check "entry title intact" bash -c "kb get '$ID' | grep -q 'quoted'"
check "task fields survive restart" bash -c "kb get persisted-task | grep -q '\"estimate_minutes\": 90'"
check "project survives restart" bash -c "kb get sdd_project | grep -q 'make test'"
check "schema info survives restart" kb status
scenario_result
