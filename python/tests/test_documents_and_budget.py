"""Tests for OpenDocument support (odf, odf_sync) and task budgeting (budget).

Unit tests use the in-memory FakeClient from test_knowledge_base. Integration
tests run when QS_KB_TEST_PORT points at a disposable TissDB.
"""

import csv
import json
import os
import shutil
import sys
import tempfile
import zipfile

from quanta_synapse.knowledge_base import schema
from quanta_synapse.knowledge_base.budget import (
    BudgetError, calibration_report, estimate, format_duration, load_tasks, parse_duration,
    prioritize, task_actual_minutes)
from quanta_synapse.knowledge_base.odf import (
    ODFError, document_as_text, read_document, write_spreadsheet, write_text_document)
from quanta_synapse.knowledge_base.odf_sync import (
    DocumentImportError, export_briefing_odt, export_entries_ods, extract, import_document)
from quanta_synapse.knowledge_base.sql_script import load_script_file, run_script, validate_script
from tests.test_knowledge_base import (
    SimpleUnitTester, _errors_as_failures, _fake_kb, _raises, _real_kb)

TEMPLATES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                         "knowledge_base", "templates")
NSDECL = ('xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" '
          'xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" '
          'xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0" '
          'xmlns:draw="urn:oasis:names:tc:opendocument:xmlns:drawing:1.0" '
          'xmlns:presentation="urn:oasis:names:tc:opendocument:xmlns:presentation:1.0" '
          'xmlns:dc="http://purl.org/dc/elements/1.1/" '
          'xmlns:meta="urn:oasis:names:tc:opendocument:xmlns:meta:1.0" '
          'xmlns:manifest="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0"')
MT = {"odt": "application/vnd.oasis.opendocument.text",
      "ods": "application/vnd.oasis.opendocument.spreadsheet",
      "odp": "application/vnd.oasis.opendocument.presentation"}


class TempDir:
    def __enter__(self):
        self.path = tempfile.mkdtemp(prefix="kbdoc_")
        return self.path

    def __exit__(self, *exc):
        shutil.rmtree(self.path, ignore_errors=True)


def package(path, kind, body, meta="", encrypted=False, mimetype=True):
    content = f'<?xml version="1.0" encoding="UTF-8"?><office:document-content {NSDECL} office:version="1.3"><office:body>{body}</office:body></office:document-content>'
    enc = '<manifest:encryption-data/>' if encrypted else ''
    manifest = (f'<?xml version="1.0"?><manifest:manifest {NSDECL}><manifest:file-entry manifest:full-path="/" '
                f'manifest:media-type="{MT[kind]}"/><manifest:file-entry manifest:full-path="content.xml" '
                f'manifest:media-type="text/xml">{enc}</manifest:file-entry></manifest:manifest>')
    with zipfile.ZipFile(path, "w") as zf:
        if mimetype:
            zf.writestr(zipfile.ZipInfo("mimetype"), MT[kind], compress_type=zipfile.ZIP_STORED)
        zf.writestr("content.xml", content)
        zf.writestr("META-INF/manifest.xml", manifest)
        if meta:
            zf.writestr("meta.xml", f'<?xml version="1.0"?><office:document-meta {NSDECL}><office:meta>{meta}</office:meta></office:document-meta>')
    return path


