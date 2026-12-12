"""Command handlers for the QuantaSynapse knowledge base CLI."""

import json
import os
import subprocess
import sys

from . import schema
from .bootstrap import DEFAULT_SEED_FILE, bootstrap
from .budget import (BudgetError, calibration_report, estimate, format_duration, load_sizes,
                     load_tasks, parse_duration, prioritize)
from .odf import document_as_text, read_document
from .odf_sync import export_briefing_odt, export_entries_ods, import_document
from .scaffold import get_steps, list_stacks, render, scaffold
from .sdd import (history as sdd_history, init as sdd_init, record as sdd_record,
                  scores as sdd_scores, status as sdd_status)
from .sql_script import installed_templates, load_script_file, parse_script, run_script
from .timers import (clock_offset, list_timers, time_report, timer_start, timer_stop,
                     timer_summary, timer_switch)
from .tissdb_client import TissDBError

MIN_RECORDED_MINUTES = 0.01
EXIT_OK = 0
EXIT_ERROR = 1
EXIT_USAGE = 2
EXECUTABLE_MODE = 0o755


def print_json(obj):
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
        agent = "  by " + t["agent"] if t.get("agent") else ""
        print(f"{t['id']}  {t.get('completed_at')}  {t.get('outcome'):<9} {t.get('project')}{agent}")
        print(f"    {t['title']}: {t.get('summary')}")


def cmd_setup(kb, args, _cfg):
    seeds = ([] if args.no_default_seed else [DEFAULT_SEED_FILE]) + args.seed
    print_json(bootstrap(kb, seed_files=seeds, overwrite=args.reseed))
    return EXIT_OK


def cmd_status(kb, _args, cfg):
    if not kb.is_available():
        print(f"TissDB is NOT reachable at {kb.client.base_url}")
        return EXIT_ERROR
    info = kb.schema_info()
    print(f"TissDB reachable at {kb.client.base_url}")
    if info is None:
        print(f"Knowledge base '{cfg.database}' is not set up (run: setup)")
        return EXIT_ERROR
    print(f"Knowledge base '{cfg.database}' schema v{info.get('schema_version')} "
          f"(created {info.get('created_at')})")
    return EXIT_OK


def cmd_stats(kb, _args, _cfg):
    print_json(kb.stats())
    return EXIT_OK


def cmd_briefing(kb, args, _cfg):
    if args.json:
        print_json(kb.briefing(args.project, tags=args.tag, recent_tasks=args.recent))
    else:
        print(kb.format_briefing(args.project, tags=args.tag, recent_tasks=args.recent), end="")
    return EXIT_OK


def cmd_add(kb, args, _cfg):
    eid = kb.add_entry(
        args.kind, args.title, body=_read_text(args.body, args.body_file),
        scope=args.scope, tags=args.tag, priority=args.priority,
        author=args.author, source_task=args.source_task, entry_id=args.id)
    print(eid)
    return EXIT_OK


def cmd_find(kb, args, _cfg):
    status = None if args.status == "any" else args.status
    res = kb.find_entries(
        kind=args.kind, project=args.project, include_global=not args.no_global,
        tags=args.tag, text=args.text, status=status, limit=args.limit)
    print_json(res) if args.json else _print_entries(res)
    return EXIT_OK


def cmd_get(kb, args, _cfg):
    rec = kb.get_entry(args.id) or kb.get_task(args.id) or kb.get_project(args.id)
    if rec is None:
        print(f"No entry, task or project with id '{args.id}'", file=sys.stderr)
        return EXIT_ERROR
    print_json(rec)
    return EXIT_OK


def cmd_update(kb, args, _cfg):
    changes = {k: v for k, v in (
        ("title", args.title), ("scope", args.scope), ("tags", args.tag),
        ("priority", args.priority), ("kind", args.kind)) if v is not None}
    if args.body is not None or args.body_file:
        changes["body"] = _read_text(args.body, args.body_file)
    print_json(kb.update_entry(args.id, expected_version=args.expected_version, **changes))
    return EXIT_OK


