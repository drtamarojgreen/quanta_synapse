"""Tests for task timers / time reports (timers.py) and SDD setup and tracking (sdd.py)."""

import json
import os
import shutil
import sys
import tempfile

from quanta_synapse.knowledge_base import sdd, timers
from quanta_synapse.knowledge_base.timers import (
    TimerError, time_report, timer_start, timer_stop, timer_summary, timer_switch)
from tests.test_knowledge_base import SimpleUnitTester, _errors_as_failures, _fake_kb, _raises


def test_timer_segments_and_summary():
    kb = _fake_kb()
    timer_start(kb, "t1", project="p", title="Task", now="2026-12-11T10:00:00Z")
    assert _raises(TimerError, lambda: timer_start(kb, "t1"))           # already running
    timer_switch(kb, "t1", "waiting", now="2026-12-11T10:10:00Z")        # e.g. a long install
    timer_switch(kb, "t1", "waiting", now="2026-12-11T10:11:00Z")        # no-op: already waiting
    timer_switch(kb, "t1", "active", now="2026-12-11T10:25:00Z")
    doc = timer_stop(kb, "t1", now="2026-12-11T10:40:00Z")
    s = timer_summary(doc)
    assert (s["elapsed_minutes"], s["active_minutes"], s["waiting_minutes"]) == (40.0, 25.0, 15.0)
    assert s["status"] == "stopped" and s["clock_note"] == ""
    assert _raises(TimerError, lambda: timer_switch(kb, "t1", "active"))
    assert _raises(TimerError, lambda: timer_switch(kb, "t1", "lunch"))
    timer_start(kb, "t1", now="2026-12-11T11:00:00Z")                    # a stopped timer can restart
    assert _raises(TimerError, lambda: timers.get_timer(kb, "nope"))


def test_timer_clock_check_detects_lost_time():
    kb = _fake_kb()
    doc = timer_start(kb, "t2", now="2026-12-11T10:00:00Z")
    doc = timer_stop(kb, "t2", now="2026-12-11T10:30:00Z")
    # Simulate a suspended machine: the local clock fell 600s behind the reference.
    doc.update({"clock_offset_start": 0.2, "clock_error_start": 0.6,
                "clock_offset_end": 600.4, "clock_error_end": 0.6})
    s = timer_summary(doc)
    assert s["clock_lost_seconds"] == 600.2 and s["elapsed_minutes"] == 40.0 and s["active_minutes"] == 40.0
    assert "lost 600s" in s["clock_note"]
    doc["clock_offset_end"] = 0.9                                         # within the error: no loss
    s = timer_summary(doc)
    assert s["clock_lost_seconds"] == 0 and "agreed" in s["clock_note"]
    assert _raises(TimerError, lambda: timers.reference_url("ftp://x"))


def test_time_report_counts_overlaps_once():
    kb = _fake_kb()
    kb.record_task("p", "a", "s", started_at="2026-12-11T10:00:00Z", completed_at="2026-12-11T10:20:00Z")
    kb.record_task("p", "b", "s", started_at="2026-12-11T10:10:00Z", completed_at="2026-12-11T10:30:00Z",
                   waiting_minutes=5)
    kb.record_task("p", "c", "s", started_at="2026-12-11T10:45:00Z", completed_at="2026-12-11T11:00:00Z")
    r = time_report(kb, project="p")
    assert (r["span_minutes"], r["task_minutes"], r["unattributed_minutes"]) == (60.0, 45.0, 15.0)
    assert r["coverage"] == 0.75 and r["overhead_buffer"] == 0.333 and r["waiting_minutes"] == 5.0
    r = time_report(kb, project="p", since="2026-12-11T09:00:00Z")      # planning before the first task
    assert r["unattributed_minutes"] == 75.0
    assert _raises(TimerError, lambda: time_report(kb, project="nobody"))


class _ReferenceServer:
    """Local HTTP server answering HEAD with (or, with_date=False, without) a Date header."""

    def __init__(self, with_date=True):
        import http.server
        import threading

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_HEAD(self):
                if with_date:
                    self.send_response(200)
                else:
                    self.send_response_only(200)  # no Server/Date headers
                self.end_headers()

            def log_message(self, *args):
                return  # keep test output clean

        self.server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}/"
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *exc):
        self.server.shutdown()
        self.server.server_close()


