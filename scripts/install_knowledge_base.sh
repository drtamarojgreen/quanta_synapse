#!/usr/bin/env bash
# Install the QuantaSynapse agent knowledge base.
#
# 1. Locates (or clones) quanta_tissu and builds the TissDB server.
# 2. Installs the binary and a config file (kb.env) under $QS_KB_HOME.
# 3. Starts TissDB in the background (scripts/kb_server.sh).
# 4. Creates the knowledge base database, its collections and seed content.
#
# Re-running is safe: the build is incremental, a running server is reused,
# and existing knowledge base content is never overwritten (unless --reseed).
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

QS_KB_HOME="${QS_KB_HOME:-$REPO_DIR/.kb}"
TISSU_DIR="${QS_TISSU_DIR:-}"
TISSU_REPO="https://github.com/drtamarojgreen/quanta_tissu"
HOST="127.0.0.1"
PORT="9876"
DB="knowledge_base"
TOKEN="static_test_token"
REBUILD=0
START=1
SEED=1
RESEED=0
EXTERNAL=0
EXTRA_SEEDS=()

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]

Options:
  --tissu-dir DIR   quanta_tissu checkout to build TissDB from
                    (default: \$QS_TISSU_DIR, then ../quanta_tissu, else clone)
  --tissu-repo URL  repository to clone if no checkout is found
                    (default: $TISSU_REPO)
  --home DIR        install directory for binary, data, logs and kb.env
                    (default: \$QS_KB_HOME or <repo>/.kb)
  --port PORT       TissDB port (default: $PORT)
  --db NAME         knowledge base database name (default: $DB)
  --external HOST   do not build or start TissDB; set up the knowledge base in
                    an already-running TissDB at HOST:PORT
  --rebuild         rebuild TissDB from scratch (make clean)
  --no-start        build and install only; do not start or set up the database
  --no-seed         create the schema without loading seed content
  --reseed          overwrite seed entries/projects with the shipped versions
  --seed FILE       load an additional seed JSON file (repeatable)
  -h, --help        show this help
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --tissu-dir)  TISSU_DIR="$2"; shift 2 ;;
        --tissu-repo) TISSU_REPO="$2"; shift 2 ;;
        --home)       QS_KB_HOME="$2"; shift 2 ;;
        --port)       PORT="$2"; shift 2 ;;
        --db)         DB="$2"; shift 2 ;;
        --external)   EXTERNAL=1; HOST="$2"; shift 2 ;;
        --rebuild)    REBUILD=1; shift ;;
        --no-start)   START=0; shift ;;
        --no-seed)    SEED=0; shift ;;
        --reseed)     RESEED=1; shift ;;
        --seed)       EXTRA_SEEDS+=("$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"); shift 2 ;;
        -h|--help)    usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

step() { printf '\n==> %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
fail() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }

[[ "$PORT" =~ ^[0-9]+$ ]] || fail "--port must be a number"
[[ "$DB" =~ ^[A-Za-z0-9_][A-Za-z0-9_.-]*$ ]] || fail "--db may contain only letters, digits, '_', '.' and '-'"

# ---------------------------------------------------------------- prerequisites
step "Checking prerequisites"
command -v python3 >/dev/null || fail "python3 is required"
python3 -c 'import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)' \
    || fail "Python 3.8 or newer is required"
info "python3: $(python3 --version 2>&1)"
if [[ $EXTERNAL -eq 0 ]]; then
    command -v g++ >/dev/null || fail "g++ (C++17) is required to build TissDB"
    command -v make >/dev/null || fail "make is required to build TissDB"
    info "g++: $(g++ -dumpfullversion 2>/dev/null || g++ -dumpversion)"
fi

mkdir -p "$QS_KB_HOME"/{bin,data,logs,run}
QS_KB_HOME="$(cd "$QS_KB_HOME" && pwd)"

