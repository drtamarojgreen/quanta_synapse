"""Integration tests of the command line (python3 -m quanta_synapse.knowledge_base).

Each command runs in-process through main() against the throwaway TissDB of
scripts/test_knowledge_base.sh (QS_KB_TEST_PORT), in its own database, and
the test checks the exit status and output. Skipped without a server.
"""

import io
import json
import os
import sys
import tempfile
from contextlib import redirect_stderr, redirect_stdout

from quanta_synapse.knowledge_base.__main__ import main
from tests.test_knowledge_base import SimpleUnitTester, _errors_as_failures
from tests.test_timers_and_sdd import _ReferenceServer

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
TEMPLATES = os.path.join(REPO, "knowledge_base", "templates")
DB = "kb_cli_test"


def cli(*args, stdin=None):
    """Runs the CLI; returns (exit status, stdout, stderr)."""
    out, err = io.StringIO(), io.StringIO()
    saved_stdin = sys.stdin
    if stdin is not None:
        sys.stdin = io.StringIO(stdin)
    try:
        with redirect_stdout(out), redirect_stderr(err):
            status = main(["--port", os.environ["QS_KB_TEST_PORT"], "--db", DB, *args])
    finally:
        sys.stdin = saved_stdin
    return status, out.getvalue(), err.getvalue()


def ok(*args, **kw):
    status, out, err = cli(*args, **kw)
    assert status == 0, (args, status, out[-500:], err[-500:])
    return out


def fails(expected, *args, **kw):
    status, out, err = cli(*args, **kw)
    assert status == expected, (args, status, out[-300:], err[-300:])
    return out + err


def test_cli_entries_tasks_and_projects():
    ok("setup", "--no-default-seed")
    assert "schema v" in ok("status")
    assert ok("find") == "(no entries)\n" and ok("tasks") == "(no tasks)\n"
    eid = ok("add", "rule", "CLI rule", "--body-file", "-", "--tag", "cli", "--id", "cli-rule",
             stdin="body from stdin").strip()
    assert eid == "cli-rule"
    assert "CLI rule" in ok("find", "--tag", "cli") and "tags: cli" in ok("find", "--tag", "cli")
    assert json.loads(ok("find", "--json"))[0]["body"] == "body from stdin"
    assert json.loads(ok("update", "cli-rule", "--body", "new body", "--priority", "7"))["version"] == 2
    assert json.loads(ok("deprecate", "cli-rule", "--reason", "replaced"))["status"] == "deprecated"
    assert "[deprecated]" in ok("find", "--status", "any")
    assert "# Knowledge base briefing: cli_proj" in ok("briefing", "cli_proj")
    assert "guidance" in json.loads(ok("briefing", "cli_proj", "--json"))
    assert json.loads(ok("stats"))
    ok("project", "cli_proj", "--repository", "https://example.org/cli", "--description", "CLI test project")
    assert "CLI test project" in ok("projects")
    with tempfile.TemporaryDirectory() as d:
        task_file = os.path.join(d, "task.json")
        with open(task_file, "w") as f:
            json.dump({"project": "cli_proj", "title": "From JSON", "summary": "s"}, f)
        task_id = ok("record-task", "--json-file", task_file, "--size", "S", "--estimate-minutes", "30",
                     "--actual-minutes", "20", "--outcome", "success").strip()
    assert "missing project, title" in fails(2, "record-task", "--summary", "only a summary")
    assert "From JSON" in ok("tasks", "--project", "cli_proj") and task_id in ok("tasks", "--json")
    assert json.loads(ok("get", task_id))["estimate_minutes"] == 30
    assert "No entry, task or project" in fails(1, "get", "no-such-id")