# What LibreOffice Writer produces for a guidance document, including the
# parts that must not leak into extracted text.
WRITER_BODY = """<office:text>
<text:tracked-changes><text:changed-region text:id="ct1"><text:deletion><text:p>DELETED TEXT</text:p></text:deletion></text:changed-region></text:tracked-changes>
<text:table-of-content><text:index-body><text:p>Rules ....... 1</text:p></text:index-body></text:table-of-content>
<text:h text:outline-level="1">Introduction</text:h>
<text:p>Prose that is not guidance.</text:p>
<text:h text:outline-level="1">Rules</text:h>
<text:h text:outline-level="2">Never <text:span>force-push</text:span> to main</text:h>
<text:p>Open a pull request<text:change text:change-id="ct1"/> instead.<office:annotation><text:p>COMMENT</text:p></office:annotation></text:p>
<text:p>Tags: Git, review</text:p>
<text:p>Priority: 10</text:p>
<text:p>Key: no-force-push</text:p>
<text:soft-page-break/>
<text:list><text:list-item><text:p>first<text:note><text:note-body><text:p>FOOTNOTE</text:p></text:note-body></text:note></text:p>
<text:list><text:list-item><text:p>nested</text:p></text:list-item></text:list></text:list-item></text:list>
<text:h text:outline-level="1">Guidelines</text:h>
<text:section text:name="s1"><text:h text:outline-level="2">Format code</text:h>
<text:p>Use<text:s text:c="3"/>spaces,<text:tab/>tabs<text:line-break/>and   collapsed  xml.</text:p>
<table:table table:name="T"><table:table-row><table:table-cell><text:p>a</text:p></table:table-cell><table:table-cell><text:p>b</text:p></table:table-cell></table:table-row></table:table>
<text:p>Scope: quanta_tissu</text:p></text:section>
</office:text>"""

CALC_BODY = """<office:spreadsheet><table:table table:name="entries">
<table:table-column table:number-columns-repeated="1024"/>
<table:table-header-rows><table:table-row>
<table:table-cell office:value-type="string"><text:p>kind</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>title</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>priority</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>tags</text:p></table:table-cell>
<table:table-cell table:number-columns-repeated="1020"/></table:table-row></table:table-header-rows>
<table:table-row>
<table:table-cell office:value-type="string"><text:p>Rule</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>Pin versions</text:p></table:table-cell>
<table:table-cell office:value-type="float" office:value="8"><text:p>8.00</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>deps</text:p></table:table-cell>
<table:table-cell table:number-columns-repeated="1020"/></table:table-row>
<table:table-row table:number-rows-repeated="2"><table:table-cell table:number-columns-repeated="1024"/></table:table-row>
<table:table-row>
<table:table-cell office:value-type="string"><text:p>guideline</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>Two</text:p><text:p>lines</text:p></table:table-cell>
<table:covered-table-cell/>
<table:table-cell table:number-columns-repeated="2" office:value-type="string"><text:p>x</text:p></table:table-cell>
</table:table-row>
<table:table-row table:number-rows-repeated="1048570"><table:table-cell table:number-columns-repeated="1024"/></table:table-row>
</table:table>
<table:table table:name="values"><table:table-row>
<table:table-cell office:value-type="percentage" office:value="0.12"><text:p>12%</text:p></table:table-cell>
<table:table-cell office:value-type="currency" office:value="1234.5"><text:p>1.234,50 EUR</text:p></table:table-cell>
<table:table-cell office:value-type="date" office:date-value="2026-12-11"><text:p>11/12/26</text:p></table:table-cell>
<table:table-cell office:value-type="boolean" office:boolean-value="true"><text:p>TRUE</text:p></table:table-cell>
<table:table-cell office:value-type="time" office:time-value="PT01H30M00S"><text:p>01:30</text:p></table:table-cell>
</table:table-row></table:table>
<table:table table:name="projects"><table:table-row>
<table:table-cell office:value-type="string"><text:p>name</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>test_cmd</text:p></table:table-cell></table:table-row>
<table:table-row><table:table-cell office:value-type="string"><text:p>demo_proj</text:p></table:table-cell>
<table:table-cell office:value-type="string"><text:p>make test</text:p></table:table-cell></table:table-row>
</table:table></office:spreadsheet>"""


# ------------------------------------------------------------- ODF reading
def test_odf_writer_document_like_libreoffice():
    with TempDir() as d:
        path = package(os.path.join(d, "g.odt"), "odt", WRITER_BODY,
                       meta="<dc:title>Guide</dc:title><meta:keyword>kb</meta:keyword>")
        doc = read_document(path)
    assert doc["kind"] == "text"
    assert doc["meta"] == {"title": "Guide", "keywords": ["kb"]}
    text = document_as_text(doc)
    for leaked in ("DELETED TEXT", "COMMENT", "FOOTNOTE", "......."):
        assert leaked not in text, leaked
    blocks = doc["blocks"]
    assert {"type": "heading", "level": 2, "text": "Never force-push to main"} in blocks
    assert {"type": "paragraph", "text": "Open a pull request instead."} in blocks
    assert {"type": "list_item", "level": 2, "text": "nested"} in blocks
    assert {"type": "paragraph", "text": "Use   spaces,\ttabs\nand collapsed xml."} in blocks
    assert {"type": "table", "rows": [["a", "b"]]} in blocks


