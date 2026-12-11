"""Checks and metrics for a finished simulation (see simulation.py).

Every check compares what the simulation did (its own log) with what reached
the knowledge base, through the Python API, the CLI and the C++ kb_cli.
"""

import os
import statistics
import subprocess

from simulation import REPO, SDD_DIR

from quanta_synapse.knowledge_base import budget, sdd, timers
from quanta_synapse.knowledge_base.sql_script import installed_templates


class Report:
    def __init__(self, name):
        self.name = name
        self.checks = []   # {"phase", "check", "passed", "detail"}
        self.metrics = {}

    def check(self, phase, name, passed, detail=""):
        self.checks.append({"phase": phase, "check": name, "passed": bool(passed), "detail": str(detail)})

    @property
    def passed(self):
        return all(c["passed"] for c in self.checks)

    def as_dict(self):
        return {"scenario": self.name, "passed": self.passed, "checks": self.checks, "metrics": self.metrics}


def mape(pairs):
    pairs = [(e, a) for e, a in pairs if a]
    return round(100 * statistics.mean(abs(e - a) / a for e, a in pairs), 1) if pairs else None


def kb_cli_path():
    build = os.environ.get("QS_KB_CPP_BUILD") or os.path.join(REPO, "cpp", "build")
    path = os.path.join(build, "kb_cli")
    if not os.path.exists(path):
        subprocess.run(["make", "-s", "-C", os.path.join(REPO, "cpp")], check=True, capture_output=True)
        path = os.path.join(REPO, "cpp", "build", "kb_cli")
    return path