def test_cli_templates_sql_and_artifacts():
    assert ok("templates") == "(no templates loaded)\n"
    assert "(no artifacts" in ok("artifact")
    testing = os.path.join(TEMPLATES, "testing", "testing_kb.tissql")
    dry = ok("load-sql", testing, "--dry-run")                         # statement log, then the result
    assert "[dry-run]" in dry and json.loads(dry[dry.index("\n{") + 1:])["inserted"] == 0
    ok("load-sql", testing)
    assert "testing" in ok("templates") and "collections:" in ok("templates")
    assert "sdd-card-runner-source" in ok("artifact", "--method", "sdd")
    assert "@Card" in ok("artifact", "sdd-card")
    assert "no artifact named" in fails(1, "artifact", "nope")
    with tempfile.TemporaryDirectory() as d:
        target = os.path.join(d, "sub", "detect_facts.sh")
        assert "Wrote" in ok("artifact", "sdd-detect-facts", "--output", target)
        assert os.access(target, os.X_OK)
        assert "exists" in fails(1, "artifact", "sdd-detect-facts", "--output", target)
        ok("artifact", "sdd-detect-facts", "--output", target, "--force")
        assert "Would write sdd_restrictions.md" in ok("sdd-init", d, "--dry-run")
    rows = json.loads(ok("sql", "SELECT method FROM kb_test_methods WHERE method = 'sdd'"))
    assert [r["method"] for r in rows] == ["sdd"]
    assert "exactly one statement" in fails(2, "sql", "SELECT * FROM kb_entries; SELECT * FROM kb_tasks")
    assert "--allow-write" in fails(2, "sql", "DELETE FROM kb_entries WHERE kind = 'rule'")
    assert "does not exist" in fails(1, "sql", "SELECT * FROM kb_nothing_here")


def test_cli_test_framework_stacks_and_scaffold():
    assert "(no stacks" in ok("stacks")
    for name in ("base", "python"):
        ok("load-sql", os.path.join(TEMPLATES, "test_frameworks", f"test_framework_{name}.tissql"))
    assert "python/stdlib" in ok("stacks")
    with tempfile.TemporaryDirectory() as d:
        out = ok("scaffold", "python", d, "--variant", "stdlib", "--project", "demo", "--dry-run")
        assert "Would write" in out and "test:" in out and "Steps (kb_tf_steps):" in out


def test_cli_budget_and_calibration():
    assert "No recorded tasks" in ok("calibration", "--project", "nobody")
    ok("load-sql", os.path.join(TEMPLATES, "task_budgeting", "task_budgeting.tissql"))
    assert "class M" in ok("estimate", "--size", "M", "--no-calibration")
    assert json.loads(ok("estimate", "--three-point", "30m", "1h", "3h", "--json"))["expected"] > 0
    assert "warning:" in ok("estimate", "--minutes", "3d", "--no-calibration")
    assert "unknown factor" in fails(1, "estimate", "--size", "M", "--factor", "vibes").lower()
    for i in range(5):
        ok("record-task", "--project", "cal_proj", "--title", f"t{i}", "--summary", "s", "--size", "M",
           "--estimate-minutes", "100", "--actual-minutes", str(120 + i))
    assert "size M" in ok("calibration", "--project", "cal_proj")
    with tempfile.TemporaryDirectory() as d:
        tasks = os.path.join(d, "tasks.json")
        with open(tasks, "w") as f:
            json.dump([{"id": "a", "title": "A", "value": 8, "urgency": 5, "size": "S"},
                       {"id": "b", "title": "B", "value": 2, "urgency": 1, "estimate_minutes": 600,
                        "depends_on": "a"}], f)
        out = ok("prioritize", tasks, "--budget", "2h")
        assert "DEFERRED" in out and "Scheduled" in out
        assert [t["id"] for t in json.loads(ok("prioritize", tasks, "--json"))] == ["a", "b"]


def test_cli_timers_and_time_report():
    assert "(no timers)" in ok("timer", "status")
    assert "an id is required" in fails(2, "timer", "start")
    assert "running" in ok("timer", "start", "cli-t", "--project", "cli_proj", "--title", "CLI timer")
    assert "waiting" in ok("timer", "wait", "cli-t") and "running" in ok("timer", "resume", "cli-t")
    assert "give the command" in fails(2, "timer", "exec", "cli-t")
    fails(3, "timer", "exec", "cli-t", "--", sys.executable, "-c", "raise SystemExit(3)")  # the command's status
    assert "cli-t" in ok("timer", "status") and "cli-t" in ok("timer", "status", "cli-t")
    assert "stopped" in ok("timer", "stop", "cli-t") and "cli-t" in ok("timer", "status", "--all")
    task = ok("record-task", "--project", "time_proj", "--title", "Timed", "--summary", "s", "--timer", "cli-t")
    assert json.loads(ok("get", task.strip()))["elapsed_minutes"] > 0
    assert "plan-level overhead" in ok("time-report", "--project", "time_proj")
    assert json.loads(ok("time-report", "--project", "time_proj", "--json"))["tasks"] == 1
    assert "No recorded tasks" in fails(1, "time-report", "--project", "nobody")
    with _ReferenceServer() as ref:
        assert "local clock offset" in ok("clock-check", "--reference", ref.url)
        ok("timer", "start", "clock-t", "--check-clock", "--reference", ref.url)
        assert "agreed" in ok("timer", "stop", "clock-t", "--check-clock")