def test_odf_calc_sheet_like_libreoffice():
    with TempDir() as d:
        doc = read_document(package(os.path.join(d, "s.ods"), "ods", CALC_BODY))
    entries, values, projects = doc["sheets"]
    rows = entries["rows"]
    assert len(rows) == 5, len(rows)              # header, row, 2 empty rows, row; padding dropped
    assert rows[0] == ["kind", "title", "priority", "tags"]
    assert rows[1] == ["Rule", "Pin versions", 8.0, "deps"]    # typed value, not "8.00"
    assert rows[2] == [] and rows[3] == []
    assert rows[4] == ["guideline", "Two\nlines", None, "x", "x"]  # covered cell keeps its position
    assert values["rows"] == [[0.12, 1234.5, "2026-12-11", True, "PT01H30M00S"]]
    assert projects["rows"][1] == ["demo_proj", "make test"]


def test_odf_flat_files_and_presentations():
    with TempDir() as d:
        flat = os.path.join(d, "f.fodt")
        with open(flat, "w", encoding="utf-8") as f:
            f.write(f'<?xml version="1.0"?><office:document {NSDECL} office:mimetype="{MT["odt"]}" '
                    f'office:version="1.3"><office:meta><dc:title>Flat</dc:title></office:meta>'
                    f'<office:body><office:text><text:h text:outline-level="1">Flat heading</text:h>'
                    f'</office:text></office:body></office:document>')
        doc = read_document(flat)
        assert doc["meta"]["title"] == "Flat"
        assert doc["blocks"] == [{"type": "heading", "level": 1, "text": "Flat heading"}]
        odp = package(os.path.join(d, "p.odp"), "odp",
                      '<office:presentation><draw:page draw:name="Intro"><draw:frame><draw:text-box>'
                      '<text:p>Slide text</text:p></draw:text-box></draw:frame><presentation:notes>'
                      '<draw:frame><draw:text-box><text:p>NOTES</text:p></draw:text-box></draw:frame>'
                      '</presentation:notes></draw:page></office:presentation>')
        pages = read_document(odp)["pages"]
        assert pages == [{"name": "Intro", "texts": ["Slide text"]}]


def test_odf_rejects_unsafe_or_unreadable_files():
    with TempDir() as d:
        bad = os.path.join(d, "x.odt")
        with zipfile.ZipFile(bad, "w") as zf:
            zf.writestr("mimetype", MT["odt"])
            zf.writestr("content.xml", '<?xml version="1.0"?><!DOCTYPE x [<!ENTITY a "aaaa">]><x>&a;</x>')
        assert _raises(ODFError, lambda: read_document(bad))
        enc = package(os.path.join(d, "e.odt"), "odt", "<office:text/>", encrypted=True)
        try:
            read_document(enc)
            raise AssertionError("encrypted document was read")
        except ODFError as e:
            assert "password" in str(e)
        notzip = os.path.join(d, "n.odt")
        with open(notzip, "wb") as f:
            f.write(b"PK\x03\x04garbage")
        assert _raises(ODFError, lambda: read_document(notzip))
        huge = package(os.path.join(d, "h.ods"), "ods",
                       '<office:spreadsheet><table:table table:name="t"><table:table-row '
                       'table:number-rows-repeated="5000000"><table:table-cell office:value-type="string">'
                       '<text:p>x</text:p></table:table-cell></table:table-row></table:table></office:spreadsheet>')
        assert _raises(ODFError, lambda: read_document(huge))
        assert _raises(ODFError, lambda: read_document(os.path.join(d, "missing.odt")))


