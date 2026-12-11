"""Simulated development on a repository, driven through the knowledge base.

A scenario (scenarios/*.json) describes a project, the agents working on it
and a backlog. The simulation runs three phases against a real TissDB:

1. setup      the agent-facing CLI sets up the knowledge base (schema, seed,
              templates), registers the project, scaffolds the test framework
              and the SDD suite into a generated repository, records the SDD
              baseline, and attaches the connector bridge.
2. develop    simulated agents work the backlog in the order `prioritize`
              gives. Each one reads its briefing (if it uses the knowledge
              base), estimates with `estimate`, times the task on a simulated
              clock, makes the real edit, runs the project's test command from
              its knowledge base record, runs the SDD suite when asked, and
              publishes the outcome on the connector.
3. record     the bridge stores tasks, lessons and SDD runs; the evaluator
              (evaluate.py) checks what reached the knowledge base.

Agents differ in speed (actual / uncalibrated estimate) and in whether they
read the knowledge base. A task can carry a pitfall: an agent whose briefing
holds the pitfall's lesson avoids it; otherwise the task takes `penalty`
times longer and the agent records the lesson. Durations are drawn from a
seeded random generator, so runs are repeatable. Real time is only spent on
the real work (edits, tests, SDD runs); task times come from the simulated
clock.
"""

import contextlib
import io
import json
import math
import os
import random
import subprocess
import sys
from datetime import datetime, timedelta, timezone

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(REPO, "python"))

from quanta_synapse import QuantaSynapse  # noqa: E402
from quanta_synapse.knowledge_base import budget, timers  # noqa: E402
from quanta_synapse.knowledge_base.bridge import TOPIC_SDD, TOPIC_TASK, KnowledgeBaseBridge  # noqa: E402
from quanta_synapse.knowledge_base.knowledge_base import KBConfig, KnowledgeBase  # noqa: E402

TEMPLATES = os.path.join(REPO, "knowledge_base", "templates")
SDD_DIR = os.path.join("tests", "sorrel", "sdd")


class SimulationError(Exception):
    pass


class SimClock:
    def __init__(self, start):
        self.t = datetime.fromisoformat(start.replace("Z", "+00:00")).astimezone(timezone.utc)

    def now(self):
        return self.t.strftime("%Y-%m-%dT%H:%M:%SZ")

    def advance(self, minutes):
        self.t += timedelta(minutes=minutes)
        return self.now()


def load_scenario(path):
    with open(path, encoding="utf-8") as f:
        scenario = json.load(f)
    for key in ("name", "seed", "project", "agents", "backlog"):
        if key not in scenario:
            raise SimulationError(f"{path}: scenario has no '{key}'")
    agents = {a["name"] for a in scenario["agents"]}
    for task in scenario["backlog"]:
        if task["agent"] not in agents:
            raise SimulationError(f"task {task['id']}: unknown agent {task['agent']}")
        if task.get("pitfall") and task["pitfall"] not in scenario.get("pitfalls", {}):
            raise SimulationError(f"task {task['id']}: unknown pitfall {task['pitfall']}")
    return scenario