def cmd_deprecate(kb, args, _cfg):
    print_json(kb.deprecate_entry(args.id, superseded_by=args.superseded_by, reason=args.reason))
    return EXIT_OK


def _apply_task_timer(kb, timer_id, fields):
    summary = timer_summary(timer_stop(kb, timer_id))
    fields.update({
        "started_at": summary["started_at"],
        "completed_at": summary["ended_at"],
        "elapsed_minutes": max(summary["elapsed_minutes"], MIN_RECORDED_MINUTES),
        "waiting_minutes": summary["waiting_minutes"],
    })
    fields.setdefault("actual_minutes", max(summary["active_minutes"], MIN_RECORDED_MINUTES))
    if summary["clock_note"]:
        fields["details"] = (fields.get("details", "") + "\n" + summary["clock_note"]).strip()


def cmd_record_task(kb, args, _cfg):
    fields = {}
    if args.json_file:
        with open(args.json_file, encoding="utf-8") if args.json_file != "-" else sys.stdin as f:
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
        _apply_task_timer(kb, args.timer, fields)
    missing = [k for k in ("project", "title", "summary") if not fields.get(k)]
    if missing:
        print(f"record-task: missing {', '.join(missing)}", file=sys.stderr)
        return EXIT_USAGE
    print(kb.record_task(**fields))
    return EXIT_OK


def cmd_tasks(kb, args, _cfg):
    res = kb.find_tasks(
        project=args.project, agent=args.agent, outcome=args.outcome,
        tags=args.tag, text=args.text, since=args.since, limit=args.limit)
    print_json(res) if args.json else _print_tasks(res)
    return EXIT_OK


def cmd_project(kb, args, _cfg):
    print(kb.register_project(
        args.name, repository=args.repository, description=args.description,
        languages=args.language, build_cmd=args.build_cmd, test_cmd=args.test_cmd,
        notes=args.notes))
    return EXIT_OK


def cmd_projects(kb, _args, _cfg):
    for p in kb.list_projects():
        print(f"{p['name']:<24} {p.get('repository', '')}")
        if p.get("description"):
            print(f"    {p['description']}")
    return EXIT_OK


def cmd_load_sql(kb, args, _cfg):
    script = load_script_file(args.file)
    print_json(run_script(kb, script, dry_run=args.dry_run, force=args.force))
    return EXIT_OK


def cmd_templates(kb, _args, _cfg):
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
    return EXIT_OK


def cmd_odf_text(_kb, args, _cfg):
    doc = read_document(args.file)
    if args.json:
        print_json(doc)
    else:
        print(document_as_text(doc), end="")
    return EXIT_OK


