#!/usr/bin/env bash
# Print the path of a TissDB binary for throwaway test servers, or fail.
# Order: $QS_KB_TISSDB_BIN, <repo>/.kb/bin/tissdb, <repo>/../quanta_tissu/tissdb/build/tissdb
REPO="${1:?usage: find_tissdb.sh <repo-dir>}"
for candidate in "${QS_KB_TISSDB_BIN:-}" "$REPO/.kb/bin/tissdb" "$REPO/../quanta_tissu/tissdb/build/tissdb"; do
    if [[ -n "$candidate" && -x "$candidate" ]]; then
        echo "$candidate"
        exit 0
    fi
done
exit 1