def evaluate(sim):
    r = Report(sim.s["name"])
    kb, project = sim.kb, sim.project
    tasks = sim.tasks

    # ------------------------------------------------------------- setup
    for step, ok, detail in sim.setup_log:
        r.check("setup", f"step: {step}", ok, detail)
    wanted = set()
    for t in sim.s.get("templates", []):
        with open(os.path.join(REPO, "knowledge_base", "templates", t), encoding="utf-8") as f:
            wanted |= {line.split(":", 1)[1].strip() for line in f if line.startswith("-- @template:")}
    installed = {t.get("template") for t in installed_templates(kb)}
    r.check("setup", "templates installed", wanted <= installed, sorted(wanted - installed))
    proj = kb.get_project(project) or {}
    r.check("setup", "project registered with repository and test command",
            proj.get("test_cmd") == sim.s["project"]["test_cmd"] and proj.get("repository") == sim.repo, proj)
    expected_files = ["run_tests.py", os.path.join(SDD_DIR, "card_runner.cpp"),
                      os.path.join(SDD_DIR, "facts", "placeholders.facts"), "sdd_restrictions.md"]
    missing = [f for f in expected_files if not os.path.exists(os.path.join(sim.repo, f))]
    r.check("setup", "repository has the scaffolded tests and the SDD suite", not missing, missing)
    runs = sdd.history(kb, project)
    r.check("setup", "SDD baseline recorded through the connector",
            runs and isinstance(runs[0].get("health"), (int, float)), runs[:1])

    # ----------------------------------------------------------- develop
    failing = [t["id"] for t in tasks if not t["tests_ok"]]
    r.check("develop", "project tests pass after every task (test command from the knowledge base)",
            not failing, failing)
    with_pitfall = [t for t in tasks if t["pitfall"]]
    kb_missed = [t["id"] for t in with_pitfall if t["uses_kb"] and t["lesson_available"] and t["hit"]]
    r.check("develop", "agents that read the knowledge base avoid every recorded pitfall", not kb_missed, kb_missed)
    control_avoided = [t["id"] for t in with_pitfall if not t["uses_kb"] and not t["hit"]]
    r.check("develop", "the control agent (no knowledge base) never benefits", not control_avoided, control_avoided)
    first = [t["id"] for t in with_pitfall if not t["lesson_available"] and not t["hit"]]
    r.check("develop", "first encounters of a pitfall are hit and teach a lesson", not first, first)
    expect = sim.s.get("expect", {})
    for pitfall in expect.get("avoided_from_other_projects", []):
        ts = [t for t in with_pitfall if t["pitfall"] == pitfall and t["uses_kb"]]
        recs = sim.lessons_ledger.get(sim.s["pitfalls"][pitfall]["lesson"], [])
        learned = sorted({rec["project"] for rec in recs if rec["scope"] == "global"})
        r.check("develop", f"global lesson '{pitfall}' learned in another project is applied here",
                ts and all(not t["hit"] for t in ts) and [p for p in learned if p != project],
                f"tasks {[t['id'] for t in ts]}, learned in {learned}")
    for pitfall in expect.get("not_visible", []):
        ts = [t for t in with_pitfall if t["pitfall"] == pitfall and t["uses_kb"]]
        lesson = sim.s["pitfalls"][pitfall]["lesson"]
        hidden = [rec for rec in sim.lessons_ledger.get(lesson, []) if rec["scope"] not in ("global", project)]
        r.check("develop", f"another project's project-scoped lesson ('{pitfall}') is not in this briefing",
                ts and hidden and all(t["hit"] for t in ts),
                f"recorded for {[rec['scope'] for rec in hidden]}; hit here: {[t['id'] for t in ts if t['hit']]}")

    # estimates: once an agent has its own history, calibrated estimates beat raw ones
    for name, agent in sim.agents.items():
        own = [t for t in tasks if t["agent"] == name]
        calibrated = [t for t in own if (t["calibration_scope"] or "").startswith(f"agent {name}")]
        r.metrics.setdefault("estimates", {})[name] = {
            "tasks": len(own), "true_speed": agent["speed"],
            "mape_raw": mape((t["raw_estimate"], t["actual"]) for t in own),
            "mape_calibrated_all": mape((t["calibrated_estimate"], t["actual"]) for t in own),
            "mape_calibrated_with_own_history": mape((t["calibrated_estimate"], t["actual"]) for t in calibrated)}
        if len(own) >= budget.MIN_CALIBRATION_SAMPLES:
            ratio, samples, scope = budget.calibration_ratio(kb, project, name)
            r.metrics["estimates"][name]["learned_ratio"] = round(ratio, 3)
            r.check("develop", f"calibration learns {name}'s speed ({agent['speed']}) within 30%",
                    abs(ratio - agent["speed"]) / agent["speed"] <= 0.30, f"learned {ratio:.3f} from {samples} ({scope})")
        r.metrics["estimates"][name]["mape_raw_same_tasks"] = mape((t["raw_estimate"], t["actual"]) for t in calibrated)
    # Pooled over agents: per agent there are only a few tasks after five samples of history.
    pooled = [t for t in tasks if (t["calibration_scope"] or "").startswith(f"agent {t['agent']}")]
    enough_history = any(sum(t["agent"] == a for t in tasks) > budget.MIN_CALIBRATION_SAMPLES for a in sim.agents)
    if pooled:
        raw_err = mape((t["raw_estimate"], t["actual"]) for t in pooled)
        cal_err = mape((t["calibrated_estimate"], t["actual"]) for t in pooled)
        r.metrics["estimates_with_own_history"] = {"tasks": len(pooled), "mape_raw": raw_err, "mape_calibrated": cal_err}
        r.check("develop", "calibrated estimates beat uncalibrated ones once an agent has history",
                cal_err < raw_err, r.metrics["estimates_with_own_history"])
    elif enough_history:  # an agent had the history, so its estimates should have used it
        r.check("develop", "calibrated estimates beat uncalibrated ones once an agent has history", False,
                "no estimate used an agent's own history")

    # SDD: health improves where a task fixed a measured problem
    previous = sim.sdd_runs[0] if sim.sdd_runs else None
    for t in tasks:
        run = t["sdd_run"]
        if not run:
            continue
        key = t["sdd_expect_improves"]
        if key and previous:
            before, after = previous["scores"].get(key), run["scores"].get(key)
            r.check("develop", f"{t['id']} improves {key}", before is not None and after is not None and after > before,
                    f"{before} -> {after}")
        previous = run
    if len(sim.sdd_runs) > 1:
        r.metrics["health"] = {"baseline": sim.sdd_runs[0]["health"], "final": sim.sdd_runs[-1]["health"],
                               "runs": len(sim.sdd_runs)}
        targeted = any(t["sdd_expect_improves"] for t in tasks)
        rises = sim.sdd_runs[-1]["health"] > sim.sdd_runs[0]["health"]
        r.check("develop", "overall SDD health rises over the run" if targeted else "overall SDD health does not fall",
                rises if targeted else sim.sdd_runs[-1]["health"] >= sim.sdd_runs[0]["health"], r.metrics["health"])

    # ------------------------------------------------------------ record
    for t in tasks:
        got = kb.get_task(t["id"])
        ok = got is not None and got["outcome"] == t["outcome"] and got["agent"] == t["agent"] \
            and got["estimate_minutes"] == t["raw_estimate"] and abs(got["actual_minutes"] - t["actual"]) < 0.02 \
            and abs(got["elapsed_minutes"] - (got["actual_minutes"] + got["waiting_minutes"])) < 0.05
        if not ok:
            r.check("record", f"task {t['id']} recorded with outcome, estimate and timer values", False, got)
    r.check("record", "every task recorded with outcome, estimate and consistent timer values",
            all(c["passed"] for c in r.checks if c["check"].startswith("task ")), f"{len(tasks)} tasks")
    lessons = {t["id"]: t for t in tasks if t["hit"]}
    for tid, t in lessons.items():
        lesson = sim.s["pitfalls"][t["pitfall"]]["lesson"]
        entries = [e for e in kb.find_entries(text=lesson, include_global=True, status="active")
                   if e.get("source_task") == tid]
        scope = sim.s["pitfalls"][t["pitfall"]].get("scope", project)
        r.check("record", f"lesson from {tid} stored as a suggestion scoped {scope}",
                entries and entries[0]["kind"] == "suggestion" and entries[0]["scope"] == scope,
                [e["scope"] for e in entries])
    timeline = timers.time_report(kb, project=project)
    gaps = sim.s.get("overhead_minutes", 0) * (len(tasks) - 1)
    expected = sum(t["elapsed"] for t in tasks) / (sum(t["elapsed"] for t in tasks) + gaps)
    r.check("record", "time report coverage matches the simulated overhead",
            abs(timeline["coverage"] - expected) <= 0.01, f"{timeline['coverage']} vs {expected:.3f}")
    r.check("record", "SDD runs recorded in order", len(sdd.history(kb, project)) == len(sim.sdd_runs),
            f"{len(sdd.history(kb, project))} recorded, {len(sim.sdd_runs)} run")
    c = sim.connector_checks
    r.check("record", "connector rejects malformed messages and keeps them queued",
            c["rejected"] == 3 and c["queued_after_reject"] == 3, c)
    r.check("record", "a corrected message is stored", c["corrected_recorded"], c)
    stored = len(sim.bridge.recorded)
    r.check("record", "the bridge stored every task, SDD run and the corrected message",
            stored == len(tasks) + len(sim.sdd_runs) + 1, f"{stored} stored")
    out = subprocess.run([kb_cli_path(), "tasks", "--project", project, "--limit", "500"], capture_output=True,
                         text=True, env=dict(os.environ, QS_KB_PORT=str(sim.port), QS_KB_DB=sim.database))
    missing = [t["id"] for t in tasks if t["id"] not in out.stdout]
    r.check("record", "C++ kb_cli reads every recorded task", out.returncode == 0 and not missing, missing)

    # ----------------------------------------------------------- metrics
    def rework(uses_kb):
        return round(sum(t["rework"] for t in tasks if t["uses_kb"] == uses_kb), 1)
    r.metrics.update({
        "tasks": len(tasks),
        "pitfall_tasks": len(with_pitfall),
        "pitfalls_hit": sum(t["hit"] for t in with_pitfall),
        "pitfalls_avoided_by_kb": sum(1 for t in with_pitfall if not t["hit"]),
        "rework_minutes_kb_agents": rework(True),
        "rework_minutes_control": rework(False),
        "time_coverage": timeline["coverage"],
        "duplicate_lessons": {title: n for title, n in _lesson_counts(kb).items() if n > 1},
        "bridge_rejected": len(sim.bridge.rejected),
    })
    r.persisted = {"project": project, "tasks": [t["id"] for t in tasks], "sdd_runs": len(sim.sdd_runs),
                   "lesson_tasks": sorted(lessons)}
    return r


def _lesson_counts(kb):
    counts = {}
    for e in kb.find_entries(kind="suggestion", include_global=True):
        if e.get("source_task"):
            counts[e["title"]] = counts.get(e["title"], 0) + 1
    return counts


def verify_persisted(kb, persisted):
    """After a TissDB restart: everything the simulation recorded is still there."""
    r = Report(f"{persisted['project']} after restart")
    missing = [tid for tid in persisted["tasks"] if kb.get_task(tid) is None]
    r.check("persist", "every task survives a restart", not missing, missing)
    r.check("persist", "SDD history survives a restart",
            len(sdd.history(kb, persisted["project"])) == persisted["sdd_runs"])
    lost = [tid for tid in persisted["lesson_tasks"]
            if not [e for e in kb.find_entries(include_global=True) if e.get("source_task") == tid]]
    r.check("persist", "every recorded lesson survives a restart", not lost, lost)
    return r
