#!/usr/bin/env bash
# Reinstalling a template never silently discards entries edited in the knowledge base.
source "$(dirname "$0")/with_tissdb.sh"
tissdb_start
T="$REPO/knowledge_base/templates/testing/testing_kb.tissql"
check "template installs" kb load-sql "$T"
check "template reinstalls while unedited" kb load-sql "$T"
ID="$(kb sql "SELECT _id FROM kb_entries WHERE template_key = 'sdd-generate-facts'" | python3 -c 'import json,sys; print(json.load(sys.stdin)[0]["_id"])')"
check "edit a template entry" kb update "$ID" --priority 4
check_exit "reinstall refuses to discard the edit" 1 kb load-sql "$T"
check "the edit is still there" bash -c "kb get '$ID' | grep -q '\"priority\": 4'"
check "--force replaces it" kb load-sql "$T" --force
scenario_result
