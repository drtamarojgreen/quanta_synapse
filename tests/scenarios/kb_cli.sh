#!/usr/bin/env bash
# The C++ command line (cpp/tools/kb_cli) works against a real TissDB: every
# command, its output, and non-zero exit statuses for usage and data errors.
# Data written with kb_cli is read back with the Python CLI and the reverse.
source "$(dirname "$0")/with_tissdb.sh"
CPP_BUILD="${QS_KB_CPP_BUILD:-$REPO/cpp/build}"   # scripts/coverage.sh points this at cpp/build-cov
if [[ ! -x "$CPP_BUILD/kb_cli" ]]; then make -C "$REPO/cpp" --no-print-directory >/dev/null; fi
cli() { "$CPP_BUILD/kb_cli" "$@"; }
# output_has <what> <fixed text> <command...>: the command succeeds and prints the text
output_has() {
    local what="$1" text="$2"; shift 2
    local out
    out="$("$@" 2>&1)"
    local status=$?
    if [[ $status -eq 0 && "$out" == *"$text"* ]]; then
        echo "PASS $what"
    else
        echo "FAIL $what (exit $status)"; printf '%s\n' "$out" | tail -n 5 | sed 's/^/    /'
        SCENARIO_FAILURES=$((SCENARIO_FAILURES + 1))
    fi
}

tissdb_start
check_exit "status before setup reports not set up" 1 cli status
kb setup --no-default-seed >/dev/null
output_has "status after setup" "schema v" cli status
check_exit "status against a dead server fails" 1 env QS_KB_PORT=1 "$CPP_BUILD/kb_cli" status
output_has "find on an empty knowledge base" "(no entries)" cli find
output_has "tasks on an empty knowledge base" "(no tasks)" cli tasks

ID="$(cli add rule "C++ rule" --body "from kb_cli" --scope cpp_proj --tag cpp --tag cli --priority 8 --author cpp-agent --id cpp-rule)"
check "add returns the given id" test "$ID" = cpp-rule
output_has "find by tag shows title and tags" "tags: cpp, cli" cli find --tag cpp --kind rule --project cpp_proj --limit 5
output_has "find by text" "C++ rule" cli find --text "rule" --no-global --project cpp_proj
output_has "get prints the entry as JSON" '"author":"cpp-agent"' cli get cpp-rule
output_has "Python reads the C++ entry" "from kb_cli" kb get cpp-rule
output_has "briefing includes the rule" "C++ rule" cli briefing cpp_proj --tag cpp
output_has "deprecate marks the entry" "[deprecated]" cli deprecate cpp-rule --reason replaced
output_has "find --status any shows deprecated entries" "[deprecated]" cli find --status any --project cpp_proj

TASK="$(cli record-task --project cpp_proj --title "C++ task" --summary "done" --agent cpp-agent --outcome partial \
    --file a.cpp --command make --lesson "keep it short" --tag cpp --details d --repository r --id cpp-task)"
check "record-task returns the given id" test "$TASK" = cpp-task
output_has "tasks filtered by agent" "by cpp-agent" cli tasks --project cpp_proj --agent cpp-agent --outcome partial --limit 3
output_has "tasks by text and date" "C++ task" cli tasks --text "C++" --since 2000-01-01T00:00:00Z --tag cpp
output_has "get prints a task" '"title":"C++ task"' cli get cpp-task
kb project cpp_proj --repository https://example.org/cpp --description "C++ project" >/dev/null
output_has "projects lists repository and description" "C++ project" cli projects
output_has "get prints a project" '"repository":"https://example.org/cpp"' cli get cpp_proj

check_exit "get of a missing id fails" 1 cli get no-such-id
check_exit "no command prints usage" 2 cli
check_exit "unknown command prints usage" 2 cli frobnicate
check_exit "briefing without a project prints usage" 2 cli briefing
check_exit "get without an id prints usage" 2 cli get
check_exit "add without a title prints usage" 2 cli add rule
check_exit "deprecate without an id prints usage" 2 cli deprecate
check_exit "record-task without a summary fails" 1 cli record-task --project p --title t
check_exit "an option without a value fails" 1 cli find --kind
check_exit "an invalid entry kind fails" 1 cli add commandment title
check_exit "deprecating a missing entry fails" 1 cli deprecate no-such-entry
scenario_result
