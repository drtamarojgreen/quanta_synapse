"""Command-line interface: python3 -m quanta_synapse.knowledge_base <command> ...

Run with --help for the list of commands. Connection settings come from
QS_KB_HOST / QS_KB_PORT / QS_KB_DB / QS_KB_TOKEN or the matching options.
"""

import argparse
import json
import os
import sys

from . import schema
from .bootstrap import DEFAULT_SEED_FILE, bootstrap
from .knowledge_base import KBConfig, KnowledgeBase, KnowledgeBaseError
from .sql_script import (SqlScriptError, installed_templates, load_script_file, parse_script,
                         run_script)
from .budget import (BudgetError, calibration_report, estimate, format_duration, load_sizes,
                     load_tasks, parse_duration, prioritize)
from .odf import ODFError, document_as_text, read_document
from .odf_sync import (DocumentImportError, export_briefing_odt, export_entries_ods,
                       import_document)
from .sdd import SddError, history as sdd_history, init as sdd_init, record as sdd_record, scores as sdd_scores, status as sdd_status
from .scaffold import ScaffoldError, get_steps, list_stacks, render, scaffold
from .timers import (TimerError, clock_offset, list_timers, time_report, timer_start, timer_stop,
                     timer_summary, timer_switch)
from .tissdb_client import TissDBError


def _print_json(obj):
    print(json.dumps(obj, indent=2, ensure_ascii=False))


def _read_text(value, file_path):
    if file_path:
        with open(file_path, encoding="utf-8") if file_path != "-" else sys.stdin as f:
            return f.read()
    return value or ""


def _print_entries(entries):
    if not entries:
        print("(no entries)")
    for e in entries:
        status = "" if e.get("status") == "active" else f" [{e.get('status')}]"
        print(f"{e['id']}  {e['kind']:<11} p{e.get('priority')}  {e.get('scope')}{status}")
        print(f"    {e['title']}")
        if e["tags"]:
            print(f"    tags: {', '.join(e['tags'])}")


def _print_tasks(tasks):
    if not tasks:
        print("(no tasks)")
    for t in tasks:
        print(f"{t['id']}  {t.get('completed_at')}  {t.get('outcome'):<9} {t.get('project')}"
              f"{'  by ' + t['agent'] if t.get('agent') else ''}")
        print(f"    {t['title']}: {t.get('summary')}")