def test_odf_writer_round_trip_and_package_layout():
    with TempDir() as d:
        odt = os.path.join(d, "w.odt")
        texts = ["  leading", "a  b\tc\nd", "<&> 'quotes' \"dq\" ünï", "trailing  "]
        write_text_document(odt, [{"type": "heading", "level": 2, "text": "H"}]
                            + [{"type": "paragraph", "text": t} for t in texts]
                            + [{"type": "list", "items": ["i1", "i2"]}], title="T")
        with zipfile.ZipFile(odt) as zf:
            first = zf.infolist()[0]
            assert first.filename == "mimetype" and first.compress_type == zipfile.ZIP_STORED
            assert "META-INF/manifest.xml" in zf.namelist()
        doc = read_document(odt)
        assert doc["meta"]["title"] == "T"
        assert [b["text"] for b in doc["blocks"] if b["type"] == "paragraph"] == texts
        assert [b["text"] for b in doc["blocks"] if b["type"] == "list_item"] == ["i1", "i2"]
        ods = os.path.join(d, "w.ods")
        write_spreadsheet(ods, [("A", [["s", 1, 2.5, True, None, "x\ny"], []]), ("B", [])])
        sheets = read_document(ods)["sheets"]
        assert sheets[0]["rows"] == [["s", 1.0, 2.5, True, None, "x\ny"]]
        assert sheets[1] == {"name": "B", "rows": []}


# ------------------------------------------------------------ ODF syncing
def _write_guide(path, rules, guidelines=()):
    blocks = [{"type": "heading", "level": 1, "text": "Notes"}, {"type": "paragraph", "text": "Ignored."},
              {"type": "heading", "level": 1, "text": "Rules"}]
    for title, body in rules:
        blocks += [{"type": "heading", "level": 2, "text": title}]
        blocks += [{"type": "paragraph", "text": line} for line in body]
    if guidelines:
        blocks.append({"type": "heading", "level": 1, "text": "guideline"})
        for title, body in guidelines:
            blocks += [{"type": "heading", "level": 2, "text": title}]
            blocks += [{"type": "paragraph", "text": line} for line in body]
    write_text_document(path, blocks)


def test_odf_extract_conventions():
    with TempDir() as d:
        path = package(os.path.join(d, "g.odt"), "odt", WRITER_BODY)
        entries, projects = extract(path)
    assert projects == []
    assert [(e["kind"], e["title"]) for e in entries] == [("rule", "Never force-push to main"),
                                                          ("guideline", "Format code")]
    rule, guide = entries
    assert rule["tags"] == ["git", "review"] and rule["priority"] == 10 and rule["key"] == "no-force-push"
    assert rule["body"] == "Open a pull request instead.\n- first\n  - nested"
    assert guide["scope"] == "quanta_tissu" and "| a | b |" in guide["body"]


def test_odf_import_lifecycle_fake():
    kb = _fake_kb()
    with TempDir() as d:
        path = os.path.join(d, "team-rules.odt")
        _write_guide(path, [("Rule A", ["Body A", "Key: rule-a"]), ("Rule B", ["Body B"])],
                     [("Guide C", ["Body C", "Priority: 3", "Tags: style"])])
        r = import_document(kb, path, dry_run=True)
        assert len(r["added"]) == 3 and not kb.find_entries(text="Body A")   # dry run writes nothing
        r = import_document(kb, path)
        assert len(r["added"]) == 3
        a = kb.find_entries(text="Body A")[0]
        assert a["source_doc"] == "team-rules.odt" and a["source_key"] == "rule-a"
        c = kb.find_entries(text="Body C")[0]
        assert c["kind"] == "guideline" and c["priority"] == 3 and c["tags"] == ["style"]

        r = import_document(kb, path)
        assert len(r["unchanged"]) == 3 and not r["added"] and not r["updated"]

        # retitle A (stable key), change B's body, remove C
        _write_guide(path, [("Rule A renamed", ["Body A", "Key: rule-a"]), ("Rule B", ["Body B v2"])])
        r = import_document(kb, path)
        assert r["updated"] == ["rule: Rule A renamed", "rule: Rule B"], r
        assert r["deprecated"] == ["guideline: Guide C"]
        assert kb.get_entry(a["id"])["title"] == "Rule A renamed"
        assert kb.get_entry(c["id"])["status"] == "deprecated"

        # C comes back -> reactivated, same entry
        _write_guide(path, [("Rule A renamed", ["Body A", "Key: rule-a"]), ("Rule B", ["Body B v2"])],
                     [("Guide C", ["Body C", "Priority: 3", "Tags: style"])])
        r = import_document(kb, path)
        assert r["reactivated"] == ["guideline: Guide C"] and kb.get_entry(c["id"])["status"] == "active"

        # an edit in the knowledge base is a conflict; force overrides it
        kb.update_entry(a["id"], body="edited in KB")
        _write_guide(path, [("Rule A renamed", ["Body A changed", "Key: rule-a"]), ("Rule B", ["Body B v2"])],
                     [("Guide C", ["Body C", "Priority: 3", "Tags: style"])])
        r = import_document(kb, path)
        assert len(r["conflicts"]) == 1 and kb.get_entry(a["id"])["body"] == "edited in KB"
        r = import_document(kb, path, force=True)
        assert kb.get_entry(a["id"])["body"] == "Body A changed"

        # duplicate keys and bad priorities are rejected before anything changes
        _write_guide(path, [("Same", ["x"]), ("Same", ["y"])])
        assert _raises(DocumentImportError, lambda: import_document(kb, path))
        _write_guide(path, [("P", ["Priority: 11"])])
        assert _raises(DocumentImportError, lambda: import_document(kb, path))


