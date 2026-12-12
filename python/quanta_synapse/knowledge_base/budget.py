"""Estimate how long tasks take and prioritise them by value per unit of time.

Size classes (kb_budget_sizes) and adjustment factors (kb_budget_factors) come
from the task_budgeting template, so they can be tuned by editing the template.
Estimates are calibrated with recorded tasks that have both an estimate and an
actual duration (record-task --estimate-minutes / --actual-minutes, or
--started-at plus the completion time).

Times are focused working minutes. A working day is 8 hours.
"""

import csv
import json
import os
import re
import statistics
from datetime import datetime

from . import schema

SIZES = "kb_budget_sizes"
FACTORS = "kb_budget_factors"
MIN_CALIBRATION_SAMPLES = 5
# Wide on purpose: agents can be far faster than the human-paced size classes.
CALIBRATION_CLAMP = (0.01, 10.0)
SPLIT_WARNING_FACTOR = 2.5
WORKDAY_MINUTES = 480
MINUTES_PER_HOUR = 60
P80_QUANTILE = 0.8
PERT_LIKELY_WEIGHT = 4
PERT_DIVISOR = 6
POINT_LOW_FACTOR = 0.75
POINT_HIGH_FACTOR = 1.5
DEFAULT_TASK_VALUE = 5
MIN_SCORE_HOURS = 0.25


class BudgetError(Exception):
    pass


# ------------------------------------------------------------------ helpers
def parse_duration(text):
    """'90', '90m', '1.5h', '2d' (8h days) -> minutes."""
    m = re.fullmatch(r"\s*(\d+(?:\.\d+)?)\s*(m|min|mins|minutes|h|hr|hrs|hours|d|days)?\s*", str(text))
    if not m:
        raise BudgetError(f"Cannot read duration {text!r}; use e.g. 90, 90m, 1.5h or 2d")
    value, unit = float(m.group(1)), (m.group(2) or "m")[0]
    return value * {"m": 1, "h": MINUTES_PER_HOUR, "d": WORKDAY_MINUTES}[unit]


def format_duration(minutes):
    minutes = int(round(minutes))
    if minutes < MINUTES_PER_HOUR:
        return f"{minutes}m"
    if minutes < WORKDAY_MINUTES * 2:
        hours = minutes / MINUTES_PER_HOUR
        return f"{hours:.1f}h".replace(".0h", "h")
    return f"{minutes / WORKDAY_MINUTES:.1f}d".replace(".0d", "d")


def _parse_time(value):
    if not value:
        return None
    try:
        return datetime.fromisoformat(str(value).replace("Z", "+00:00"))
    except ValueError:
        return None  # not an ISO timestamp: callers treat the time as unknown


def task_actual_minutes(task):
    """Actual minutes of a recorded task: actual_minutes, or completed - started."""
    if task.get("actual_minutes") not in (None, ""):
        return float(task["actual_minutes"])
    start, end = _parse_time(task.get("started_at")), _parse_time(task.get("completed_at"))
    if start and end and end > start:
        return (end - start).total_seconds() / MINUTES_PER_HOUR
    return None


# --------------------------------------------------------- template data
def load_sizes(kb):
    rows = kb.client.select(SIZES)
    if not rows:
        raise BudgetError("No task size classes in the knowledge base; install the "
                          "task_budgeting template (scripts/install_kb_template.sh task_budgeting)")
    return {r["size"].upper(): r for r in sorted(rows, key=lambda r: r.get("sort_order", 0))}


def load_factors(kb):
    return {r["factor"]: r for r in kb.client.select(FACTORS)}


def size_for_minutes(sizes, minutes):
    for name, row in sizes.items():
        if minutes <= float(row["max_minutes"]):
            return name
    return list(sizes)[-1]


