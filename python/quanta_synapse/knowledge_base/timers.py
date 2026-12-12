"""Measure task time so recorded durations match real elapsed time.

Three things make measured task time differ from elapsed time:

* Work outside task boundaries (reading, planning, re-planning) is attributed
  to no task. Start a timer when work on a task begins (`timer start`), and
  use `time-report` to see how much of a period the task records cover; the
  rest is overhead to budget for at plan level.
* Waiting (installs, CI, reviews) mixes with working time. Timers keep
  "active" and "waiting" segments (`timer wait` / `timer resume`); estimates
  and calibration use active time, scheduling uses elapsed time.
* The local clock can stop while a machine or VM is suspended. With
  `--check-clock`, the timer compares the local clock with a reference server
  (the HTTP Date header of QS_KB_TIME_REFERENCE or --reference) at start and
  stop. A change in offset larger than the measurement error is lost time and
  is added back to the elapsed time.

Timers are stored in the kb_timers collection, so they survive restarts and
other agents can see them.
"""

import email.utils
import os
import time
import urllib.request
from datetime import datetime, timezone


TIMERS = "kb_timers"
KINDS = ("active", "waiting")
SECONDS_PER_MINUTE = 60
DEFAULT_CLOCK_ATTEMPTS = 3
DEFAULT_CLOCK_TIMEOUT_S = 10
CLOCK_ROUND_DIGITS = 3
MINUTE_ROUND_DIGITS = 2
REPORT_ROUND_DIGITS = 1
RATIO_ROUND_DIGITS = 3


class TimerError(Exception):
    pass


def _now():
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _parse(value):
    return datetime.fromisoformat(value.replace("Z", "+00:00"))


def _seconds(start, end):
    return (_parse(end) - _parse(start)).total_seconds()


# ----------------------------------------------------------- clock checks
def reference_url(reference=None):
    url = reference or os.environ.get("QS_KB_TIME_REFERENCE")
    if not url:
        raise TimerError("No time reference: pass --reference https://... or set QS_KB_TIME_REFERENCE")
    if not url.startswith(("https://", "http://")):
        raise TimerError(f"Time reference must be an http(s) URL, got {url!r}")
    return url


def clock_offset(reference=None, attempts=DEFAULT_CLOCK_ATTEMPTS, timeout=DEFAULT_CLOCK_TIMEOUT_S):
    """Offset of the local clock from a reference server, in seconds.

    Uses the HTTP Date header (1-second resolution). The fastest of several
    requests is used and the offset is taken against the request's midpoint,
    so the error is half the round trip plus half a second. Returns
    {"offset", "error", "rtt", "reference"}; offset > 0 means the local clock is behind.
    """
    url = reference_url(reference)
    best = None
    for _ in range(attempts):
        t0 = time.time()
        try:
            with urllib.request.urlopen(urllib.request.Request(url, method="HEAD"), timeout=timeout) as r:
                date_header = r.headers.get("Date")
        except OSError as e:
            raise TimerError(f"Cannot read the time from {url}: {e}") from e
        t1 = time.time()
        if not date_header:
            raise TimerError(f"{url} sent no Date header")
        server = email.utils.parsedate_to_datetime(date_header).timestamp() + 0.5
        rtt = t1 - t0
        if best is None or rtt < best["rtt"]:
            best = {"offset": round(server - (t0 + t1) / 2, CLOCK_ROUND_DIGITS),
                    "error": round(rtt / 2 + 0.5, CLOCK_ROUND_DIGITS),
                    "rtt": round(rtt, CLOCK_ROUND_DIGITS), "reference": url}
    return best


# ----------------------------------------------------------------- timers
def _ensure_collection(kb):
    if TIMERS not in kb.client.list_collections():
        kb.client.create_collection(TIMERS)


def get_timer(kb, timer_id):
    _ensure_collection(kb)
    doc = kb.client.get(TIMERS, timer_id)
    if doc is None:
        raise TimerError(f"No timer {timer_id!r}")
    return doc


def _save(kb, timer_id, doc):
    doc = {k: v for k, v in doc.items() if k != "_id"}
    kb.client.put(TIMERS, timer_id, doc)
    return get_timer(kb, timer_id)


def timer_start(kb, timer_id, project="", title="", check_clock=False, reference=None, now=None):
    _ensure_collection(kb)
    existing = kb.client.get(TIMERS, timer_id)
    if existing is not None and existing.get("status") != "stopped":
        raise TimerError(f"Timer {timer_id!r} is already {existing['status']}")
    start = now or _now()
    doc = {"project": project, "title": title, "status": "running", "started_at": start,
           "ended_at": "", "segments": [{"kind": "active", "start": start, "end": ""}]}
    if check_clock:
        c = clock_offset(reference)
        doc.update({"clock_reference": c["reference"], "clock_offset_start": c["offset"],
                    "clock_error_start": c["error"]})
    return _save(kb, timer_id, doc)


def timer_switch(kb, timer_id, kind, now=None):
    """Close the current segment and open one of the given kind ('active' or 'waiting')."""
    if kind not in KINDS:
        raise TimerError(f"Segment kind must be one of {KINDS}")
    doc = get_timer(kb, timer_id)
    if doc["status"] == "stopped":
        raise TimerError(f"Timer {timer_id!r} is stopped")
    segments = doc.get("segments") or []
    if segments and segments[-1]["kind"] == kind and not segments[-1]["end"]:
        return doc  # already in that state
    stamp = now or _now()
    if segments and not segments[-1]["end"]:
        segments[-1]["end"] = stamp
    segments.append({"kind": kind, "start": stamp, "end": ""})
    doc["segments"] = segments
    doc["status"] = "waiting" if kind == "waiting" else "running"
    return _save(kb, timer_id, doc)