def test_odf_spreadsheet_import_and_round_trip_fake():
    kb = _fake_kb()
    with TempDir() as d:
        src = package(os.path.join(d, "kb.ods"), "ods", CALC_BODY)
        r = import_document(kb, src)
        assert sorted(r["added"]) == ["guideline: Two\nlines", "rule: Pin versions"]
        assert r["projects"] == ["demo_proj"] and kb.get_project("demo_proj")["test_cmd"] == "make test"
        pin = kb.find_entries(text="Pin versions")[0]
        assert pin["priority"] == 8 and pin["tags"] == ["deps"]

        exported = os.path.join(d, "export.ods")
        assert export_entries_ods(kb, exported) == 2
        r = import_document(kb, exported)
        assert len(r["unchanged"]) == 2 and not r["added"] and not r["deprecated"], r

        # edit a cell in the exported sheet -> updates that entry by id
        sheets = read_document(exported)["sheets"]
        rows = sheets[0]["rows"]
        header = rows[0]
        for row in rows[1:]:
            if row[header.index("id")] == pin["id"]:
                row[header.index("priority")] = 9.0
        write_spreadsheet(exported, [("entries", rows)])
        r = import_document(kb, exported)
        assert r["updated"] == ["rule: Pin versions"] and kb.get_entry(pin["id"])["priority"] == 9
        # the sheet still carries the old version -> a second import is a conflict
        kb.update_entry(pin["id"], body="changed since export")
        r = import_document(kb, exported)
        assert len(r["conflicts"]) == 1

        bad = os.path.join(d, "bad.ods")
        write_spreadsheet(bad, [("entries", [["kind", "title"], ["law", "x"]])])
        assert _raises(DocumentImportError, lambda: import_document(kb, bad))


def test_odf_briefing_export_fake():
    kb = _fake_kb()
    kb.register_project("demo", test_cmd="make test")
    kb.add_entry("rule", "Always test", body="Para one.\n\nPara two.", scope="demo")
    with TempDir() as d:
        out = os.path.join(d, "b.odt")
        export_briefing_odt(kb, out, "demo")
        blocks = read_document(out)["blocks"]
    assert blocks[0] == {"type": "heading", "level": 1, "text": "Knowledge base briefing: demo"}
    assert {"type": "heading", "level": 3, "text": "Always test (demo)"} in blocks
    assert {"type": "paragraph", "text": "Para two."} in blocks
    assert {"type": "list_item", "level": 1, "text": "Test: make test"} in blocks


