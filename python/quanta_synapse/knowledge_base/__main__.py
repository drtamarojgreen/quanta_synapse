"""Command-line interface: python3 -m quanta_synapse.knowledge_base <command> ...

Run with --help for the list of commands. Connection settings come from
QS_KB_HOST / QS_KB_PORT / QS_KB_DB / QS_KB_TOKEN or the matching options.
"""

import argparse
import sys

from . import schema
from .budget import BudgetError
from .cli_commands import EXIT_ERROR, EXIT_USAGE, HANDLERS
from .knowledge_base import KBConfig, KnowledgeBase, KnowledgeBaseError
from .odf import ODFError
from .odf_sync import DocumentImportError
from .scaffold import ScaffoldError
from .sdd import SddError
from .sql_script import SqlScriptError
from .timers import TimerError
from .tissdb_client import TissDBError

DEFAULT_RECENT_TASKS = 5
THREE_POINT_ARGS = 3


def _add_entry_and_core_parsers(sub):
    s = sub.add_parser("setup", help="create database/collections and load seed content")
    s.add_argument("--seed", action="append", default=[], help="extra seed JSON file")
    s.add_argument("--no-default-seed", action="store_true")
    s.add_argument("--reseed", action="store_true", help="overwrite seed entries")

    sub.add_parser("status", help="check connectivity and schema")
    sub.add_parser("stats", help="counts of entries, tasks and projects")

    s = sub.add_parser("briefing", help="guidance + recent tasks for a project")
    s.add_argument("project")
    s.add_argument("--tag", action="append")
    s.add_argument("--recent", type=int, default=DEFAULT_RECENT_TASKS)
    s.add_argument("--json", action="store_true")

    s = sub.add_parser("add", help="add a rule/instruction/guideline/suggestion")
    s.add_argument("kind", choices=schema.ENTRY_KINDS)
    s.add_argument("title")
    s.add_argument("--body")
    s.add_argument("--body-file", help="read body from file ('-' for stdin)")
    s.add_argument("--scope", default=schema.GLOBAL_SCOPE, help="'global' or a project name")
    s.add_argument("--tag", action="append")
    s.add_argument("--priority", type=int)
    s.add_argument("--author", default="")
    s.add_argument("--source-task", default="")
    s.add_argument("--id", help="explicit entry id")

    s = sub.add_parser("find", help="search entries")
    s.add_argument("--kind", action="append", choices=schema.ENTRY_KINDS)
    s.add_argument("--project")
    s.add_argument("--no-global", action="store_true")
    s.add_argument("--tag", action="append")
    s.add_argument("--text")
    s.add_argument("--status", default="active", help="active, deprecated or any")
    s.add_argument("--limit", type=int)
    s.add_argument("--json", action="store_true")

    s = sub.add_parser("get", help="show an entry, task or project by id")
    s.add_argument("id")

    s = sub.add_parser("update", help="update fields of an entry")
    s.add_argument("id")
    s.add_argument("--title")
    s.add_argument("--body")
    s.add_argument("--body-file")
    s.add_argument("--scope")
    s.add_argument("--tag", action="append", help="replaces all tags")
    s.add_argument("--priority", type=int)
    s.add_argument("--kind", choices=schema.ENTRY_KINDS)
    s.add_argument("--expected-version", type=int)

    s = sub.add_parser("deprecate", help="retire an entry")
    s.add_argument("id")
    s.add_argument("--superseded-by", default="")
    s.add_argument("--reason", default="")


