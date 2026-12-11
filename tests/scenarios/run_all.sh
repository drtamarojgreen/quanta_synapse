#!/usr/bin/env bash
# Runs every knowledge base scenario against its own throwaway TissDB:
# persistence across restarts, CLI exit statuses, LibreOffice round trips,
# template edit protection and idempotent installation.
#
#   tests/scenarios/run_all.sh            # all scenarios
#   tests/scenarios/run_all.sh persistence cli_exit_codes
#
# The installed knowledge base (.kb/) is never used. Exit status 1 if any
# scenario failed.
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [[ -z "$("$HERE/find_tissdb.sh" "$(cd "$HERE/../.." && pwd)")" ]]; then
    echo "no TissDB binary found (scripts/install_knowledge_base.sh builds one)"
    exit 1
fi
names=("$@")
if [[ ${#names[@]} -eq 0 ]]; then
    names=(persistence cli_exit_codes kb_cli kb_review odf_round_trip template_protection install_idempotent)
fi
failed=0
for name in "${names[@]}"; do
    if out="$("$HERE/$name.sh" 2>&1)"; then
        echo "PASS scenario $name"
    else
        echo "FAIL scenario $name"
        printf '%s\n' "$out" | tail -n 15 | sed 's/^/    /'
        failed=1
    fi
done
exit $failed