# --------------------------------------------------------------- calibration
def calibration_samples(kb, project=None, agent=None):
    """(estimate, actual, size) for recorded tasks with both values."""
    where = {}
    if project:
        where["project"] = project
    if agent:
        where["agent"] = agent
    samples = []
    for t in kb.client.select(schema.TASKS, where):
        estimate = t.get("estimate_minutes")
        actual = task_actual_minutes(t)
        if estimate not in (None, "") and float(estimate) > 0 and actual:
            samples.append((float(estimate), actual, (t.get("size") or "").upper()))
    return samples


def calibration_ratio(kb, project=None, agent=None):
    """Median actual/estimate ratio from the most specific history with enough samples.

    Different executors (people, agents) work at very different speeds, so the
    agent's own history is preferred: agent on this project, agent anywhere,
    this project, then all tasks. Returns (ratio, sample_count, scope) or
    (1.0, 0, None) without enough data.
    """
    scopes = []
    if agent and project:
        scopes.append((project, agent, f"agent {agent} on {project}"))
    if agent:
        scopes.append((None, agent, f"agent {agent}"))
    if project:
        scopes.append((project, None, project))
    scopes.append((None, None, "all projects"))
    for proj, ag, label in scopes:
        samples = calibration_samples(kb, proj, ag)
        if len(samples) >= MIN_CALIBRATION_SAMPLES:
            ratio = statistics.median(a / e for e, a, _ in samples)
            lo, hi = CALIBRATION_CLAMP
            clamped = min(max(ratio, lo), hi)
            if clamped != ratio:
                label += f", clamped from {ratio:.3f}"
            return clamped, len(samples), label
    return 1.0, 0, None


def calibration_report(kb, project=None, agent=None):
    samples = calibration_samples(kb, project, agent)
    groups = {}
    for estimate, actual, size in samples:
        groups.setdefault(size or "?", []).append(actual / estimate)
    report = []
    for size, ratios in sorted(groups.items()):
        ratios.sort()
        report.append({
            "size": size, "tasks": len(ratios), "median_ratio": round(statistics.median(ratios), 2),
            "p80_ratio": round(ratios[min(len(ratios) - 1, int(P80_QUANTILE * len(ratios)))], 2),
            "underestimated": round(sum(r > 1 for r in ratios) / len(ratios), 2),
        })
    return report


# ----------------------------------------------------------------- estimate
def estimate(kb, size=None, minutes=None, three_point=None, factors=(), project=None,
             calibrate=True, agent=None):
    """Estimate a task. Exactly one of size, minutes or three_point (o, m, p).

    Returns {"low", "expected", "high", "size", "factor", "calibration",
    "warnings", "summary"} with times in minutes.
    """
    given = [x is not None for x in (size, minutes, three_point)]
    if sum(given) != 1:
        raise BudgetError("Give exactly one of a size, a point estimate in minutes, or a three-point estimate")
    sizes = load_sizes(kb)
    warnings = []
    if three_point is not None:
        o, m, p = (float(x) for x in three_point)
        if not 0 < o <= m <= p:
            raise BudgetError("Three-point estimate must satisfy 0 < optimistic <= likely <= pessimistic")
        expected = (o + PERT_LIKELY_WEIGHT * m + p) / PERT_DIVISOR  # PERT mean
        low, high = o, p
        method = "three-point (PERT)"
    elif size is not None:
        row = sizes.get(str(size).upper())
        if row is None:
            raise BudgetError(f"Unknown size {size!r}; sizes are {', '.join(sizes)}")
        low, expected, high = (float(row[k]) for k in ("min_minutes", "typical_minutes", "max_minutes"))
        method = f"size {str(size).upper()}"
        if str(row.get("action", "")).lower().startswith("split"):
            warnings.append(f"{str(size).upper()}: {row['action']}")
    else:
        expected = float(minutes)
        if expected <= 0:
            raise BudgetError("Minutes must be positive")
        low, high = expected * POINT_LOW_FACTOR, expected * POINT_HIGH_FACTOR
        method = "point estimate"

    known = load_factors(kb)
    multiplier = 1.0
    applied = []
    for f in factors:
        if f not in known:
            raise BudgetError(f"Unknown factor {f!r}; factors are {', '.join(sorted(known))}")
        multiplier *= float(known[f]["multiplier"])
        applied.append(f)
    if multiplier >= SPLIT_WARNING_FACTOR:
        warnings.append(f"Combined factor x{multiplier:.1f}: too much uncertainty to estimate well; "
                        "time-box a spike or split the task first")

    ratio, samples, scope = calibration_ratio(kb, project, agent) if calibrate else (1.0, 0, None)
    scale = multiplier * ratio
    low, expected, high = low * scale, expected * scale, high * scale
    final_size = size_for_minutes(sizes, expected)
    if final_size == list(sizes)[-1]:
        warnings.append(f"Expected time is in the largest class ({final_size}); split it into "
                        "tasks that can be estimated separately")
    calibration = {"ratio": round(ratio, 2), "samples": samples, "scope": scope}
    summary = (f"about {format_duration(expected)} (range {format_duration(low)} to "
               f"{format_duration(high)}; class {final_size}; {method}")
    if applied:
        summary += f"; factors x{multiplier:.2f}"
    if samples:
        summary += f"; calibrated x{ratio:.3g} from {samples} tasks ({scope})"
    summary += ")"
    return {"low": round(low), "expected": round(expected), "high": round(high), "size": final_size,
            "method": method, "factor": round(multiplier, 2), "factors": applied,
            "calibration": calibration, "warnings": warnings, "summary": summary}