def timer_stop(kb, timer_id, check_clock=False, reference=None, now=None):
    doc = get_timer(kb, timer_id)
    if doc["status"] == "stopped":
        return doc
    stamp = now or _now()
    segments = doc.get("segments") or []
    if segments and not segments[-1]["end"]:
        segments[-1]["end"] = stamp
    doc.update({"segments": segments, "status": "stopped", "ended_at": stamp})
    if check_clock:
        if "clock_offset_start" not in doc:
            raise TimerError("The timer was started without --check-clock; nothing to compare")
        c = clock_offset(reference or doc.get("clock_reference"))
        doc.update({"clock_offset_end": c["offset"], "clock_error_end": c["error"]})
    return _save(kb, timer_id, doc)


def timer_summary(doc, now=None):
    """Elapsed, active and waiting minutes, with any detected clock loss added back."""
    end_default = now or _now()
    active = waiting = 0.0
    for seg in doc.get("segments") or []:
        seconds = max(0.0, _seconds(seg["start"], seg["end"] or end_default))
        if seg["kind"] == "waiting":
            waiting += seconds
        else:
            active += seconds
    elapsed = max(0.0, _seconds(doc["started_at"], doc.get("ended_at") or end_default))
    lost = 0.0
    note = ""
    if "clock_offset_end" in doc and "clock_offset_start" in doc:
        drift = doc["clock_offset_end"] - doc["clock_offset_start"]
        error = doc.get("clock_error_start", 0) + doc.get("clock_error_end", 0)
        if drift > error:
            lost = drift  # the local clock stood still this long (suspend, paused VM)
            note = f"local clock lost {drift:.0f}s (±{error:.1f}s); added to elapsed and active time"
        else:
            note = f"local clock agreed with the reference (offset change {drift:+.2f}s, ±{error:.1f}s)"
    return {"elapsed_minutes": round((elapsed + lost) / SECONDS_PER_MINUTE, MINUTE_ROUND_DIGITS),
            "active_minutes": round((active + lost) / SECONDS_PER_MINUTE, MINUTE_ROUND_DIGITS),
            "waiting_minutes": round(waiting / SECONDS_PER_MINUTE, MINUTE_ROUND_DIGITS),
            "clock_lost_seconds": round(lost, REPORT_ROUND_DIGITS), "clock_note": note,
            "status": doc.get("status"), "started_at": doc["started_at"],
            "ended_at": doc.get("ended_at") or ""}


def list_timers(kb, include_stopped=False):
    _ensure_collection(kb)
    rows = kb.client.select(TIMERS)
    if not include_stopped:
        rows = [r for r in rows if r.get("status") != "stopped"]
    return sorted(rows, key=lambda r: r.get("started_at", ""))


# ------------------------------------------------------------ time report
def time_report(kb, project=None, since=None, until=None):
    """How much of a period recorded tasks account for.

    The period runs from `since` (default: the earliest task start) to `until`
    (default: the latest task completion). Overlapping tasks are counted once.
    The unattributed share is a measured plan-level overhead.
    """
    tasks = [t for t in kb.find_tasks(project=project)
             if t.get("started_at") and t.get("completed_at")]
    if since:
        tasks = [t for t in tasks if t["completed_at"] >= since]
    if until:
        tasks = [t for t in tasks if t["started_at"] <= until]
    if not tasks:
        raise TimerError("No recorded tasks with start and completion times in that period")
    start = since or min(t["started_at"] for t in tasks)
    end = until or max(t["completed_at"] for t in tasks)
    intervals = sorted((max(t["started_at"], start), min(t["completed_at"], end)) for t in tasks)
    covered, cur_s, cur_e = 0.0, None, None
    for s, e in intervals:
        if cur_e is None or s > cur_e:
            if cur_e is not None:
                covered += _seconds(cur_s, cur_e)
            cur_s, cur_e = s, e
        else:
            cur_e = max(cur_e, e)
    covered += _seconds(cur_s, cur_e)
    span = _seconds(start, end)
    waiting = sum(float(t.get("waiting_minutes") or 0) for t in tasks) * SECONDS_PER_MINUTE
    unattributed = max(0.0, span - covered)
    return {"tasks": len(tasks), "start": start, "end": end,
            "span_minutes": round(span / SECONDS_PER_MINUTE, REPORT_ROUND_DIGITS),
            "task_minutes": round(covered / SECONDS_PER_MINUTE, REPORT_ROUND_DIGITS),
            "unattributed_minutes": round(unattributed / SECONDS_PER_MINUTE, REPORT_ROUND_DIGITS),
            "coverage": round(covered / span, RATIO_ROUND_DIGITS) if span else 1.0,
            "waiting_minutes": round(waiting / SECONDS_PER_MINUTE, REPORT_ROUND_DIGITS),
            "overhead_buffer": round(unattributed / covered, RATIO_ROUND_DIGITS) if covered else 0.0}


__all__ = ["TIMERS", "TimerError", "clock_offset", "timer_start", "timer_switch", "timer_stop",
           "timer_summary", "get_timer", "list_timers", "time_report"]