# --------------------------------------------------------------- budgeting
def _budget_kb():
    """Fake knowledge base with the task_budgeting template's sizes and factors."""
    kb = _fake_kb()
    with open(os.path.join(TEMPLATES, "task_budgeting", "template.json"), encoding="utf-8") as f:
        spec = json.load(f)
    for coll in ("kb_budget_sizes", "kb_budget_factors"):
        kb.client.create_collection(coll)
        for i, row in enumerate(spec["collections"][coll], 1):
            kb.client.put(coll, f"{coll}-{i}", dict(row, sort_order=i))
    return kb


def test_budget_durations():
    assert parse_duration("90") == 90 and parse_duration("1.5h") == 90 and parse_duration("2d") == 960
    assert parse_duration("45 min") == 45
    assert _raises(BudgetError, lambda: parse_duration("soon"))
    assert format_duration(45) == "45m" and format_duration(90) == "1.5h" and format_duration(120) == "2h"
    assert format_duration(1920) == "4d"
    assert task_actual_minutes({"actual_minutes": 30}) == 30
    assert task_actual_minutes({"started_at": "2026-12-11T10:00:00Z", "completed_at": "2026-12-11T11:30:00Z"}) == 90
    assert task_actual_minutes({"completed_at": "2026-12-11T11:30:00Z"}) is None


def test_budget_estimate():
    kb = _budget_kb()
    e = estimate(kb, size="M")
    assert (e["low"], e["expected"], e["high"], e["size"]) == (60, 150, 240, "M")
    e = estimate(kb, size="m", factors=["unfamiliar_codebase", "no_tests"])
    assert e["factor"] == 2.1 and e["expected"] == 315 and e["size"] == "L"
    e = estimate(kb, three_point=(30, 60, 180))
    assert e["expected"] == 75 and e["low"] == 30 and e["high"] == 180
    e = estimate(kb, size="S", factors=["unfamiliar_codebase", "unclear_requirements", "concurrency"])
    assert any("spike or split" in w for w in e["warnings"])
    assert any("Split before starting" in w for w in estimate(kb, size="XL")["warnings"])
    assert _raises(BudgetError, lambda: estimate(kb, size="M", factors=["vibes"]))
    assert _raises(BudgetError, lambda: estimate(kb, size="Q"))
    assert _raises(BudgetError, lambda: estimate(kb))
    assert _raises(BudgetError, lambda: estimate(kb, three_point=(60, 30, 90)))
    assert _raises(BudgetError, lambda: estimate(_fake_kb(), size="M"))  # template not installed


def test_budget_calibration():
    kb = _budget_kb()
    for i, (est, act) in enumerate([(60, 90), (60, 120), (100, 150), (30, 45), (40, 60), (50, 40)]):
        kb.record_task("proj", f"t{i}", "s", size="S", estimate_minutes=est, actual_minutes=act)
    kb.record_task("proj", "no estimate", "s", actual_minutes=10)
    e = estimate(kb, size="M", project="proj")
    assert e["calibration"]["samples"] == 6 and e["calibration"]["ratio"] == 1.5
    assert e["expected"] == 225 and "calibrated x1.5 from 6 tasks" in e["summary"]
    assert estimate(kb, size="M", project="proj", calibrate=False)["expected"] == 150
    report = calibration_report(kb, "proj")
    assert report[0]["size"] == "S" and report[0]["tasks"] == 6 and report[0]["median_ratio"] == 1.5
    assert _raises(ValueError, lambda: kb.record_task("p", "t", "s", estimate_minutes=-5))

    # An agent that works much faster is calibrated on its own history, and an
    # extreme ratio is no longer hidden by a narrow clamp.
    for i in range(5):
        kb.record_task("proj", f"a{i}", "s", agent="fast-agent", size="M",
                       estimate_minutes=100, actual_minutes=4)
    fast = estimate(kb, size="M", project="proj", agent="fast-agent")
    assert fast["calibration"]["ratio"] == 0.04 and fast["expected"] == 6, fast
    assert "agent fast-agent on proj" in fast["summary"]
    human = estimate(kb, size="M", project="proj", agent="someone-new")  # no own history
    assert human["calibration"]["scope"] == "proj"
    assert calibration_report(kb, "proj", agent="fast-agent")[0]["median_ratio"] == 0.04