def cmd_import_odf(kb, args, _cfg):
    report = import_document(
        kb, args.file, doc_name=args.doc_name, default_scope=args.scope,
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
    return EXIT_ERROR if report["conflicts"] else EXIT_OK


def cmd_export_ods(kb, args, _cfg):
    n = export_entries_ods(kb, args.file, project=args.project,
                           include_deprecated=args.include_deprecated)
    print(f"Wrote {n} entries to {args.file}")
    return EXIT_OK


def cmd_export_odt(kb, args, _cfg):
    export_briefing_odt(kb, args.file, args.project, tags=args.tag)
    print(f"Wrote the briefing for {args.project} to {args.file}")
    return EXIT_OK


def cmd_estimate(kb, args, _cfg):
    minutes = parse_duration(args.minutes) if args.minutes else None
    three = [parse_duration(x) for x in args.three_point] if args.three_point else None
    result = estimate(
        kb, size=args.size, minutes=minutes, three_point=three, factors=args.factor,
        project=args.project, calibrate=not args.no_calibration, agent=args.agent)
    if args.json:
        print_json(result)
    else:
        print(result["summary"])
        for w in result["warnings"]:
            print(f"warning: {w}")
    return EXIT_OK


def cmd_prioritize(kb, args, _cfg):
    tasks = load_tasks(args.file)
    try:
        sizes = load_sizes(kb)
    except (BudgetError, TissDBError):
        sizes = None  # only needed for tasks given by size
    budget = parse_duration(args.budget) if args.budget else None
    plan = prioritize(tasks, budget_minutes=budget, sizes=sizes)
    if args.json:
        print_json(plan)
        return EXIT_OK
    print(f"{'#':>3} {'id':<10} {'time':>6} {'score':>6} {'total':>6}  status / title")
    for t in plan:
        total = format_duration(t["cumulative"]) if t["cumulative"] is not None else ""
        head = f"{t['rank']:>3} {t['id']:<10} {format_duration(t['minutes']):>6} {t['score']:>6} {total:>6}  "
        tail = t["title"] if t["status"] == "scheduled" else f"DEFERRED ({t['reason']}): {t['title']}"
        print(head + tail)
    if budget is not None:
        used = sum(t["minutes"] for t in plan if t["status"] == "scheduled")
        print(f"\nScheduled {format_duration(used)} of {format_duration(budget)}.")
    return EXIT_OK


def _print_timer_status(kb, args):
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
    return EXIT_OK


def cmd_timer(kb, args, _cfg):
    if args.action == "status":
        return _print_timer_status(kb, args)
    if not args.id:
        print("timer: an id is required", file=sys.stderr)
        return EXIT_USAGE
    if args.action == "exec":
        if not args.exec_command:
            print("timer exec: give the command after --", file=sys.stderr)
            return EXIT_USAGE
        timer_switch(kb, args.id, "waiting")
        try:
            return subprocess.call(args.exec_command)
        finally:
            timer_switch(kb, args.id, "active")  # back to active even if the command failed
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
    return EXIT_OK


def cmd_clock_check(_kb, args, _cfg):
    c_ = clock_offset(args.reference)
    print(f"local clock offset {c_['offset']:+.2f}s ±{c_['error']:.2f}s against {c_['reference']} "
          f"(round trip {c_['rtt']:.2f}s); positive means the local clock is behind")
    return EXIT_OK


def cmd_time_report(kb, args, _cfg):
    r = time_report(kb, project=args.project, since=args.since, until=args.until)
    if args.json:
        print_json(r)
        return EXIT_OK
    print(f"{r['tasks']} tasks from {r['start']} to {r['end']}: span {r['span_minutes']}m, "
          f"in tasks {r['task_minutes']}m ({r['coverage']:.0%}), outside tasks "
          f"{r['unattributed_minutes']}m, waiting {r['waiting_minutes']}m")
    print(f"plan-level overhead: +{r['overhead_buffer']:.0%} on top of task estimates "
          "(time spent outside recorded tasks)")
    return EXIT_OK


def cmd_calibration(kb, args, _cfg):
    rows = calibration_report(kb, project=args.project, agent=args.agent)
    if not rows:
        print("No recorded tasks with both an estimate and an actual time yet "
              "(record-task --estimate-minutes ... --actual-minutes ...).")
    for r in rows:
        print(f"size {r['size']:<3} tasks {r['tasks']:>3}  median actual/estimate {r['median_ratio']:.2f}  "
              f"80th percentile {r['p80_ratio']:.2f}  underestimated {r['underestimated']:.0%}")
    return EXIT_OK


def cmd_artifact(kb, args, _cfg):
    if not args.name:
        where = {"method": args.method} if args.method else {}
        rows = sorted(kb.client.select("kb_test_artifacts", where),
                      key=lambda r: (r.get("method", ""), r.get("sort_order", 0)))
        if not rows:
            print("(no artifacts; install the testing template: scripts/install_kb_template.sh testing_kb)")
        for r in rows:
            print(f"{r['artifact']:<26} {r['method']:<12} {r['location']}")
        return EXIT_OK
    rows = kb.client.select("kb_test_artifacts", {"artifact": args.name})
    if not rows:
        print(f"error: no artifact named {args.name!r} (list them with: artifact)", file=sys.stderr)
        return EXIT_ERROR
    skeleton = rows[0].get("skeleton", "")
    if not args.output:
        print(skeleton, end="" if skeleton.endswith("\n") else "\n")
        return EXIT_OK
    if os.path.exists(args.output) and not args.force:
        print(f"error: {args.output} exists (use --force to overwrite)", file=sys.stderr)
        return EXIT_ERROR
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "w", encoding="utf-8") as f:
        f.write(skeleton if skeleton.endswith("\n") else skeleton + "\n")
    if skeleton.startswith("#!"):
        os.chmod(args.output, EXECUTABLE_MODE)
    print(f"Wrote {args.name} to {args.output}")
    return EXIT_OK