def test_clock_offset_against_local_reference():
    with _ReferenceServer() as ref:
        c = timers.clock_offset(ref.url, attempts=2)
        # Same machine: the offset is within the method's error (rtt/2 + 0.5s resolution).
        assert abs(c["offset"]) <= c["error"] + 0.5 and c["reference"] == ref.url and c["rtt"] >= 0
        kb = _fake_kb()
        timer_start(kb, "tc", check_clock=True, reference=ref.url, now="2026-12-11T10:00:00Z")
        doc = timer_stop(kb, "tc", check_clock=True, now="2026-12-11T10:05:00Z")  # reuses the start reference
        assert doc["clock_reference"] == ref.url and "clock_offset_end" in doc
        assert "agreed" in timer_summary(doc)["clock_note"]
        assert timer_stop(kb, "tc") == doc                                  # stopping twice changes nothing
        timer_start(kb, "plain", now="2026-12-11T11:00:00Z")
        assert _raises(TimerError, lambda: timer_stop(kb, "plain", check_clock=True, reference=ref.url))
    with _ReferenceServer(with_date=False) as ref:
        assert _raises(TimerError, lambda: timers.clock_offset(ref.url, attempts=1))
    assert _raises(TimerError, lambda: timers.clock_offset(ref.url, attempts=1, timeout=1))  # server gone
    saved = os.environ.pop("QS_KB_TIME_REFERENCE", None)
    try:
        assert _raises(TimerError, lambda: timers.reference_url())
        os.environ["QS_KB_TIME_REFERENCE"] = "https://time.example"
        assert timers.reference_url() == "https://time.example"
    finally:
        os.environ.pop("QS_KB_TIME_REFERENCE", None)
        if saved is not None:
            os.environ["QS_KB_TIME_REFERENCE"] = saved


def test_list_timers_and_report_window():
    kb = _fake_kb()
    timer_start(kb, "a", now="2026-12-11T10:00:00Z")
    timer_start(kb, "b", now="2026-12-11T09:00:00Z")
    timer_stop(kb, "a", now="2026-12-11T10:30:00Z")
    assert [t["_id"] for t in timers.list_timers(kb)] == ["b"]
    assert [t["_id"] for t in timers.list_timers(kb, include_stopped=True)] == ["b", "a"]
    kb.record_task("p", "early", "s", started_at="2026-12-11T08:00:00Z", completed_at="2026-12-11T08:30:00Z")
    kb.record_task("p", "late", "s", started_at="2026-12-11T12:00:00Z", completed_at="2026-12-11T12:20:00Z")
    r = time_report(kb, project="p", until="2026-12-11T09:00:00Z")    # only the early task
    assert r["tasks"] == 1 and r["task_minutes"] == 30.0


def _sdd_kb():
    kb = _fake_kb()
    kb.client.create_collection("kb_test_artifacts")
    for i, (artifact, _) in enumerate(sdd.INIT_FILES, 1):
        text = "#!/bin/sh\necho v1\n" if artifact == "sdd-detect-facts" else f"{artifact} v1\n"
        kb.client.put("kb_test_artifacts", f"a{i}", {"artifact": artifact, "skeleton": text})
    return kb


