#!/usr/bin/env python3
"""End-to-end simulations of the knowledge base workflow (driven by run.sh).

    run_e2e.py simulate --port P --db D --workdir DIR --reports DIR scenarios/a.json scenarios/b.json
    run_e2e.py verify   --port P --db D --reports DIR      # after a TissDB restart
    run_e2e.py selftest --port P --workdir DIR --reports DIR scenarios/a.json

`selftest` proves the checks can fail: it breaks one part of the system at a
time (mutations below), runs the scenario against a fresh database and
requires the checks that guard that part to fail.

Scenarios run in order against one database and share what agents learned,
so later scenarios can test lessons that cross projects. Each scenario writes
reports/<name>.json (checks and metrics); `simulate` also writes
reports/persisted.json for `verify`. Exit status 1 if any check fails.
"""

import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from evaluate import Report, evaluate, verify_persisted  # noqa: E402
from simulation import Simulation, SimulationError, load_scenario  # noqa: E402

from quanta_synapse.knowledge_base.knowledge_base import KBConfig, KnowledgeBase  # noqa: E402


def print_report(report):
    print(f"\n=== {report.name}: {'PASSED' if report.passed else 'FAILED'} ===")
    phase = None
    for c in report.checks:
        if c["phase"] != phase:
            phase = c["phase"]
            print(f"  [{phase}]")
        print(f"    {'PASS' if c['passed'] else 'FAIL'} {c['check']}" +
              ("" if c["passed"] else f"\n         {c['detail'][:300]}"))
    if report.metrics:
        print("  [metrics]")
        for key, value in report.metrics.items():
            print(f"    {key}: {json.dumps(value)}")


def _drop_lessons(original):
    def record(self, message):
        return original(self, {k: v for k, v in message.items()
                               if k not in ("lessons", "promote_lessons", "lessons_scope")})
    return record


# mutation -> (how to break the system, substrings of checks that must then fail)
MUTATIONS = {
    "bridge-drops-lessons": (
        lambda m: setattr(m["bridge"].KnowledgeBaseBridge, "_record_task",
                          _drop_lessons(m["bridge"].KnowledgeBaseBridge._record_task)),
        ["avoid every recorded pitfall", "stored as a suggestion"]),
    "calibration-ignored": (
        lambda m: setattr(m["budget"], "calibration_ratio", lambda kb, project=None, agent=None: (1.0, 0, None)),
        ["calibration learns", "calibrated estimates beat"]),
    "bridge-drops-sdd-runs": (
        lambda m: setattr(m["bridge"].KnowledgeBaseBridge, "_record_sdd", lambda self, message: "dropped"),
        ["SDD baseline recorded", "SDD runs recorded"]),
}


def selftest(args):
    from quanta_synapse.knowledge_base import bridge, budget
    modules = {"bridge": bridge, "budget": budget}
    ok = True
    for name, (mutate, must_fail) in MUTATIONS.items():
        saved = {"_record_task": bridge.KnowledgeBaseBridge._record_task,
                 "_record_sdd": bridge.KnowledgeBaseBridge._record_sdd,
                 "calibration_ratio": budget.calibration_ratio}
        mutate(modules)
        try:
            scenario = load_scenario(args.scenarios[0])
            workdir = os.path.join(args.workdir, name)
            sim = Simulation(scenario, workdir, args.port, f"kb_e2e_{name.replace('-', '_')}", log=lambda *_: None)
            sim.run()
            report = evaluate(sim)
            sim.close()
        finally:
            bridge.KnowledgeBaseBridge._record_task = saved["_record_task"]
            bridge.KnowledgeBaseBridge._record_sdd = saved["_record_sdd"]
            budget.calibration_ratio = saved["calibration_ratio"]
        failed = [c["check"] for c in report.checks if not c["passed"]]
        caught = all(any(s in f for f in failed) for s in must_fail)
        ok = ok and caught
        print(f"{'PASS' if caught else 'FAIL'} mutation {name}: {len(failed)} checks failed"
              + ("" if caught else f"; expected failures containing {must_fail}, got {failed}"))
    return 0 if ok else 1


def simulate(args):
    os.makedirs(args.reports, exist_ok=True)
    ledger, persisted, ok = {}, [], True
    for path in args.scenarios:
        scenario = load_scenario(path)
        sim = Simulation(scenario, args.workdir, args.port, args.db, ledger=ledger)
        try:
            sim.run()
            report = evaluate(sim)
            persisted.append(report.persisted)
        except SimulationError as e:
            report = Report(scenario["name"])
            report.check("simulation", "scenario ran to completion", False, e)
        report.metrics["tasks_log"] = [{k: t[k] for k in ("id", "agent", "raw_estimate", "calibrated_estimate",
                                                          "actual", "pitfall", "hit", "outcome")}
                                       for t in sim.tasks]
        sim.close()
        with open(os.path.join(args.reports, f"{scenario['name']}.json"), "w", encoding="utf-8") as f:
            json.dump(report.as_dict(), f, indent=1)
        shown = {k: v for k, v in report.metrics.items() if k != "tasks_log"}
        report.metrics, full = shown, report.metrics
        print_report(report)
        report.metrics = full
        ok = ok and report.passed
    with open(os.path.join(args.reports, "persisted.json"), "w", encoding="utf-8") as f:
        json.dump(persisted, f, indent=1)
    return 0 if ok else 1


def verify(args):
    cfg = KBConfig.from_env()
    cfg.port, cfg.database = args.port, args.db
    kb = KnowledgeBase(cfg)
    path = os.path.join(args.reports, "persisted.json")
    if not os.path.exists(path):
        print(f"error: {path} not found: run simulate first", file=sys.stderr)
        return 1
    with open(path, encoding="utf-8") as f:
        persisted = json.load(f)
    ok = True
    for p in persisted:
        report = verify_persisted(kb, p)
        print_report(report)
        ok = ok and report.passed
    return 0 if ok and persisted else 1


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("command", choices=["simulate", "verify", "selftest"])
    p.add_argument("scenarios", nargs="*")
    p.add_argument("--port", type=int, required=True)
    p.add_argument("--db", default="kb_e2e")
    p.add_argument("--workdir")
    p.add_argument("--reports", required=True)
    args = p.parse_intermixed_args(argv)
    if args.command in ("simulate", "selftest"):
        if not args.scenarios or not args.workdir:
            p.error(f"{args.command} needs --workdir and scenario files")
        return simulate(args) if args.command == "simulate" else selftest(args)
    return verify(args)


if __name__ == "__main__":
    sys.exit(main())