if [[ $EXTERNAL -eq 0 ]]; then
    # ------------------------------------------------------ locate quanta_tissu
    step "Locating quanta_tissu"
    if [[ -z "$TISSU_DIR" ]]; then
        if [[ -f "$REPO_DIR/../quanta_tissu/tissdb/Makefile" ]]; then
            TISSU_DIR="$REPO_DIR/../quanta_tissu"
        else
            TISSU_DIR="$QS_KB_HOME/src/quanta_tissu"
            if [[ ! -d "$TISSU_DIR/.git" ]]; then
                command -v git >/dev/null || fail "git is required to clone quanta_tissu (or pass --tissu-dir)"
                info "Cloning $TISSU_REPO into $TISSU_DIR"
                mkdir -p "$(dirname "$TISSU_DIR")"
                git clone --depth 1 "$TISSU_REPO" "$TISSU_DIR"
            fi
        fi
    fi
    [[ -f "$TISSU_DIR/tissdb/Makefile" ]] || fail "$TISSU_DIR does not look like a quanta_tissu checkout (no tissdb/Makefile)"
    TISSU_DIR="$(cd "$TISSU_DIR" && pwd)"
    info "Using $TISSU_DIR"

    # ------------------------------------------------------------- build TissDB
    step "Building TissDB"
    if [[ $REBUILD -eq 1 ]]; then
        make -C "$TISSU_DIR/tissdb" clean >/dev/null
    fi
    BUILD_LOG="$QS_KB_HOME/logs/build.log"
    if ! make -C "$TISSU_DIR/tissdb" >"$BUILD_LOG" 2>&1; then
        grep -E 'error' "$BUILD_LOG" | head -n 20 >&2 || true
        fail "TissDB build failed (full log: $BUILD_LOG)"
    fi
    info "Build OK (log: $BUILD_LOG)"

    # A running server keeps the old binary open; replace it atomically.
    install -m 0755 "$TISSU_DIR/tissdb/build/tissdb" "$QS_KB_HOME/bin/tissdb.new"
    mv -f "$QS_KB_HOME/bin/tissdb.new" "$QS_KB_HOME/bin/tissdb"
    info "Installed $QS_KB_HOME/bin/tissdb"
fi

# --------------------------------------------------------------------- config
step "Writing configuration"
cat >"$QS_KB_HOME/kb.env" <<EOF
# QuantaSynapse knowledge base settings. Source this file to use the
# Python/C++ interfaces and CLI with this installation:
#   source "$QS_KB_HOME/kb.env"
export QS_KB_HOME="$QS_KB_HOME"
export QS_KB_HOST="$HOST"
export QS_KB_PORT="$PORT"
export QS_KB_DB="$DB"
export QS_KB_TOKEN="$TOKEN"
export QS_KB_EXTERNAL="$EXTERNAL"
export PYTHONPATH="$REPO_DIR/python\${PYTHONPATH:+:\$PYTHONPATH}"
EOF
info "Wrote $QS_KB_HOME/kb.env"
# shellcheck disable=SC1091
source "$QS_KB_HOME/kb.env"

if [[ $START -eq 0 ]]; then
    step "Done (--no-start): start later with scripts/kb_server.sh start, then run setup"
    exit 0
fi

# --------------------------------------------------------------------- start
if [[ $EXTERNAL -eq 0 ]]; then
    step "Starting TissDB"
    "$REPO_DIR/scripts/kb_server.sh" start
fi

# ------------------------------------------------------- set up knowledge base
step "Setting up knowledge base '$DB'"
SETUP_ARGS=(setup)
[[ $SEED -eq 0 ]] && SETUP_ARGS+=(--no-default-seed)
[[ $RESEED -eq 1 ]] && SETUP_ARGS+=(--reseed)
for f in "${EXTRA_SEEDS[@]+"${EXTRA_SEEDS[@]}"}"; do SETUP_ARGS+=(--seed "$f"); done
python3 -m quanta_synapse.knowledge_base "${SETUP_ARGS[@]}"
python3 -m quanta_synapse.knowledge_base status

cat <<EOF

Knowledge base is ready.

  Use it from a shell:   source "$QS_KB_HOME/kb.env"
                         python3 -m quanta_synapse.knowledge_base briefing quanta_synapse
  Manage the server:     scripts/kb_server.sh status|stop|start|restart|logs
  C++ interface:         make -C cpp && cpp/build/kb_cli briefing quanta_synapse

Note: TissDB listens on all network interfaces and accepts a fixed, well-known
token. Run it only on a trusted machine or behind a firewall.
EOF