# --------------------------------------------------------------- prioritise
def load_tasks(path):
    """Tasks from .json (list or {"tasks": [...]}), .csv or .ods/.fods (a sheet named
    'tasks', else the first sheet; first row is the header)."""
    ext = os.path.splitext(path)[1].lower()
    if ext == ".json":
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        return data["tasks"] if isinstance(data, dict) else data
    if ext == ".csv":
        with open(path, encoding="utf-8", newline="") as f:
            return [dict(row) for row in csv.DictReader(f)]
    if ext in (".ods", ".fods"):
        from .odf import read_document
        sheets = read_document(path)["sheets"]
        sheet = next((s for s in sheets if s["name"].lower() == "tasks"), sheets[0] if sheets else None)
        if not sheet or not sheet["rows"]:
            return []
        header = [str(h or "").strip().lower() for h in sheet["rows"][0]]
        tasks = []
        for row in sheet["rows"][1:]:
            if any(v not in (None, "") for v in row):
                tasks.append({header[i]: row[i] for i in range(min(len(header), len(row))) if header[i]})
        return tasks
    raise BudgetError(f"Unsupported task file {path}; use .json, .csv or .ods")


def _number(value, default, what, lo, hi):
    if value in (None, ""):
        return default
    try:
        number = float(value)
    except (TypeError, ValueError):
        raise BudgetError(f"{what} must be a number, got {value!r}") from None
    if not lo <= number <= hi:
        raise BudgetError(f"{what} must be between {lo} and {hi}, got {value!r}")
    return number


