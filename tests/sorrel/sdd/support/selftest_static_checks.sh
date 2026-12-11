#!/usr/bin/env bash
# Proves each static check can fail: plants one violation per check in a
# temporary fake repository and requires static_checks.py to report it.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FAKE="$(mktemp -d)"
trap 'rm -rf -- "${FAKE:?}"' EXIT

mkdir -p "$FAKE/python/quanta_synapse" "$FAKE/cpp/src/knowledge_base" "$FAKE/scripts"
# Pieces are joined at runtime so this script itself never matches the checks.
printf 'import requests\n' > "$FAKE/python/quanta_synapse/uses_dep.py"
printf '#include <boost/asio.hpp>\n' > "$FAKE/cpp/src/knowledge_base/dep.cpp"

failed=0
for check in stdlib-only cpp-dependency-free; do
    if out="$(python3 "$HERE/static_checks.py" "$check" "$FAKE" 2>&1)"; then
        echo "check $check did NOT detect its planted violation"
        failed=1
    else
        echo "check $check detected: $(printf '%s' "$out" | head -n 1)"
    fi
done
exit $failed