class Simulation:
    def __init__(self, scenario, workdir, port, database, log=print, ledger=None):
        self.s = scenario
        self.project = scenario["project"]["name"]
        self.repo = os.path.join(workdir, self.project)
        self.port, self.database = port, database
        self.log = log
        self.rng = random.Random(scenario["seed"])
        self.clock = SimClock(scenario.get("start", "2026-12-14T09:00:00Z"))
        cfg = KBConfig.from_env()
        cfg.port, cfg.database = port, database
        self.kb = KnowledgeBase(cfg)
        self.agents = {a["name"]: a for a in scenario["agents"]}
        self.connector_output = io.StringIO()  # the connector prints every delivery
        self.synapse = None
        self.bridge = None
        self.setup_log = []      # (step, ok, detail)
        self.sdd_runs = []       # {"after", "health", "scores"}
        self.tasks = []          # one dict per simulated task
        # Ground truth shared by the scenarios of one run: lesson text -> where it was recorded.
        self.lessons_ledger = {} if ledger is None else ledger
        self.connector_checks = {}

    # ---------------------------------------------------------------- helpers
    def cli(self, *args, check=True):
        env = dict(os.environ, QS_KB_PORT=str(self.port), QS_KB_DB=self.database,
                   PYTHONPATH=os.path.join(REPO, "python"))
        p = subprocess.run([sys.executable, "-m", "quanta_synapse.knowledge_base", *args],
                           capture_output=True, text=True, env=env)
        if check and p.returncode != 0:
            raise SimulationError(f"kb {' '.join(args)} failed ({p.returncode}): {p.stderr.strip()[-400:]}")
        return p

    def step(self, name, fn):
        try:
            detail = fn()
            self.setup_log.append((name, True, detail or ""))
        except (SimulationError, OSError, ValueError, subprocess.SubprocessError) as e:
            self.setup_log.append((name, False, str(e)))
            raise

    def publish(self, topic, message):
        with contextlib.redirect_stdout(self.connector_output):
            self.synapse.publish(topic, message)

    def run_tests(self):
        """The project's test command, read from its knowledge base record."""
        cmd = self.kb.get_project(self.project)["test_cmd"]
        p = subprocess.run(cmd, shell=True, cwd=self.repo, capture_output=True, text=True)
        return p.returncode == 0, (p.stdout + p.stderr)[-600:]

    def run_sdd(self, after):
        sdd = os.path.join(self.repo, SDD_DIR)
        results = os.path.join(sdd, "results.json")
        if os.path.exists(results):
            os.remove(results)
        target = "baseline" if after == "setup" else "run"
        subprocess.run(["make", "-s", "-C", sdd, target], capture_output=True, text=True)
        if not os.path.exists(results):
            raise SimulationError(f"SDD run after {after} wrote no results.json")
        with open(results, encoding="utf-8") as f:
            data = json.load(f)
        self.publish(TOPIC_SDD, {"project": self.project, "results_path": results, "repo": self.repo})
        run = {"after": after, "health": data.get("health"), "scores": data.get("scores", {}),
               "failed_cards": data.get("failed", 0)}
        self.sdd_runs.append(run)
        return run

    # ------------------------------------------------------------------ setup
    def setup(self):
        p = self.s["project"]
        self.step("knowledge base schema and seed", lambda: self.cli("setup").stdout[-80:].strip())
        for template in self.s.get("templates", []):
            self.step(f"template {os.path.basename(template)}",
                      lambda t=template: self.cli("load-sql", os.path.join(TEMPLATES, t), "--force").stdout[:60])
        self.step("register project", lambda: self.cli(
            "project", self.project, "--repository", self.repo, "--description", p["description"],
            "--language", p["language"], "--test-cmd", p["test_cmd"]).stdout.strip())

        def scaffold():
            os.makedirs(self.repo, exist_ok=True)
            out = self.cli("scaffold", p["language"], self.repo, "--variant", p["variant"],
                           "--project", self.project).stdout
            for rel, content in self.s.get("repo_files", {}).items():
                path = os.path.join(self.repo, rel)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8") as f:
                    f.write(content)
            subprocess.run(["git", "init", "-q"], cwd=self.repo, check=True)
            subprocess.run(["git", "-c", "user.email=sim@example.invalid", "-c", "user.name=sim", "add", "-A"],
                           cwd=self.repo, check=True)
            subprocess.run(["git", "-c", "user.email=sim@example.invalid", "-c", "user.name=sim", "commit", "-qm",
                            "initial"], cwd=self.repo, check=True)
            return out.splitlines()[0]
        self.step("scaffold test framework and repository", scaffold)

        def tests_pass():
            ok, out = self.run_tests()
            if not ok:
                raise SimulationError(f"tests fail before any change: {out}")
            return "project test command passes"
        self.step("project tests pass", tests_pass)
        self.step("install SDD suite", lambda: self.cli("sdd-init", self.repo).stdout.splitlines()[0])

        def connector():
            with contextlib.redirect_stdout(self.connector_output):
                self.synapse = QuantaSynapse()
                self.synapse.connect()
                self.bridge = KnowledgeBaseBridge(self.kb, self.synapse).attach()
            return "bridge subscribed to kb.task.completed, kb.sdd.run, kb.entry.proposed"
        self.step("connector and bridge", connector)
        self.step("SDD baseline", lambda: f"health {self.run_sdd('setup')['health']}")

    # ---------------------------------------------------------------- develop
    def plan(self):
        """Backlog order from `prioritize`, with sizes from the knowledge base."""
        rows = [{"id": t["id"], "title": t["title"], "value": t.get("value", 5), "urgency": t.get("urgency", 5),
                 "size": t["size"], "depends_on": ",".join(t.get("depends_on", []))} for t in self.s["backlog"]]
        order = budget.prioritize(rows, sizes=budget.load_sizes(self.kb))
        by_id = {t["id"]: t for t in self.s["backlog"]}
        return [by_id[r["id"]] for r in order]

    def visible_lessons(self, agent):
        if not self.agents[agent].get("uses_kb", True):
            return set(), 0
        brief = self.kb.briefing(self.project)
        titles = {e["title"] for entries in brief["guidance"].values() for e in entries}
        return titles, len(titles)

    def apply_edits(self, task):
        changed = []
        for edit in task.get("edits", []):
            path = os.path.join(self.repo, edit["file"])
            text = open(path, encoding="utf-8").read() if os.path.exists(path) else ""
            if "old" in edit:
                if edit["old"] not in text:
                    raise SimulationError(f"task {task['id']}: text to replace not found in {edit['file']}")
                text = text.replace(edit["old"], edit["new"], 1)
            else:
                text += edit["append"]
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            changed.append(edit["file"])
        return changed

    def develop(self):
        pitfalls = self.s.get("pitfalls", {})
        for task in self.plan():
            agent = self.agents[task["agent"]]
            task_id = f"{self.project}-{task['id']}"
            known, briefing_size = self.visible_lessons(task["agent"])
            raw = budget.estimate(self.kb, size=task["size"], factors=task.get("factors", ()), calibrate=False)
            cal = budget.estimate(self.kb, size=task["size"], factors=task.get("factors", ()),
                                  project=self.project, agent=task["agent"])
            pit = pitfalls.get(task.get("pitfall", ""))
            hit = bool(pit) and pit["lesson"] not in known
            available = bool(pit) and any(rec["scope"] in ("global", self.project)
                                          for rec in self.lessons_ledger.get(pit["lesson"], []))
            noise = math.exp(self.rng.gauss(0, agent.get("noise", 0.15)))
            base = raw["expected"] * agent["speed"] * noise
            active = round(base * (pit["penalty"] if hit else 1.0), 2)
            wait = float(task.get("wait", 0))

            self.clock.advance(self.s.get("overhead_minutes", 0))  # reading, planning between tasks
            start = self.clock.now()
            timers.timer_start(self.kb, task_id, project=self.project, title=task["title"], now=start)
            self.clock.advance(active / 2)
            if wait:
                timers.timer_switch(self.kb, task_id, "waiting", now=self.clock.now())
                self.clock.advance(wait)
                timers.timer_switch(self.kb, task_id, "active", now=self.clock.now())
            self.clock.advance(active / 2)
            files = self.apply_edits(task)
            tests_ok, test_output = self.run_tests()
            summary = timers.timer_summary(timers.timer_stop(self.kb, task_id, now=self.clock.now()))

            lessons = [pit["lesson"]] if hit else []
            outcome = "success" if tests_ok else "failed"
            message = {
                "project": self.project, "task_id": task_id, "title": task["title"],
                "summary": task.get("summary", task["title"]), "agent": task["agent"], "outcome": outcome,
                "size": task["size"], "estimate_minutes": raw["expected"],
                "actual_minutes": summary["active_minutes"], "elapsed_minutes": summary["elapsed_minutes"],
                "waiting_minutes": summary["waiting_minutes"], "started_at": summary["started_at"],
                "completed_at": summary["ended_at"], "files_changed": files, "tags": task.get("tags", []),
                "lessons": lessons, "promote_lessons": bool(lessons),
                "details": f"rework from pitfall {task['pitfall']}" if hit else ""}
            if lessons:
                message["lessons_scope"] = pit.get("scope", self.project)
            self.publish(TOPIC_TASK, message)
            if hit:
                self.lessons_ledger.setdefault(pit["lesson"], []).append(
                    {"scope": pit.get("scope", self.project), "project": self.project, "task": task_id,
                     "agent": task["agent"]})
            sdd_run = self.run_sdd(task_id) if task.get("sdd") else None
            self.tasks.append({
                "id": task_id, "agent": task["agent"], "uses_kb": agent.get("uses_kb", True),
                "size": task["size"], "raw_estimate": raw["expected"], "calibrated_estimate": cal["expected"],
                "calibration_samples": (cal.get("calibration") or {}).get("samples", 0),
                "calibration_scope": (cal.get("calibration") or {}).get("scope"),
                "actual": summary["active_minutes"], "elapsed": summary["elapsed_minutes"],
                "waiting": summary["waiting_minutes"], "pitfall": task.get("pitfall"), "hit": hit,
                "lesson_available": available,
                "rework": round(active - base, 2) if hit else 0.0, "briefing_entries": briefing_size,
                "outcome": outcome, "tests_ok": tests_ok, "test_output": "" if tests_ok else test_output,
                "sdd_expect_improves": task.get("sdd_expect_improves"), "sdd_run": sdd_run})
            self.log(f"  {task_id:<22} {task['agent']:<6} raw {raw['expected']:>4}m  cal {cal['expected']:>5}m  "
                     f"actual {summary['active_minutes']:>6}m  {'PITFALL ' if hit else ''}{outcome}")

    # --------------------------------------------------------------- connector
    def connector_robustness(self):
        """A malformed message is rejected and stays queued; a corrected one is stored."""
        before = len(self.bridge.rejected)
        self.publish(TOPIC_TASK, {"project": self.project, "title": "No summary"})
        self.publish(TOPIC_TASK, {"project": self.project, "title": "Bad", "summary": "s", "outcome": "maybe"})
        self.publish(TOPIC_TASK, {"project": self.project, "title": "Unknown field", "summary": "s", "mood": "x"})
        rejected = len(self.bridge.rejected) - before
        queued = self.bridge.pending(TOPIC_TASK)
        self.publish(TOPIC_TASK, {"project": self.project, "title": "Corrected", "summary": "resent",
                                  "task_id": f"{self.project}-corrected", "agent": "bridge-check"})
        self.connector_checks = {"rejected": rejected, "queued_after_reject": queued,
                                 "corrected_recorded": self.kb.get_task(f"{self.project}-corrected") is not None}

    def close(self):
        """Releases the connector inside the captured output (it prints on destruction)."""
        with contextlib.redirect_stdout(self.connector_output):
            if self.bridge:
                self.bridge.synapse = None
            self.synapse = None
            import gc
            gc.collect()

    def run(self):
        self.log(f"[{self.s['name']}] setup")
        self.setup()
        self.log(f"[{self.s['name']}] develop ({len(self.s['backlog'])} tasks)")
        self.develop()
        self.connector_robustness()
        with contextlib.redirect_stdout(self.connector_output):
            self.synapse.disconnect()
        return self