def test_sdd_init_update_and_backups():
    kb = _sdd_kb()
    repo = tempfile.mkdtemp()
    try:
        written, skipped = sdd.init(kb, repo)
        assert len(written) == len(sdd.INIT_FILES) + 1 and not skipped
        script = os.path.join(repo, sdd.SDD_DIR, "detect_facts.sh")
        assert os.access(script, os.X_OK)
        assert os.path.isdir(os.path.join(repo, sdd.SDD_DIR, "facts"))
        # project edits a project-owned file and a tooling file
        restrictions = os.path.join(repo, "sdd_restrictions.md")
        with open(restrictions, "w") as f:
            f.write("project restrictions\n")
        with open(script, "w") as f:
            f.write("#!/bin/sh\necho local change\n")
        written, skipped = sdd.init(kb, repo)                             # nothing is overwritten
        assert not written and len(skipped) == len(sdd.INIT_FILES) + 1
        for row in kb.client.select("kb_test_artifacts"):                 # knowledge base gets v2
            kb.client.put("kb_test_artifacts", row["_id"],
                          {"artifact": row["artifact"], "skeleton": row["skeleton"].replace("v1", "v2")})
        written, skipped = sdd.init(kb, repo, update=True)
        assert open(script).read() == "#!/bin/sh\necho v2\n"
        assert open(script + ".bak").read() == "#!/bin/sh\necho local change\n"
        assert any("local changes saved" in w for w in written)
        assert open(restrictions).read() == "project restrictions\n"      # project-owned: kept
        assert "sdd_restrictions.md" in skipped
        facts = os.path.join(sdd.SDD_DIR, "facts", "placeholders.facts")      # thresholds: project-owned
        assert facts in skipped and open(os.path.join(repo, facts)).read() == "sdd-placeholders-facts v1\n"
        card = os.path.join(repo, sdd.SDD_DIR, "cards", "PlaceholdersCard.cpp")  # health card: tooling
        assert open(card).read() == "sdd-placeholders-card v2\n"
        # The Makefile changed in the knowledge base but not locally: replaced without a backup.
        assert open(os.path.join(repo, sdd.SDD_DIR, "Makefile")).read() == "sdd-makefile v2\n"
        assert not os.path.exists(os.path.join(repo, sdd.SDD_DIR, "Makefile.bak"))
        assert os.path.isfile(os.path.join(repo, sdd.MANIFEST))
        assert _raises(sdd.SddError, lambda: sdd.init(kb, repo, force=True, update=True))
        assert _raises(sdd.SddError, lambda: sdd.init(_fake_kb(), repo))  # template not installed
    finally:
        shutil.rmtree(repo, ignore_errors=True)


def test_sdd_record_and_status():
    kb = _fake_kb()
    d = tempfile.mkdtemp()
    try:
        path = os.path.join(d, "results.json")
        with open(path, "w") as f:
            json.dump({"passed": 2, "failed": 1, "skipped": 1, "not_runnable": 0, "health": 87.5,
                       "scores": {"placeholder_score": 100.0, "source_length_score": 75.0}, "cards": [
                {"name": "a", "status": "passed", "detail": ""}, {"name": "b", "status": "passed", "detail": ""},
                {"name": "c", "status": "failed", "detail": "exited with status 1"},
                {"name": "d", "status": "skipped", "detail": "Is x is false"}]}, f)
        run_id = sdd.record(kb, "proj", path)
        doc = kb.client.get(sdd.RUNS, run_id)
        assert doc["outcome"] == "failed" and doc["failures"] == ["c: exited with status 1"]
        assert "d:skipped" in doc["cards"]
        assert doc["health"] == 87.5 and sdd.scores(doc) == {"placeholder_score": 100.0, "source_length_score": 75.0}
        kb.client.put(sdd.RUNS, "older", dict({k: v for k, v in doc.items() if k != "_id"},
                                              recorded_at="2000-01-01T00:00:00Z", outcome="passed"))
        same_second = sdd.record(kb, "burst", path), sdd.record(kb, "burst", path)  # regression: ids collided
        assert same_second[0] != same_second[1] and len(sdd.history(kb, "burst")) == 2
        latest = sdd.status(kb, "proj")
        assert len(latest) == 1 and latest[0]["outcome"] == "failed"
        assert [r["recorded_at"][:4] for r in sdd.history(kb, "proj")] == ["2000", doc["recorded_at"][:4]]
        assert sdd.scores({"scores": ""}) == {} and sdd.scores({}) == {}       # runs from before scores
        with open(path, "w") as f:                                         # no scores: health left out
            json.dump({"passed": 1, "failed": 0, "skipped": 0, "health": None, "cards": []}, f)
        assert "health" not in kb.client.get(sdd.RUNS, sdd.record(kb, "other", path))
        with open(path, "w") as f:
            f.write("{}")
        assert _raises(sdd.SddError, lambda: sdd.record(kb, "proj", path))
        assert _raises(sdd.SddError, lambda: sdd.record(kb, "proj", os.path.join(d, "missing.json")))
    finally:
        shutil.rmtree(d, ignore_errors=True)