def cmd_sdd_init(kb, args, _cfg):
    written, skipped = sdd_init(kb, args.repo, force=args.force, dry_run=args.dry_run, update=args.update)
    verb = "Would write" if args.dry_run else "Wrote"
    for rel in written:
        print(f"{verb} {rel}")
    for rel in skipped:
        print(f"Kept existing {rel} (use --force to overwrite)")
    print("\nNext: adjust roots and thresholds in tests/sorrel/sdd/facts/*.facts, fill sdd_restrictions.md "
          "and sorrel_checkins.md, then: make -C tests/sorrel/sdd baseline (records the scores) and "
          "make -C tests/sorrel/sdd run. Add a card and facts file per measurable project requirement.")
    return EXIT_OK


def cmd_sdd_record(kb, args, _cfg):
    print(sdd_record(kb, args.project, args.results))
    return EXIT_OK


def cmd_sdd_status(kb, args, _cfg):
    if args.history and not args.project:
        print("error: --history needs --project", file=sys.stderr)
        return EXIT_USAGE
    rows = sdd_history(kb, args.project) if args.history else sdd_status(kb, args.project)
    if args.json:
        print_json(rows)
        return EXIT_OK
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
        for fail in r.get("failures") or []:
            print(f"{'':<20} - {fail}")
    return EXIT_OK


def cmd_stacks(kb, _args, _cfg):
    rows = list_stacks(kb)
    if not rows:
        print("(no stacks; install with scripts/install_test_framework_kb.sh)")
    for r in rows:
        print(f"{r['language'] + '/' + r['variant']:<22} {r['name']}")
        print(f"{'':<22} unit: {r['unit_framework']}")
        print(f"{'':<22} bdd:  {r['bdd_framework']}")
    return EXIT_OK


def cmd_scaffold(kb, args, _cfg):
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
    return EXIT_OK


def cmd_sql(kb, args, _cfg):
    script = parse_script(args.statement, path="<command line>")
    if len(script.statements) != 1:
        print("sql: give exactly one statement", file=sys.stderr)
        return EXIT_USAGE
    stmt = script.statements[0]
    if stmt.verb != "SELECT" and not args.allow_write:
        print(f"sql: {stmt.verb} changes data; pass --allow-write to run it", file=sys.stderr)
        return EXIT_USAGE
    if stmt.collection not in kb.client.list_collections():
        # Writes to a missing collection would break TissDB's restart.
        print(f"sql: collection '{stmt.collection}' does not exist", file=sys.stderr)
        return EXIT_ERROR
    print_json(kb.client.query(stmt.text))
    return EXIT_OK


HANDLERS = {
    "setup": cmd_setup, "status": cmd_status, "stats": cmd_stats, "briefing": cmd_briefing,
    "add": cmd_add, "find": cmd_find, "get": cmd_get, "update": cmd_update,
    "deprecate": cmd_deprecate, "record-task": cmd_record_task, "tasks": cmd_tasks,
    "project": cmd_project, "projects": cmd_projects, "load-sql": cmd_load_sql,
    "templates": cmd_templates, "odf-text": cmd_odf_text, "import-odf": cmd_import_odf,
    "export-ods": cmd_export_ods, "export-odt": cmd_export_odt, "estimate": cmd_estimate,
    "prioritize": cmd_prioritize, "timer": cmd_timer, "clock-check": cmd_clock_check,
    "time-report": cmd_time_report, "calibration": cmd_calibration, "artifact": cmd_artifact,
    "sdd-init": cmd_sdd_init, "sdd-record": cmd_sdd_record, "sdd-status": cmd_sdd_status,
    "stacks": cmd_stacks, "scaffold": cmd_scaffold, "sql": cmd_sql,
}
