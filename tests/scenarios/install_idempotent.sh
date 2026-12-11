#!/usr/bin/env bash
# install_knowledge_base.sh installs, and a second run changes nothing.
set -uo pipefail
SUPPORT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SUPPORT_DIR/../.." && pwd)"
HOME_DIR="$(mktemp -d)"
PORT="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')"
cleanup() { QS_KB_HOME="$HOME_DIR" "$REPO/scripts/kb_server.sh" stop >/dev/null 2>&1; rm -rf -- "${HOME_DIR:?}"; }
trap cleanup EXIT
unset QS_KB_HOST QS_KB_PORT QS_KB_DB QS_KB_TOKEN
failures=0
first="$("$REPO/scripts/install_knowledge_base.sh" --home "$HOME_DIR" --port "$PORT" 2>&1)" || { echo "FAIL first install"; echo "$first" | tail -5; exit 1; }
echo "$first" | grep -q "Seed 'seed.json': 13 added" && echo "PASS first install loads the seed" || { echo "FAIL first install seed"; failures=1; }
second="$("$REPO/scripts/install_knowledge_base.sh" --home "$HOME_DIR" --port "$PORT" 2>&1)" || { echo "FAIL second install"; echo "$second" | tail -5; exit 1; }
echo "$second" | grep -q "already exists" && echo "PASS second install reuses the database" || { echo "FAIL database not reused"; failures=1; }
echo "$second" | grep -q "0 added/updated, 13 already present" && echo "PASS second install keeps existing entries" || { echo "FAIL seed reloaded"; failures=1; }
exit $failures