def test_bridge_records_connector_messages():
    import contextlib
    import io
    from quanta_synapse import QuantaSynapse
    from quanta_synapse.knowledge_base.bridge import TOPIC_ENTRY, TOPIC_SDD, TOPIC_TASK, KnowledgeBaseBridge
    kb = _fake_kb()
    with contextlib.redirect_stdout(io.StringIO()):
        synapse = QuantaSynapse()
        bridge = KnowledgeBaseBridge(kb, synapse).attach()
        synapse.publish(TOPIC_TASK, {"project": "p", "title": "T", "summary": "s", "task_id": "bt",
                                     "lessons": ["L"], "promote_lessons": True, "estimate_minutes": 30})
        synapse.publish(TOPIC_ENTRY, {"kind": "rule", "title": "Bridge rule", "scope": "global"})
        synapse.publish(TOPIC_TASK, {"project": "p", "title": "no summary"})        # missing field
        synapse.publish(TOPIC_TASK, {"project": "p", "title": "T", "summary": "s", "colour": "red"})
        synapse.publish(TOPIC_TASK, {"project": "p", "title": "T", "summary": "s", "outcome": "meh"})
        synapse.publish(TOPIC_ENTRY, {"kind": "commandment", "title": "x"})         # refused by the KB
        synapse.publish(TOPIC_SDD, {"project": "p", "results_path": "/nonexistent/results.json"})
        synapse.publish(TOPIC_TASK, ["not", "a", "dict"])                           # connector refuses it
    task = kb.get_task("bt")
    assert task["estimate_minutes"] == 30 and task["related_entries"]          # lesson promoted
    assert any(e["title"] == "Bridge rule" for e in kb.find_entries())
    assert [t for t, _ in bridge.recorded] == [TOPIC_TASK, TOPIC_ENTRY]
    reasons = [reason for _, reason in bridge.rejected]
    assert len(reasons) == 5 and "missing fields: summary" in reasons[0] and "unknown fields: colour" in reasons[1]
    assert bridge.pending(TOPIC_TASK) == 3 and bridge.pending(TOPIC_ENTRY) == 1 and bridge.pending(TOPIC_SDD) == 1
    # access topics: replies echo request_id, errors are answered too
    from quanta_synapse.knowledge_base import bridge as bridge_module
    replies = {}
    with contextlib.redirect_stdout(io.StringIO()):
        for topic in (bridge_module.TOPIC_BRIEFING, bridge_module.TOPIC_ENTRIES, bridge_module.TOPIC_TASKS):
            synapse.subscribe(topic, lambda m, ack, nack, t=topic: (replies.setdefault(t, []).append(m), ack()))
        synapse.publish(bridge_module.TOPIC_BRIEFING_REQUEST, {"project": "p", "request_id": "b1"})
        synapse.publish(bridge_module.TOPIC_BRIEFING_REQUEST, {"request_id": "b2"})
        synapse.publish(bridge_module.TOPIC_ENTRIES_REQUEST, {"kind": "rule", "request_id": "e1"})
        synapse.publish(bridge_module.TOPIC_TASKS_REQUEST, {"project": "p"})
    b1, b2 = replies[bridge_module.TOPIC_BRIEFING]
    assert b1["ok"] and b1["request_id"] == "b1" and "Knowledge base briefing: p" in b1["text"]
    assert b1["recent_tasks"][0]["id"] == "bt" and not b2["ok"] and b2["error"] == "missing fields: project"
    assert [e["title"] for e in replies[bridge_module.TOPIC_ENTRIES][0]["entries"]] == ["Bridge rule"]
    assert [t["id"] for t in replies[bridge_module.TOPIC_TASKS][0]["tasks"]] == ["bt"]


def run_timer_sdd_tests():
    tester = SimpleUnitTester()
    print("Running Timer and SDD Tests...")
    for t in [test_timer_segments_and_summary, test_timer_clock_check_detects_lost_time,
              test_time_report_counts_overlaps_once, test_clock_offset_against_local_reference,
              test_list_timers_and_report_window, test_bridge_records_connector_messages,
              test_sdd_init_update_and_backups,
              test_sdd_record_and_status]:
        tester.run_test(_errors_as_failures(t))
    summary, ok = tester.get_summary()
    print(summary)
    return ok


if __name__ == "__main__":
    sys.exit(0 if run_timer_sdd_tests() else 1)