def test_cli_documents_and_sdd_runs():
    with tempfile.TemporaryDirectory() as d:
        ods, odt = os.path.join(d, "entries.ods"), os.path.join(d, "brief.odt")
        ok("add", "guideline", "Exported guideline", "--body", "b", "--scope", "cli_proj")
        assert "Wrote" in ok("export-ods", ods, "--project", "cli_proj")
        assert "unchanged" in ok("import-odf", ods, "--dry-run")
        assert "Wrote the briefing" in ok("export-odt", "cli_proj", odt)
        assert "Exported guideline" in ok("odf-text", odt)
        assert json.loads(ok("odf-text", odt, "--json"))
        from quanta_synapse.knowledge_base.odf import write_text_document
        write_text_document(os.path.join(d, "plain.odt"), [{"type": "paragraph", "text": "Just a paragraph."}])
        assert "No guidance found" in ok("import-odf", os.path.join(d, "plain.odt"))
        results = os.path.join(d, "results.json")
        with open(results, "w") as f:
            json.dump({"passed": 1, "failed": 1, "skipped": 0, "health": 80.0,
                       "scores": {"placeholder_score": 80.0},
                       "cards": [{"name": "a", "status": "passed"},
                                 {"name": "b", "status": "failed", "detail": "x"}]}, f)
        ok("sdd-record", "--project", "cli_proj", "--results", results)
    out = ok("sdd-status")
    assert "health  80.0" in out and "placeholder_score" in out and "- b: x" in out
    assert "cli_proj" in ok("sdd-status", "--project", "cli_proj", "--history")
    assert json.loads(ok("sdd-status", "--json"))[0]["project"] == "cli_proj"
    assert "--history needs --project" in fails(2, "sdd-status", "--history")


def test_cli_timer_options_are_not_swallowed():
    """Regression: a REMAINDER positional for `timer exec` swallowed --project, --title,
    --check-clock and --all of every timer action. Runs without a server."""
    from quanta_synapse.knowledge_base import __main__ as cli_module
    seen = []
    original = cli_module.run
    cli_module.run = lambda args: seen.append(args) or 0
    try:
        main(["timer", "start", "x", "--project", "p", "--title", "T", "--check-clock"])
        main(["timer", "status", "--all"])
        main(["timer", "exec", "x", "--", "ls", "-l", "--all"])
    finally:
        cli_module.run = original
    start, status, exec_ = seen
    assert (start.project, start.title, start.check_clock, start.exec_command) == ("p", "T", True, [])
    assert status.all is True and status.id is None
    assert exec_.exec_command == ["ls", "-l", "--all"] and exec_.all is False


def run_cli_tests():
    tester = SimpleUnitTester()
    print("Running CLI Tests...")
    tester.run_test(_errors_as_failures(test_cli_timer_options_are_not_swallowed))
    if not os.environ.get("QS_KB_TEST_PORT"):
        print("  (integration CLI tests skipped: need QS_KB_TEST_PORT; run scripts/test_knowledge_base.sh)")
        summary, passed = tester.get_summary()
        print(summary)
        return passed
    for t in [test_cli_entries_tasks_and_projects, test_cli_templates_sql_and_artifacts,
              test_cli_test_framework_stacks_and_scaffold, test_cli_budget_and_calibration,
              test_cli_timers_and_time_report, test_cli_documents_and_sdd_runs]:
        tester.run_test(_errors_as_failures(t))
    summary, passed = tester.get_summary()
    print(summary)
    return passed


if __name__ == "__main__":
    sys.exit(0 if run_cli_tests() else 1)