def test_budget_prioritize():
    tasks = [
        {"id": "docs", "title": "Docs", "value": 3, "estimate_minutes": 60},
        {"id": "fix", "title": "Fix crash", "value": 9, "urgency": 5, "estimate_minutes": 120},
        {"id": "quick", "title": "Quick win", "value": 6, "estimate_minutes": 15},
        {"id": "base", "title": "Refactor", "value": 2, "estimate_minutes": 60},
        {"id": "feat", "title": "Feature", "value": 8, "estimate_minutes": 180, "depends_on": "base"},
    ]
    plan = prioritize(tasks)
    order = [t["id"] for t in plan]
    assert order[0] == "quick"                        # 6 / 0.25h
    assert order.index("base") < order.index("feat")  # dependency first
    assert next(t for t in plan if t["id"] == "base")["unblocks"] == 1
    plan = prioritize(tasks, budget_minutes=200)
    status = {t["id"]: t["status"] for t in plan}
    assert status["quick"] == "scheduled" and status["fix"] == "scheduled"
    assert status["feat"] == "deferred"
    assert sum(t["minutes"] for t in plan if t["status"] == "scheduled") <= 200
    # a deferred task defers its dependants
    plan = prioritize([{"id": "a", "estimate_minutes": 300, "value": 10},
                       {"id": "b", "estimate_minutes": 10, "depends_on": ["a"]}], budget_minutes=60)
    assert [t["reason"].startswith(p) for t, p in zip(plan, ["needs", "depends on deferred"])] == [True, True]
    sizes = {"S": {"typical_minutes": 40}}
    assert prioritize([{"id": "x", "size": "s"}], sizes=sizes)[0]["minutes"] == 40
    assert _raises(BudgetError, lambda: prioritize([{"id": "x"}]))
    assert _raises(BudgetError, lambda: prioritize([{"id": "x", "minutes": 5, "depends_on": "y"}]))
    assert _raises(BudgetError, lambda: prioritize([{"id": "x", "minutes": 5, "depends_on": "y"},
                                                    {"id": "y", "minutes": 5, "depends_on": "x"}]))
    assert _raises(BudgetError, lambda: prioritize([{"id": "x", "minutes": 5, "value": 99}]))


def test_budget_task_files():
    rows = [{"id": "a", "title": "A", "value": 5, "estimate_minutes": 30},
            {"id": "b", "title": "B", "value": 9, "estimate_minutes": 30, "depends_on": "a"}]
    with TempDir() as d:
        js = os.path.join(d, "t.json")
        with open(js, "w") as f:
            json.dump({"tasks": rows}, f)
        cs = os.path.join(d, "t.csv")
        with open(cs, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=["id", "title", "value", "estimate_minutes", "depends_on"])
            w.writeheader()
            w.writerows(rows)
        od = os.path.join(d, "t.ods")
        write_spreadsheet(od, [("tasks", [["id", "title", "value", "estimate_minutes", "depends_on"],
                                          [1, "A", 5, 30, None], [2, "B", 9, 30, 1]])])
        for path in (js, cs, od):
            plan = prioritize(load_tasks(path))
            assert [t["title"] for t in plan] == ["A", "B"], path
        assert _raises(BudgetError, lambda: load_tasks(os.path.join(d, "t.txt")))