def _add_task_and_project_parsers(sub):
    s = sub.add_parser("record-task", help="record a completed task")
    s.add_argument("--json-file", help="read all fields from a JSON object ('-' for stdin)")
    s.add_argument("--project")
    s.add_argument("--title")
    s.add_argument("--summary")
    s.add_argument("--outcome", choices=schema.TASK_OUTCOMES, help="default: success")
    s.add_argument("--agent", default="")
    s.add_argument("--repository", default="")
    s.add_argument("--details", default="")
    s.add_argument("--file", action="append", dest="files_changed")
    s.add_argument("--command", action="append", dest="commands")
    s.add_argument("--lesson", action="append", dest="lessons")
    s.add_argument("--related", action="append", dest="related_entries")
    s.add_argument("--tag", action="append", dest="tags")
    s.add_argument("--started-at", default="")
    s.add_argument("--completed-at", default="", help="ISO-8601 end time (default: now)")
    s.add_argument("--id", dest="task_id")
    s.add_argument("--promote-lessons", action="store_true",
                   help="also add each lesson as a suggestion (scoped to the project by default)")
    s.add_argument("--lessons-scope", help="scope for promoted lessons, e.g. global")
    s.add_argument("--timer", help="take start, end, active, waiting and elapsed time from this timer "
                                   "(stopped if still running)")
    s.add_argument("--estimate-minutes", type=float, help="estimate made before starting")
    s.add_argument("--size", help="size class estimated before starting (XS, S, M, L, XL)")
    s.add_argument("--actual-minutes", type=float,
                   help="time actually spent (default: completion time minus --started-at)")

    s = sub.add_parser("tasks", help="search task records")
    s.add_argument("--project")
    s.add_argument("--agent")
    s.add_argument("--outcome", choices=schema.TASK_OUTCOMES)
    s.add_argument("--tag", action="append")
    s.add_argument("--text")
    s.add_argument("--since", help="ISO-8601 timestamp, e.g. 2026-12-01T00:00:00Z")
    s.add_argument("--limit", type=int)
    s.add_argument("--json", action="store_true")

    s = sub.add_parser("project", help="register or update a project")
    s.add_argument("name")
    s.add_argument("--repository", default="")
    s.add_argument("--description", default="")
    s.add_argument("--language", action="append")
    s.add_argument("--build-cmd", default="")
    s.add_argument("--test-cmd", default="")
    s.add_argument("--notes", default="")
    sub.add_parser("projects", help="list projects")


def _add_document_and_budget_parsers(sub):
    s = sub.add_parser("load-sql", help="load a knowledge base SQL template (.tissql)")
    s.add_argument("file")
    s.add_argument("--dry-run", action="store_true", help="validate only; do not contact TissDB")
    s.add_argument("--force", action="store_true",
                   help="replace template entries even if agents edited them")
    sub.add_parser("templates", help="list SQL templates loaded into the knowledge base")

    s = sub.add_parser("odf-text", help="print the text and structure of an OpenDocument file")
    s.add_argument("file")
    s.add_argument("--json", action="store_true")

    s = sub.add_parser("import-odf", help="create/update entries from a Writer or Calc document")
    s.add_argument("file")
    s.add_argument("--doc-name", help="identity of the document (default: file name)")
    s.add_argument("--scope", default=schema.GLOBAL_SCOPE, help="default scope for its entries")
    s.add_argument("--dry-run", action="store_true", help="report changes without making them")
    s.add_argument("--force", action="store_true", help="overwrite entries edited in the knowledge base")

    s = sub.add_parser("export-ods", help="write entries to a Calc spreadsheet (re-importable)")
    s.add_argument("file")
    s.add_argument("--project")
    s.add_argument("--include-deprecated", action="store_true")

    s = sub.add_parser("export-odt", help="write a project's briefing as a Writer document")
    s.add_argument("project")
    s.add_argument("file")
    s.add_argument("--tag", action="append")

    s = sub.add_parser("estimate", help="estimate a task's duration (task_budgeting template)")
    g = s.add_mutually_exclusive_group(required=True)
    g.add_argument("--size", help="size class, e.g. S or M")
    g.add_argument("--minutes", help="point estimate, e.g. 90, 1.5h, 2d")
    g.add_argument("--three-point", nargs=THREE_POINT_ARGS, metavar=("OPTIMISTIC", "LIKELY", "PESSIMISTIC"),
                   help="three durations, e.g. 30m 1h 3h")
    s.add_argument("--factor", action="append", default=[], help="adjustment factor (repeatable)")
    s.add_argument("--project", help="calibrate with this project's recorded tasks")
    s.add_argument("--agent", help="calibrate with this agent's (or person's) recorded tasks")
    s.add_argument("--no-calibration", action="store_true")
    s.add_argument("--json", action="store_true")

    s = sub.add_parser("prioritize", help="order tasks by value per hour and fit them into a budget")
    s.add_argument("file", help=".json, .csv or .ods task list")
    s.add_argument("--budget", help="time available, e.g. 240, 4h, 2d")
    s.add_argument("--json", action="store_true")


