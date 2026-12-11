#!/usr/bin/env bash
# Manage the TissDB server that backs the QuantaSynapse knowledge base.
#
#   scripts/kb_server.sh start|stop|restart|status|logs
#
# Settings are read from $QS_KB_HOME/kb.env (written by install_knowledge_base.sh).
# QS_KB_HOME defaults to <repo>/.kb.
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
QS_KB_HOME="${QS_KB_HOME:-$REPO_DIR/.kb}"
ENV_FILE="$QS_KB_HOME/kb.env"

if [[ -f "$ENV_FILE" ]]; then
    # shellcheck disable=SC1090
    source "$ENV_FILE"
fi
QS_KB_HOST="${QS_KB_HOST:-127.0.0.1}"
QS_KB_PORT="${QS_KB_PORT:-9876}"
TISSDB_BIN="${QS_KB_TISSDB_BIN:-$QS_KB_HOME/bin/tissdb}"
DATA_DIR="${QS_KB_DATA_DIR:-$QS_KB_HOME/data}"
RUN_DIR="$QS_KB_HOME/run"
LOG_DIR="$QS_KB_HOME/logs"
LOG_FILE="$LOG_DIR/tissdb.log"
PID_FILE="$RUN_DIR/tissdb.pid"

log()  { printf '[kb_server] %s\n' "$*"; }
fail() { printf '[kb_server] ERROR: %s\n' "$*" >&2; exit 1; }

healthy() {
    python3 - "$QS_KB_HOST" "$QS_KB_PORT" <<'EOF' >/dev/null 2>&1
import sys, urllib.request
with urllib.request.urlopen(f"http://{sys.argv[1]}:{sys.argv[2]}/_health", timeout=2) as r:
    sys.exit(0 if r.status == 200 else 1)
EOF
}

port_in_use() {
    (exec 3<>"/dev/tcp/$QS_KB_HOST/$QS_KB_PORT") 2>/dev/null
}

running_pid() {
    [[ -f "$PID_FILE" ]] || return 1
    local pid
    pid="$(cat "$PID_FILE")"
    [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null || return 1
    echo "$pid"
}

cmd_start() {
    if pid="$(running_pid)"; then
        log "Already running (pid $pid) on port $QS_KB_PORT"
        return 0
    fi
    [[ -x "$TISSDB_BIN" ]] || fail "TissDB binary not found at $TISSDB_BIN (run scripts/install_knowledge_base.sh)"
    if port_in_use; then
        fail "Port $QS_KB_PORT is already in use by another process. Choose another port with install_knowledge_base.sh --port, or use --external to reuse a running TissDB."
    fi
    mkdir -p "$RUN_DIR" "$LOG_DIR" "$DATA_DIR"
    log "Starting TissDB on port $QS_KB_PORT (data: $DATA_DIR)"
    # TissDB writes tissdb_audit.log into its working directory.
    (
        cd "$RUN_DIR" || exit 1
        nohup "$TISSDB_BIN" --port "$QS_KB_PORT" --data-dir "$DATA_DIR" \
            </dev/null >>"$LOG_FILE" 2>&1 &
        echo $! >"$PID_FILE"
    )
    local pid
    pid="$(cat "$PID_FILE")"
    for _ in $(seq 1 50); do
        if ! kill -0 "$pid" 2>/dev/null; then
            rm -f "$PID_FILE"
            log "TissDB exited during startup. Last log lines:"
            tail -n 15 "$LOG_FILE" | grep -v '\[INFO\]' >&2 || true
            fail "TissDB failed to start (see $LOG_FILE)"
        fi
        if healthy; then
            log "TissDB is up (pid $pid)"
            return 0
        fi
        sleep 0.2
    done
    fail "TissDB did not become healthy within 10s (see $LOG_FILE)"
}

cmd_stop() {
    local pid
    if ! pid="$(running_pid)"; then
        log "Not running"
        rm -f "$PID_FILE"
        return 0
    fi
    log "Stopping TissDB (pid $pid)"
    kill -TERM "$pid"
    # Graceful shutdown flushes the memtable and saves state; give it time.
    for _ in $(seq 1 100); do
        kill -0 "$pid" 2>/dev/null || { rm -f "$PID_FILE"; log "Stopped"; return 0; }
        sleep 0.1
    done
    log "TissDB did not stop within 10s; sending SIGKILL"
    kill -KILL "$pid" 2>/dev/null || true
    rm -f "$PID_FILE"
}

cmd_status() {
    if pid="$(running_pid)"; then
        if healthy; then
            log "Running (pid $pid) and healthy on $QS_KB_HOST:$QS_KB_PORT"
        else
            log "Running (pid $pid) but not answering on $QS_KB_HOST:$QS_KB_PORT"
            return 1
        fi
    else
        log "Not running"
        return 3
    fi
}

case "${1:-}" in
    start)   cmd_start ;;
    stop)    cmd_stop ;;
    restart) cmd_stop; cmd_start ;;
    status)  cmd_status ;;
    logs)    tail -n "${2:-50}" "$LOG_FILE" ;;
    *) echo "Usage: $0 start|stop|restart|status|logs [lines]" >&2; exit 2 ;;
esac