def test_new_templates_generated_and_valid():
    import subprocess
    proc = subprocess.run([sys.executable, os.path.join(TEMPLATES, "build_json_templates.py"), "--check"],
                          capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    for name in ("odf_documents", "task_budgeting", "mobile_apps"):
        sc = load_script_file(os.path.join(TEMPLATES, name, f"{name}.tissql"))
        assert validate_script(sc) and sc.template == name


def test_mobile_build_number_snippet():
    import subprocess
    script = os.path.join(TEMPLATES, "mobile_apps", "snippets", "bump_build_number.py")
    files = {"build.gradle.kts": "android {\n    defaultConfig {\n        versionCode = 41\n    }\n}\n",
             "build.gradle": "android { defaultConfig { versionCode 7 } }\n",
             "pubspec.yaml": "name: app\nversion: 1.4.0+40\n",
             "project.pbxproj": "CURRENT_PROJECT_VERSION = 39;\nCURRENT_PROJECT_VERSION = 39;\n",
             "Info.plist": "<key>CFBundleVersion</key>\n<string>41</string>\n"}

    def bump(*args):
        return subprocess.run([sys.executable, script, *args], capture_output=True, text=True, cwd=d)
    with TempDir() as d:
        for name, text in files.items():
            with open(os.path.join(d, name), "w") as f:
                f.write(text)
        assert bump("--check", *files).returncode == 1                    # numbers differ
        assert bump(*files).returncode == 0 and bump("--check", *files).returncode == 0
        texts = {n: open(os.path.join(d, n)).read() for n in files}
        assert "versionCode = 42" in texts["build.gradle.kts"] and "versionCode 42" in texts["build.gradle"]
        assert "version: 1.4.0+42" in texts["pubspec.yaml"] and texts["project.pbxproj"].count("= 42;") == 2
        assert "<string>42</string>" in texts["Info.plist"]
        assert bump("--set", "42", "pubspec.yaml").returncode == 1        # not higher: stores reject it
        with open(os.path.join(d, "none.txt"), "w") as f:
            f.write("nothing\n")
        assert bump("none.txt").returncode == 1


# -------------------------------------------------------------- integration
def test_integration_documents_and_budget():
    kb = _real_kb()
    for name in ("odf_documents", "task_budgeting"):
        run_script(kb, load_script_file(os.path.join(TEMPLATES, name, f"{name}.tissql")),
                   force=True, log=lambda *_: None)
    assert len(kb.client.select("kb_budget_sizes")) == 5
    run_script(kb, load_script_file(os.path.join(TEMPLATES, "mobile_apps", "mobile_apps.tissql")),
               force=True, log=lambda *_: None)
    assert {r["platform"] for r in kb.client.select("kb_mobile_platforms")} == {"android", "ios", "flutter",
                                                                                "react-native"}
    budget_factors = {r["factor"]: r["template"] for r in kb.client.select("kb_budget_factors")}
    assert budget_factors["mobile_device_matrix"] == "mobile_apps"       # shares the budgeting collection
    assert budget_factors["template_available"] == "task_budgeting"
    assert estimate(kb, size="M", factors=["mobile_device_matrix"])["expected"] > estimate(kb, size="M")["expected"]
    assert kb.client.select("kb_odf_recipes", {"recipe": "extract-text"})[0]["code"].startswith("#!/usr/bin/env python3")
    with TempDir() as d:
        guide = os.path.join(d, "integration-guide.odt")
        _write_guide(guide, [("Integration rule", ["Real server body", "Tags: integration"])])
        assert len(import_document(kb, guide)["added"]) == 1
        assert len(import_document(kb, guide)["unchanged"]) == 1
        exported = os.path.join(d, "all.ods")
        export_entries_ods(kb, exported)
        r = import_document(kb, exported)
        assert not r["added"] and not r["updated"] and not r["conflicts"], r
    e = estimate(kb, size="L", factors=["template_available"])
    assert e["expected"] == 480 and e["size"] == "L"


def run_document_budget_tests():
    tester = SimpleUnitTester()
    print("Running Document and Budget Tests...")
    tests = [test_odf_writer_document_like_libreoffice, test_odf_calc_sheet_like_libreoffice,
             test_odf_flat_files_and_presentations, test_odf_rejects_unsafe_or_unreadable_files,
             test_odf_writer_round_trip_and_package_layout, test_odf_extract_conventions,
             test_odf_import_lifecycle_fake, test_odf_spreadsheet_import_and_round_trip_fake,
             test_odf_briefing_export_fake, test_budget_durations, test_budget_estimate,
             test_budget_calibration, test_budget_prioritize, test_budget_task_files,
             test_new_templates_generated_and_valid, test_mobile_build_number_snippet]
    if os.environ.get("QS_KB_TEST_PORT"):
        tests.append(test_integration_documents_and_budget)
    for t in tests:
        tester.run_test(_errors_as_failures(t))
    summary, ok = tester.get_summary()
    print(summary)
    return ok


if __name__ == "__main__":
    sys.exit(0 if run_document_budget_tests() else 1)
