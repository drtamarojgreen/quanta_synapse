#!/usr/bin/env bash
# The C++ review application (cpp/tools/kb_review) against a real TissDB: the
# report, HTML and action commands, and the interactive review driven through
# a pseudo-terminal (kb_review_tty.py).
source "$(dirname "$0")/with_tissdb.sh"
CPP_BUILD="${QS_KB_CPP_BUILD:-$REPO/cpp/build}"   # scripts/coverage.sh points this at cpp/build-cov
if [[ ! -x "$CPP_BUILD/kb_review" ]]; then make -C "$REPO/cpp" --no-print-directory >/dev/null; fi
review() { "$CPP_BUILD/kb_review" "$@"; }

tissdb_start
kb setup --no-default-seed >/dev/null
KEEP="$(kb add rule "Quote TissQL literals" --tag tissql --priority 9 --id keep-rule)"
DUP="$(kb add rule "quote tissql literals!" --tag quoting --priority 5 --id dup-rule)"
kb add guideline "No tags here" >/dev/null
kb record-task --project p --title "Broke the build" --summary s --outcome failed >/dev/null

check "report lists the duplicate and the failure" bash -c "$(declare -f review); CPP_BUILD='$CPP_BUILD' review report | grep -q 'duplicate_entries: 2 rules titled'"
check_exit "report --fail-on high fails while a high finding exists" 1 review report --fail-on high
check "report --json is valid JSON" bash -c "'$CPP_BUILD/kb_review' report --json | python3 -c 'import json,sys; json.load(sys.stdin)'"
check "html writes a review page" review html "$SCENARIO_DIR/review.html"
check "the page embeds the review data" grep -q 'id="review-data"' "$SCENARIO_DIR/review.html"
check_exit "the interactive review refuses to run without a terminal" 2 bash -c "'$CPP_BUILD/kb_review' </dev/null"
check_exit "merge needs a duplicate" 2 review merge keep-rule
check_exit "unknown commands are rejected" 2 review frobnicate
check_exit "promoting to an invalid kind fails" 1 review promote keep-rule --kind commandment

check "interactive review in a pseudo-terminal" python3 "$(dirname "$0")/kb_review_tty.py" "$CPP_BUILD/kb_review" "$KEEP" "$DUP"
check "the merge reached the knowledge base" bash -c "kb get dup-rule | grep -q '\"superseded_by\": \"keep-rule\"'"
check "promote raises an entry" bash -c "'$CPP_BUILD/kb_review' promote keep-rule --kind rule --priority 10 | grep -q 'priority 10'"
check "mark records a review without a new version" bash -c "'$CPP_BUILD/kb_review' mark keep-rule >/dev/null && kb get keep-rule | grep -q reviewed_at"
scenario_result