def build_parser():
    p = argparse.ArgumentParser(prog="python3 -m quanta_synapse.knowledge_base",
                                description="QuantaSynapse agent knowledge base (TissDB)")
    p.add_argument("--host")
    p.add_argument("--port", type=int)
    p.add_argument("--db", help="database name")
    p.add_argument("--token")
    sub = p.add_subparsers(dest="command", required=True)

    s = sub.add_parser("setup", help="create database/collections and load seed content")
    s.add_argument("--seed", action="append", default=[], help="extra seed JSON file")
    s.add_argument("--no-default-seed", action="store_true")
    s.add_argument("--reseed", action="store_true", help="overwrite seed entries")

    sub.add_parser("status", help="check connectivity and schema")
    sub.add_parser("stats", help="counts of entries, tasks and projects")

    s = sub.add_parser("briefing", help="guidance + recent tasks for a project")
    s.add_argument("project")
    s.add_argument("--tag", action="append")
    s.add_argument("--recent", type=int, default=5)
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
    g.add_argument("--three-point", nargs=3, metavar=("OPTIMISTIC", "LIKELY", "PESSIMISTIC"),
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
    return p


def run(args):
    cfg = KBConfig.from_env()
    for attr, val in (("host", args.host), ("port", args.port),
                      ("database", args.db), ("token", args.token)):
        if val is not None:
            setattr(cfg, attr, val)
    kb = KnowledgeBase(cfg)
    c = args.command

    if c == "setup":
        seeds = ([] if args.no_default_seed else [DEFAULT_SEED_FILE]) + args.seed
        _print_json(bootstrap(kb, seed_files=seeds, overwrite=args.reseed))
    elif c == "status":
        if not kb.is_available():
            print(f"TissDB is NOT reachable at {kb.client.base_url}")
            return 1
        info = kb.schema_info()
        print(f"TissDB reachable at {kb.client.base_url}")
        if info is None:
            print(f"Knowledge base '{cfg.database}' is not set up (run: setup)")
            return 1
        print(f"Knowledge base '{cfg.database}' schema v{info.get('schema_version')} "
              f"(created {info.get('created_at')})")
    elif c == "stats":
        _print_json(kb.stats())
    elif c == "briefing":
        if args.json:
            _print_json(kb.briefing(args.project, tags=args.tag, recent_tasks=args.recent))
        else:
            print(kb.format_briefing(args.project, tags=args.tag, recent_tasks=args.recent), end="")
    elif c == "add":
        eid = kb.add_entry(args.kind, args.title, body=_read_text(args.body, args.body_file),
                           scope=args.scope, tags=args.tag, priority=args.priority,
                           author=args.author, source_task=args.source_task, entry_id=args.id)
        print(eid)
    elif c == "find":
        res = kb.find_entries(kind=args.kind, project=args.project,
                              include_global=not args.no_global, tags=args.tag, text=args.text,
                              status=None if args.status == "any" else args.status,
                              limit=args.limit)
        _print_json(res) if args.json else _print_entries(res)
    elif c == "get":
        rec = kb.get_entry(args.id) or kb.get_task(args.id) or kb.get_project(args.id)
        if rec is None:
            print(f"No entry, task or project with id '{args.id}'", file=sys.stderr)
            return 1
        _print_json(rec)
    elif c == "update":
        changes = {k: v for k, v in (("title", args.title), ("scope", args.scope),
                                     ("tags", args.tag), ("priority", args.priority),
                                     ("kind", args.kind)) if v is not None}
        if args.body is not None or args.body_file:
            changes["body"] = _read_text(args.body, args.body_file)
        _print_json(kb.update_entry(args.id, expected_version=args.expected_version, **changes))
    elif c == "deprecate":
        _print_json(kb.deprecate_entry(args.id, superseded_by=args.superseded_by,
                                       reason=args.reason))
    elif c == "record-task":
        fields = {}
        if args.json_file:
            with open(args.json_file, encoding="utf-8") if args.json_file != "-" \
                    else sys.stdin as f:
                fields = json.load(f)
        for key in ("project", "title", "summary", "agent", "repository", "details",
                    "files_changed", "commands", "lessons", "related_entries", "tags",
                    "started_at", "completed_at", "task_id"):
            val = getattr(args, key)
            if val not in (None, "", []):
                fields[key] = val
        if args.outcome:
            fields["outcome"] = args.outcome
        if args.promote_lessons:
            fields["promote_lessons"] = True
        for key in ("estimate_minutes", "actual_minutes", "size", "lessons_scope"):
            if getattr(args, key) is not None:
                fields[key] = getattr(args, key)
        if args.timer:
            summary = timer_summary(timer_stop(kb, args.timer))
            fields.update({"started_at": summary["started_at"], "completed_at": summary["ended_at"],
                           "elapsed_minutes": max(summary["elapsed_minutes"], 0.01),
                           "waiting_minutes": summary["waiting_minutes"]})
            fields.setdefault("actual_minutes", max(summary["active_minutes"], 0.01))
            if summary["clock_note"]:
                fields["details"] = (fields.get("details", "") + "\n" + summary["clock_note"]).strip()
        missing = [k for k in ("project", "title", "summary") if not fields.get(k)]
        if missing:
            print(f"record-task: missing {', '.join(missing)}", file=sys.stderr)
            return 2
        print(kb.record_task(**fields))
    elif c == "tasks":
        res = kb.find_tasks(project=args.project, agent=args.agent, outcome=args.outcome,
                            tags=args.tag, text=args.text, since=args.since, limit=args.limit)
        _print_json(res) if args.json else _print_tasks(res)
    elif c == "project":
        print(kb.register_project(args.name, repository=args.repository,
                                  description=args.description, languages=args.language,
                                  build_cmd=args.build_cmd, test_cmd=args.test_cmd,
                                  notes=args.notes))
    elif c == "load-sql":
        script = load_script_file(args.file)
        _print_json(run_script(kb, script, dry_run=args.dry_run, force=args.force))
    elif c == "templates":
        rows = installed_templates(kb)
        if not rows:
            print("(no templates loaded)")
        for t in rows:
            print(f"{t.get('template'):<16} v{t.get('version')}  installed {t.get('installed_at')}"
                  f"  ({t.get('inserted')} rows from {t.get('source')})")
            if t.get("collections"):
                print(f"    collections: {t['collections']}")
            if t.get("description"):
                print(f"    {t['description']}")
    elif c == "odf-text":
        doc = read_document(args.file)
        if args.json:
            _print_json(doc)
        else:
            print(document_as_text(doc), end="")
    elif c == "import-odf":
        report = import_document(kb, args.file, doc_name=args.doc_name, default_scope=args.scope,
                                 dry_run=args.dry_run, force=args.force)
        prefix = "[dry run] " if args.dry_run else ""
        for key in ("added", "updated", "reactivated", "deprecated", "unchanged", "projects", "conflicts"):
            if report[key]:
                print(f"{prefix}{key} ({len(report[key])}):")
                for item in report[key]:
                    print(f"  {item}")
        if not any(report.values()):
            print("No guidance found. Use level-1 headings Rules/Instructions/Guidelines/Suggestions "
                  "with one level-2 heading per entry, or a sheet with kind and title columns.")
        return 1 if report["conflicts"] else 0
    elif c == "export-ods":
        n = export_entries_ods(kb, args.file, project=args.project,
                               include_deprecated=args.include_deprecated)
        print(f"Wrote {n} entries to {args.file}")
    elif c == "export-odt":
        export_briefing_odt(kb, args.file, args.project, tags=args.tag)
        print(f"Wrote the briefing for {args.project} to {args.file}")
    elif c == "estimate":
        result = estimate(kb, size=args.size,
                          minutes=parse_duration(args.minutes) if args.minutes else None,
                          three_point=[parse_duration(x) for x in args.three_point] if args.three_point else None,
                          factors=args.factor, project=args.project, calibrate=not args.no_calibration,
                          agent=args.agent)
        if args.json:
            _print_json(result)
        else:
            print(result["summary"])
            for w in result["warnings"]:
                print(f"warning: {w}")
    elif c == "prioritize":
        tasks = load_tasks(args.file)
        try:
            sizes = load_sizes(kb)
        except (BudgetError, TissDBError):
            sizes = None  # only needed for tasks given by size
        budget = parse_duration(args.budget) if args.budget else None
        plan = prioritize(tasks, budget_minutes=budget, sizes=sizes)
        if args.json:
            _print_json(plan)
        else:
            print(f"{'#':>3} {'id':<10} {'time':>6} {'score':>6} {'total':>6}  status / title")
            for t in plan:
                total = format_duration(t["cumulative"]) if t["cumulative"] is not None else ""
                line = f"{t['rank']:>3} {t['id']:<10} {format_duration(t['minutes']):>6} {t['score']:>6} {total:>6}  "
                line += t["title"] if t["status"] == "scheduled" else f"DEFERRED ({t['reason']}): {t['title']}"
                print(line)
            if budget is not None:
                used = sum(t["minutes"] for t in plan if t["status"] == "scheduled")
                print(f"\nScheduled {format_duration(used)} of {format_duration(budget)}.")
    elif c == "timer":
        if args.action == "status":
            rows = [kb.client.get("kb_timers", args.id)] if args.id else list_timers(kb, args.all)
            rows = [r for r in rows if r]
            if not rows:
                print("(no timers)")
            for r in rows:
                s_ = timer_summary(r)
                print(f"{r['_id']:<28} {s_['status']:<8} elapsed {s_['elapsed_minutes']:>7.1f}m  active "
                      f"{s_['active_minutes']:>7.1f}m  waiting {s_['waiting_minutes']:>6.1f}m  {r.get('title', '')}")
                if s_["clock_note"]:
                    print(f"{'':<28} {s_['clock_note']}")
            return 0
        if not args.id:
            print("timer: an id is required", file=sys.stderr)
            return 2
        if args.action == "exec":
            command = args.exec_command
            if not command:
                print("timer exec: give the command after --", file=sys.stderr)
                return 2
            import subprocess
            timer_switch(kb, args.id, "waiting")
            try:
                status = subprocess.call(command)
            finally:
                timer_switch(kb, args.id, "active")  # back to active even if the command failed
            return status
        if args.action == "start":
            timer_start(kb, args.id, project=args.project, title=args.title,
                        check_clock=args.check_clock, reference=args.reference)
        elif args.action == "wait":
            timer_switch(kb, args.id, "waiting")
        elif args.action == "resume":
            timer_switch(kb, args.id, "active")
        else:
            timer_stop(kb, args.id, check_clock=args.check_clock, reference=args.reference)
        s_ = timer_summary(kb.client.get("kb_timers", args.id))
        print(f"{args.id}: {s_['status']}, elapsed {s_['elapsed_minutes']}m, active {s_['active_minutes']}m, "
              f"waiting {s_['waiting_minutes']}m")
        if s_["clock_note"]:
            print(s_["clock_note"])
    elif c == "clock-check":
        c_ = clock_offset(args.reference)
        print(f"local clock offset {c_['offset']:+.2f}s ±{c_['error']:.2f}s against {c_['reference']} "
              f"(round trip {c_['rtt']:.2f}s); positive means the local clock is behind")
    elif c == "time-report":
        r = time_report(kb, project=args.project, since=args.since, until=args.until)
        if args.json:
            _print_json(r)
        else:
            print(f"{r['tasks']} tasks from {r['start']} to {r['end']}: span {r['span_minutes']}m, "
                  f"in tasks {r['task_minutes']}m ({r['coverage']:.0%}), outside tasks "
                  f"{r['unattributed_minutes']}m, waiting {r['waiting_minutes']}m")
            print(f"plan-level overhead: +{r['overhead_buffer']:.0%} on top of task estimates "
                  "(time spent outside recorded tasks)")
    elif c == "calibration":
        rows = calibration_report(kb, project=args.project, agent=args.agent)
        if not rows:
            print("No recorded tasks with both an estimate and an actual time yet "
                  "(record-task --estimate-minutes ... --actual-minutes ...).")
        for r in rows:
            print(f"size {r['size']:<3} tasks {r['tasks']:>3}  median actual/estimate {r['median_ratio']:.2f}  "
                  f"80th percentile {r['p80_ratio']:.2f}  underestimated {r['underestimated']:.0%}")
    elif c == "artifact":
        if not args.name:
            where = {"method": args.method} if args.method else {}
            rows = sorted(kb.client.select("kb_test_artifacts", where),
                          key=lambda r: (r.get("method", ""), r.get("sort_order", 0)))
            if not rows:
                print("(no artifacts; install the testing template: scripts/install_kb_template.sh testing_kb)")
            for r in rows:
                print(f"{r['artifact']:<26} {r['method']:<12} {r['location']}")
            return 0
        rows = kb.client.select("kb_test_artifacts", {"artifact": args.name})
        if not rows:
            print(f"error: no artifact named {args.name!r} (list them with: artifact)", file=sys.stderr)
            return 1
        skeleton = rows[0].get("skeleton", "")
        if not args.output:
            print(skeleton, end="" if skeleton.endswith("\n") else "\n")
            return 0
        if os.path.exists(args.output) and not args.force:
            print(f"error: {args.output} exists (use --force to overwrite)", file=sys.stderr)
            return 1
        os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
        with open(args.output, "w", encoding="utf-8") as f:
            f.write(skeleton if skeleton.endswith("\n") else skeleton + "\n")
        if skeleton.startswith("#!"):
            os.chmod(args.output, 0o755)
        print(f"Wrote {args.name} to {args.output}")
    elif c == "sdd-init":
        written, skipped = sdd_init(kb, args.repo, force=args.force, dry_run=args.dry_run,
                                    update=args.update)
        verb = "Would write" if args.dry_run else "Wrote"
        for rel in written:
            print(f"{verb} {rel}")
        for rel in skipped:
            print(f"Kept existing {rel} (use --force to overwrite)")
        print("\nNext: adjust roots and thresholds in tests/sorrel/sdd/facts/*.facts, fill sdd_restrictions.md "
              "and sorrel_checkins.md, then: make -C tests/sorrel/sdd baseline (records the scores) and "
              "make -C tests/sorrel/sdd run. Add a card and facts file per measurable project requirement.")
    elif c == "sdd-record":
        print(sdd_record(kb, args.project, args.results))
    elif c == "sdd-status":
        if args.history and not args.project:
            print("error: --history needs --project", file=sys.stderr)
            return 2
        rows = sdd_history(kb, args.project) if args.history else sdd_status(kb, args.project)
        if args.json:
            _print_json(rows)
            return 0
        if not rows:
            print("(no SDD runs recorded; sdd-record after make -C tests/sorrel/sdd run)")
        for r in rows:
            health = r.get("health")
            health_text = f"health {health:>5.1f}" if isinstance(health, (int, float)) else "health     -"
            print(f"{r['project']:<20} {health_text}  {r['outcome']:<7} passed {r['passed']:>3}  "
                  f"failed {r['failed']:>3}  skipped {r['skipped']:>3}  {r['recorded_at']}  {r.get('commit') or ''}")
            if not args.history:
                for key, value in sorted(sdd_scores(r).items()):
                    print(f"{'':<20}   {key:<32} {value:>6.1f}")
            for f in r.get("failures") or []:
                print(f"{'':<20} - {f}")
    elif c == "stacks":
        rows = list_stacks(kb)
        if not rows:
            print("(no stacks; install with scripts/install_test_framework_kb.sh)")
        for r in rows:
            print(f"{r['language'] + '/' + r['variant']:<22} {r['name']}")
            print(f"{'':<22} unit: {r['unit_framework']}")
            print(f"{'':<22} bdd:  {r['bdd_framework']}")
    elif c == "scaffold":
        result = scaffold(kb, args.language, args.dest, variant=args.variant, project=args.project,
                          force=args.force, dry_run=args.dry_run)
        stack, names = result["stack"], result["names"]
        verb = "Would write" if args.dry_run else "Wrote"
        print(f"{verb} {len(result['files'])} files for {stack['name']} into {args.dest} "
              f"(project name {names['{{project}}']}):")
        for path in result["files"]:
            print(f"  {path}")
        print("\nNext:")
        if stack.get("install_cmd"):
            print(f"  install:  {render(stack['install_cmd'], names)}")
        print(f"  test:     {render(stack['test_cmd'], names)}")
        if stack.get("coverage_cmd"):
            print(f"  coverage: {render(stack['coverage_cmd'], names)}")
        steps = get_steps(kb, args.language, args.variant)
        if steps:
            print("\nSteps (kb_tf_steps):")
            for st in steps:
                where = "general" if st["language"] == "*" else f"{st['language']}/{st['variant']}"
                print(f"  [{where} {st['step']}] {st['title']}")
    elif c == "sql":
        script = parse_script(args.statement, path="<command line>")
        if len(script.statements) != 1:
            print("sql: give exactly one statement", file=sys.stderr)
            return 2
        stmt = script.statements[0]
        if stmt.verb != "SELECT" and not args.allow_write:
            print(f"sql: {stmt.verb} changes data; pass --allow-write to run it", file=sys.stderr)
            return 2
        if stmt.collection not in kb.client.list_collections():
            # Writes to a missing collection would break TissDB's restart.
            print(f"sql: collection '{stmt.collection}' does not exist", file=sys.stderr)
            return 1
        _print_json(kb.client.query(stmt.text))
    elif c == "projects":
        for p in kb.list_projects():
            print(f"{p['name']:<24} {p.get('repository', '')}")
            if p.get("description"):
                print(f"    {p['description']}")
    else:
        # Every subcommand must be handled above; never report success for one that was not.
        print(f"error: command {c!r} is not implemented", file=sys.stderr)
        return 2
    return 0


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    # `timer exec <id> -- CMD ...`: the command is split off before parsing. (A REMAINDER
    # positional would also swallow the options of every other timer action.)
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
        return 1


if __name__ == "__main__":
    sys.exit(main())