def _normalise(tasks, sizes):
    out, seen = [], set()
    for i, raw in enumerate(tasks, 1):
        t = {str(k).strip().lower(): v for k, v in raw.items()}
        tid = str(t.get("id") or i).strip()
        if isinstance(t.get("id"), float) and t["id"].is_integer():
            tid = str(int(t["id"]))
        if tid in seen:
            raise BudgetError(f"Duplicate task id {tid!r}")
        seen.add(tid)
        minutes = next((t[k] for k in ("estimate_minutes", "minutes", "estimate") if t.get(k) not in (None, "")), None)
        if minutes is not None:
            minutes = parse_duration(minutes) if isinstance(minutes, str) else float(minutes)
        elif t.get("size"):
            row = (sizes or {}).get(str(t["size"]).upper())
            if row is None:
                raise BudgetError(f"Task {tid}: unknown size {t['size']!r}")
            minutes = float(row["typical_minutes"])
        else:
            raise BudgetError(f"Task {tid}: give estimate_minutes or size")
        if minutes <= 0:
            raise BudgetError(f"Task {tid}: estimate must be positive")
        deps = t.get("depends_on")
        if deps in (None, ""):
            deps = []
        elif isinstance(deps, (int, float)):  # a single id typed as a number in Calc
            deps = [deps]
        if isinstance(deps, str):
            deps = [d for d in re.split(r"[,\s]+", deps) if d]
        deps = [str(int(d)) if isinstance(d, float) and d.is_integer() else str(d) for d in deps]
        out.append({"id": tid, "title": str(t.get("title") or tid),
                    "value": _number(t.get("value"), DEFAULT_TASK_VALUE, f"Task {tid}: value", 0, 10),
                    "urgency": _number(t.get("urgency"), 0, f"Task {tid}: urgency", 0, 10),
                    "minutes": minutes, "depends_on": deps})
    ids = {t["id"] for t in out}
    for t in out:
        missing = [d for d in t["depends_on"] if d not in ids]
        if missing:
            raise BudgetError(f"Task {t['id']} depends on unknown task(s) {missing}")
    return out


def prioritize(tasks, budget_minutes=None, sizes=None):
    """Order tasks by cost of delay per hour (WSJF), respecting dependencies.

    cost of delay = value + urgency + number of tasks it directly unblocks
    score         = cost of delay / estimated hours (at least 15 minutes)

    Among the tasks whose dependencies are done, the highest score goes next
    (ties: shorter first). With a budget, tasks are scheduled in that order
    while they fit; a task that does not fit is deferred, as is everything
    that depends on it, and smaller tasks later in the order can still fit.
    """
    items = _normalise(tasks, sizes)
    for t in items:
        t["unblocks"] = sum(t["id"] in other["depends_on"] for other in items)
        t["cost_of_delay"] = t["value"] + t["urgency"] + t["unblocks"]
        t["score"] = t["cost_of_delay"] / max(t["minutes"] / MINUTES_PER_HOUR, MIN_SCORE_HOURS)

    order, done = [], set()
    while len(order) < len(items):
        ready = [t for t in items if t["id"] not in done and all(d in done for d in t["depends_on"])]
        if not ready:
            cycle = sorted(t["id"] for t in items if t["id"] not in done)
            raise BudgetError(f"Dependency cycle among tasks {cycle}")
        ready.sort(key=lambda t: (-t["score"], t["minutes"], t["id"]))
        order.append(ready[0])
        done.add(ready[0]["id"])

    remaining = budget_minutes
    deferred = set()
    cumulative = 0.0
    result = []
    for rank, t in enumerate(order, 1):
        blocked_by = [d for d in t["depends_on"] if d in deferred]
        status, reason = "scheduled", ""
        if blocked_by:
            status, reason = "deferred", f"depends on deferred {', '.join(blocked_by)}"
        elif remaining is not None and t["minutes"] > remaining:
            status, reason = "deferred", f"needs {format_duration(t['minutes'])}, " \
                                         f"{format_duration(remaining)} of budget left"
        if status == "deferred":
            deferred.add(t["id"])
        else:
            cumulative += t["minutes"]
            if remaining is not None:
                remaining -= t["minutes"]
        result.append({"rank": rank, "id": t["id"], "title": t["title"], "minutes": round(t["minutes"]),
                       "value": t["value"], "urgency": t["urgency"], "unblocks": t["unblocks"],
                       "score": round(t["score"], 2), "status": status,
                       "cumulative": round(cumulative) if status == "scheduled" else None,
                       "reason": reason, "depends_on": t["depends_on"]})
    return result