def _add_timer_sdd_and_sql_parsers(sub):
    s = sub.add_parser("timer", help="time a task: start, wait, resume, stop, status")
    s.add_argument("action", choices=["start", "wait", "resume", "stop", "status", "exec"],
                   help="exec ID -- CMD...: run a command, counting its duration as waiting time")
    s.add_argument("id", nargs="?", help="timer id (use the task id you will record)")
    s.add_argument("--project", default="")
    s.add_argument("--title", default="")
    s.add_argument("--check-clock", action="store_true",
                   help="compare the local clock with a reference server at start and stop")
    s.add_argument("--reference", help="time reference URL (default: $QS_KB_TIME_REFERENCE)")
    s.add_argument("--all", action="store_true", help="status: include stopped timers")

    s = sub.add_parser("clock-check", help="offset of the local clock from a reference server")
    s.add_argument("--reference", help="URL whose HTTP Date header is the reference (default: $QS_KB_TIME_REFERENCE)")

    s = sub.add_parser("time-report", help="how much of a period recorded tasks cover")
    s.add_argument("--project")
    s.add_argument("--since", help="ISO-8601 start (default: earliest task)")
    s.add_argument("--until", help="ISO-8601 end (default: latest task)")
    s.add_argument("--json", action="store_true")

    s = sub.add_parser("calibration", help="how recorded actual times compare with estimates")
    s.add_argument("--project")
    s.add_argument("--agent")

    s = sub.add_parser("artifact", help="list testing artifacts or write one to a file")
    s.add_argument("name", nargs="?", help="artifact key, e.g. sdd-card-runner-source")
    s.add_argument("--output", help="write the skeleton to this file (default: print it)")
    s.add_argument("--method", help="with no name: list only this method's artifacts")
    s.add_argument("--force", action="store_true", help="overwrite an existing file")

    s = sub.add_parser("sdd-init", help="write an SDD health suite (runner, measuring cards, facts) into a repository")
    s.add_argument("repo", help="repository root")
    s.add_argument("--force", action="store_true", help="overwrite existing files, including project-owned ones")
    s.add_argument("--update", action="store_true",
                   help="replace the shared tooling (runner, Makefile, detect_facts.sh, .gitignore, "
                        "health cards) with the current versions; keep project files and facts")
    s.add_argument("--dry-run", action="store_true")

    s = sub.add_parser("sdd-record", help="store the results of an SDD run")
    s.add_argument("--project", required=True)
    s.add_argument("--results", default="tests/sorrel/sdd/results.json",
                   help="card_runner --json output (default: tests/sorrel/sdd/results.json)")

    s = sub.add_parser("sdd-status", help="latest SDD health of every project")
    s.add_argument("--project")
    s.add_argument("--history", action="store_true", help="every recorded run of --project, oldest first")
    s.add_argument("--json", action="store_true")

    sub.add_parser("stacks", help="list test framework stacks (language/variant)")
    s = sub.add_parser("scaffold", help="write a test framework skeleton into a project")
    s.add_argument("language", help="e.g. cpp, python, ruby, php, typescript, go")
    s.add_argument("dest", help="project directory (created if missing)")
    s.add_argument("--variant", default="standard")
    s.add_argument("--project", help="project name for placeholders (default: directory name)")
    s.add_argument("--force", action="store_true", help="overwrite existing files")
    s.add_argument("--dry-run", action="store_true", help="list the files without writing")

    s = sub.add_parser("sql", help="run one TissQL statement and print the rows as JSON")
    s.add_argument("statement")
    s.add_argument("--allow-write", action="store_true",
                   help="permit INSERT/UPDATE/DELETE (default: SELECT only)")


def build_parser():
    p = argparse.ArgumentParser(prog="python3 -m quanta_synapse.knowledge_base",
                                description="QuantaSynapse agent knowledge base (TissDB)")
    p.add_argument("--host")
    p.add_argument("--port", type=int)
    p.add_argument("--db", help="database name")
    p.add_argument("--token")
    sub = p.add_subparsers(dest="command", required=True)
    _add_entry_and_core_parsers(sub)
    _add_task_and_project_parsers(sub)
    _add_document_and_budget_parsers(sub)
    _add_timer_sdd_and_sql_parsers(sub)
    return p


def run(args):
    cfg = KBConfig.from_env()
    for attr, val in (("host", args.host), ("port", args.port),
                      ("database", args.db), ("token", args.token)):
        if val is not None:
            setattr(cfg, attr, val)
    kb = KnowledgeBase(cfg)
    handler = HANDLERS.get(args.command)
    if handler is None:
        print(f"error: command {args.command!r} is not implemented", file=sys.stderr)
        return EXIT_USAGE
    return handler(kb, args, cfg)


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    # `timer exec <id> -- CMD ...`: the command is split off before parsing.
    exec_command = []
    if "--" in argv and "timer" in argv[:argv.index("--")]:
        cut = argv.index("--")
        argv, exec_command = argv[:cut], argv[cut + 1:]
    args = build_parser().parse_args(argv)
    args.exec_command = exec_command
    try:
        return run(args)
    except (TissDBError, KnowledgeBaseError, SqlScriptError, ScaffoldError, ODFError,
            DocumentImportError, BudgetError, TimerError, SddError, ValueError, RuntimeError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return EXIT_ERROR


if __name__ == "__main__":
    sys.exit(main())
