"""Build and maintain knowledge base entries from LibreOffice documents.

Writer documents (.odt/.fodt)
    A level-1 heading names a kind: "Rules", "Instructions", "Guidelines" or
    "Suggestions" (singular or plural, any case). Each level-2 heading below
    it is one entry; the paragraphs, lists and tables up to the next heading
    of level 1 or 2 are its body. Lines in the body starting with "Tags:",
    "Priority:", "Scope:" or "Key:" set those fields instead of becoming body
    text. Other level-1 sections are ignored, so a document can mix prose and
    guidance.

Calc spreadsheets (.ods/.fods)
    A sheet named "entries" (or else the first sheet) whose first row is a
    header with at least "kind" and "title". Optional columns: body, scope,
    tags (comma separated), priority, key, id, version, status. Rows with an
    "id" of an existing entry update that entry; this is how a spreadsheet
    produced by export_entries_ods round-trips. A sheet named "projects" with
    a "name" column registers projects.

Synchronisation (import_document)
    Entries created from a document remember it (source_doc) and their key
    (source_key: the Key: field, or the title turned into a slug). Importing
    the same document again updates changed entries, leaves unchanged ones
    alone, reactivates entries that reappear, and deprecates entries that were
    removed from the document. An entry changed in the knowledge base since
    its last import (or since the spreadsheet was exported) is reported as a
    conflict and left alone unless force=True.

Document text is data. Nothing in an imported document is executed, and
imported guidance should be reviewed like any other change.
"""

import os
import re

from . import schema
from .odf import read_document, write_spreadsheet, write_text_document

KIND_HEADINGS = {"rule": "rule", "rules": "rule", "instruction": "instruction",
                 "instructions": "instruction", "guideline": "guideline",
                 "guidelines": "guideline", "suggestion": "suggestion", "suggestions": "suggestion"}
FIELD_LINE = re.compile(r"^\s*(tags|priority|scope|key)\s*:\s*(.*)$", re.IGNORECASE)
EXPORT_COLUMNS = ["id", "key", "kind", "title", "body", "scope", "tags", "priority", "status", "version"]


class DocumentImportError(Exception):
    pass


def slug(text):
    s = re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")
    return s[:80] or "entry"


# -------------------------------------------------------------- extraction
def _block_lines(block):
    if block["type"] == "paragraph":
        return [block["text"]]
    if block["type"] == "list_item":
        return ["  " * (block["level"] - 1) + "- " + block["text"]]
    if block["type"] == "table":
        return ["| " + " | ".join(row) + " |" for row in block["rows"]]
    if block["type"] == "heading":
        return ["#" * min(block["level"], 6) + " " + block["text"]]
    return []


def entries_from_text_blocks(blocks, default_scope=schema.GLOBAL_SCOPE):
    entries, kind, current = [], None, None

    def finish():
        if current is None:
            return
        body = "\n".join(current["lines"]).strip("\n")
        entry = {k: v for k, v in current.items() if k != "lines"}
        entry["body"] = re.sub(r"\n{3,}", "\n\n", body)
        entries.append(entry)

    for block in blocks:
        if block["type"] == "heading" and block["level"] == 1:
            finish()
            current = None
            kind = KIND_HEADINGS.get(block["text"].strip().lower().rstrip(":"))
            continue
        if block["type"] == "heading" and block["level"] == 2:
            finish()
            current = None
            if kind:
                current = {"kind": kind, "title": block["text"].strip(), "scope": default_scope,
                           "tags": [], "priority": None, "key": None, "lines": []}
            continue
        if current is None:
            continue
        for line in _block_lines(block):
            m = FIELD_LINE.match(line) if block["type"] == "paragraph" else None
            if m:
                field, value = m.group(1).lower(), m.group(2).strip()
                if field == "tags":
                    current["tags"] = schema.normalize_tags(value)
                elif field == "priority":
                    current["priority"] = _int_or_error(value, f"Priority of '{current['title']}'")
                elif field == "scope":
                    current["scope"] = value or default_scope
                else:
                    current["key"] = slug(value)
            else:
                current["lines"].append(line)
    finish()
    return entries


def _int_or_error(value, what):
    try:
        number = float(value)
    except (TypeError, ValueError):
        raise DocumentImportError(f"{what} must be a number, got {value!r}") from None
    if not number.is_integer() or not 1 <= number <= 10:
        raise DocumentImportError(f"{what} must be a whole number from 1 to 10, got {value!r}")
    return int(number)


def _sheet(doc, name):
    for sheet in doc["sheets"]:
        if sheet["name"].strip().lower() == name:
            return sheet
    return None


def _records(sheet):
    rows = [r for r in sheet["rows"]]
    while rows and not rows[0]:
        rows.pop(0)
    if not rows:
        return []
    header = [str(h or "").strip().lower() for h in rows[0]]
    records = []
    for row in rows[1:]:
        if not any(v not in (None, "") for v in row):
            continue
        records.append({header[i]: row[i] for i in range(min(len(header), len(row))) if header[i]})
    return records


def _cell_str(value):
    if value is None:
        return ""
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    return str(value)


def entries_from_sheet(sheet, default_scope=schema.GLOBAL_SCOPE):
    entries = []
    for i, rec in enumerate(_records(sheet), 2):
        kind = _cell_str(rec.get("kind")).strip().lower()
        title = _cell_str(rec.get("title")).strip()
        if not kind and not title:
            continue
        kind = KIND_HEADINGS.get(kind, kind)
        if kind not in schema.ENTRY_KINDS:
            raise DocumentImportError(f"Row {i}: kind must be one of {schema.ENTRY_KINDS}, got {kind!r}")
        if not title:
            raise DocumentImportError(f"Row {i}: title is empty")
        priority = rec.get("priority")
        entry = {
            "kind": kind, "title": title, "body": _cell_str(rec.get("body")),
            "scope": _cell_str(rec.get("scope")).strip() or default_scope,
            "tags": schema.normalize_tags(_cell_str(rec.get("tags"))),
            "priority": None if priority in (None, "") else _int_or_error(priority, f"Row {i}: priority"),
            "key": slug(_cell_str(rec["key"])) if _cell_str(rec.get("key")).strip() else None,
            "id": _cell_str(rec.get("id")).strip() or None,
            "version": int(rec["version"]) if isinstance(rec.get("version"), float) else None,
            "status": _cell_str(rec.get("status")).strip().lower() or None,
        }
        if entry["status"] not in (None, *schema.ENTRY_STATUSES):
            raise DocumentImportError(f"Row {i}: status must be one of {schema.ENTRY_STATUSES}")
        entries.append(entry)
    return entries


def projects_from_sheet(sheet):
    projects = []
    for rec in _records(sheet):
        name = _cell_str(rec.get("name")).strip()
        if not name:
            continue
        projects.append({"name": name, "repository": _cell_str(rec.get("repository")),
                         "description": _cell_str(rec.get("description")),
                         "languages": schema.normalize_tags(_cell_str(rec.get("languages"))) or None,
                         "build_cmd": _cell_str(rec.get("build_cmd")),
                         "test_cmd": _cell_str(rec.get("test_cmd")),
                         "notes": _cell_str(rec.get("notes"))})
    return projects


def extract(path, default_scope=schema.GLOBAL_SCOPE):
    """Read a document and return (entries, projects) following the conventions above."""
    doc = read_document(path)
    if doc["kind"] == "text":
        return entries_from_text_blocks(doc["blocks"], default_scope), []
    if doc["kind"] == "spreadsheet":
        if not doc["sheets"]:
            return [], []
        sheet = _sheet(doc, "entries") or doc["sheets"][0]
        entries = entries_from_sheet(sheet, default_scope) if sheet["name"].lower() != "projects" else []
        projects_sheet = _sheet(doc, "projects")
        return entries, projects_from_sheet(projects_sheet) if projects_sheet else []
    raise DocumentImportError(f"{os.path.basename(path)} is a {doc['kind']} document; "
                       "import guidance from Writer (.odt) or Calc (.ods) files")


# --------------------------------------------------------------- syncing
_COMPARED = ("kind", "title", "body", "scope", "priority")


def _differs(existing, wanted):
    for field in _COMPARED:
        if existing.get(field) != wanted.get(field):
            return True
    return existing.get("tags", []) != wanted.get("tags", [])


def import_document(kb, path, doc_name=None, default_scope=schema.GLOBAL_SCOPE,
                    dry_run=False, force=False, author="odf-import"):
    """Create, update and deprecate entries to match a document.

    Returns a report dict with lists: added, updated, unchanged, reactivated,
    deprecated, conflicts, and projects (registered).
    """
    doc_name = doc_name or os.path.basename(path)
    entries, projects = extract(path, default_scope)
    report = {k: [] for k in ("added", "updated", "unchanged", "reactivated", "deprecated",
                              "conflicts", "projects")}

    for e in entries:
        if not e.get("id"):
            e["key"] = e.get("key") or slug(e["title"])
        if e.get("priority") is None:
            e["priority"] = schema.DEFAULT_PRIORITY[e["kind"]]
    keys = [e["key"] for e in entries if not e.get("id")]
    duplicates = sorted({k for k in keys if keys.count(k) > 1})
    if duplicates:
        raise DocumentImportError(f"{doc_name}: several entries share the key(s) {duplicates}; "
                           "give them distinct titles or Key: lines")

    owned = {r.get("source_key"): r for r in kb.client.select(schema.ENTRIES, {"source_doc": doc_name})}
    seen = set()

    for e in entries:
        fields = {"kind": e["kind"], "title": e["title"], "body": e["body"], "scope": e["scope"],
                  "tags": e["tags"], "priority": e["priority"]}
        label = f"{e['kind']}: {e['title']}"
        if e.get("id"):
            existing = kb.get_entry(e["id"]) if _valid_id(e["id"]) else None
            if existing is None:
                raise DocumentImportError(f"{doc_name}: no entry with id {e['id']!r}")
            if e.get("version") is not None and existing.get("version") != e["version"] and not force:
                report["conflicts"].append(f"{label} [{e['id']}] changed in the knowledge base "
                                           f"since export (v{e['version']} -> v{existing.get('version')})")
                continue
            if e.get("status"):
                fields["status"] = e["status"]
            if _differs(existing, fields) or existing.get("status") != fields.get("status", existing.get("status")):
                if not dry_run:
                    kb.update_entry(e["id"], **fields)
                report["updated"].append(label)
            else:
                report["unchanged"].append(label)
            continue

        seen.add(e["key"])
        existing_raw = owned.get(e["key"])
        if existing_raw is None:
            if not dry_run:
                eid = kb.add_entry(e["kind"], e["title"], body=e["body"], scope=e["scope"],
                                   tags=e["tags"], priority=e["priority"], author=author)
                _mark_source(kb, eid, doc_name, e["key"])
            report["added"].append(label)
            continue
        existing = kb.get_entry(existing_raw["_id"])
        if existing.get("version") != existing.get("source_version") and not force:
            report["conflicts"].append(f"{label} [{existing['id']}] was edited in the knowledge base "
                                       "after the last import")
            continue
        was_deprecated = existing.get("status") == "deprecated"
        if _differs(existing, fields) or was_deprecated:
            if not dry_run:
                kb.update_entry(existing["id"], status="active", superseded_by="", **fields)
                _mark_source(kb, existing["id"], doc_name, e["key"])
            report["reactivated" if was_deprecated else "updated"].append(label)
        else:
            report["unchanged"].append(label)

    for key, raw in owned.items():
        if key in seen or raw.get("status") == "deprecated":
            continue
        label = f"{raw.get('kind')}: {raw.get('title')}"
        if int(raw.get("version") or 1) != int(raw.get("source_version") or 1) and not force:
            report["conflicts"].append(f"{label} [{raw['_id']}] was removed from {doc_name} but edited "
                                       "in the knowledge base; not deprecated")
            continue
        if not dry_run:
            kb.deprecate_entry(raw["_id"], reason=f"Removed from {doc_name}")
            _mark_source(kb, raw["_id"], doc_name, key)
        report["deprecated"].append(label)

    for p in projects:
        if not dry_run:
            kb.register_project(**p)
        report["projects"].append(p["name"])
    return report


def _valid_id(entry_id):
    return bool(re.match(r"^[A-Za-z0-9_][A-Za-z0-9_.\-]{0,127}$", entry_id))


def _mark_source(kb, entry_id, doc_name, key):
    """Record where an entry came from and the version that matches the document."""
    doc = kb.client.get(schema.ENTRIES, entry_id)
    doc.pop("_id", None)
    doc.update({"source_doc": doc_name, "source_key": key, "source_version": doc.get("version", 1)})
    kb.client.put(schema.ENTRIES, entry_id, doc)


# ---------------------------------------------------------------- export
def export_entries_ods(kb, path, project=None, include_deprecated=False):
    """Write entries to an .ods that can be edited in Calc and imported again."""
    entries = kb.find_entries(project=project, status=None if include_deprecated else "active")
    rows = [EXPORT_COLUMNS]
    for e in entries:
        rows.append([e["id"], e.get("source_key", ""), e["kind"], e["title"], e.get("body", ""),
                     e.get("scope", ""), ", ".join(e["tags"]), e.get("priority"),
                     e.get("status", ""), e.get("version")])
    projects = [["name", "repository", "description", "languages", "build_cmd", "test_cmd", "notes"]]
    for p in kb.list_projects():
        if project and p["name"] != project:
            continue
        projects.append([p["name"], p.get("repository", ""), p.get("description", ""),
                         ", ".join(p.get("languages", [])), p.get("build_cmd", ""),
                         p.get("test_cmd", ""), p.get("notes", "")])
    write_spreadsheet(path, [("entries", rows), ("projects", projects)],
                      title=f"Knowledge base entries{' for ' + project if project else ''}")
    return len(rows) - 1


def export_briefing_odt(kb, path, project, tags=None):
    """Write a project's briefing as a Writer document."""
    b = kb.briefing(project, tags=tags)
    blocks = [{"type": "heading", "level": 1, "text": f"Knowledge base briefing: {project}"}]
    p = b["project"]
    if p:
        details = [f"{label}: {p[key]}" for label, key in
                   (("Repository", "repository"), ("Description", "description"),
                    ("Build", "build_cmd"), ("Test", "test_cmd"), ("Notes", "notes")) if p.get(key)]
        if details:
            blocks.append({"type": "list", "items": details})
    headings = {"rule": "Rules (must follow)", "instruction": "Instructions",
                "guideline": "Guidelines", "suggestion": "Suggestions"}
    for kind in schema.ENTRY_KINDS:
        entries = b["guidance"].get(kind) or []
        if not entries:
            continue
        blocks.append({"type": "heading", "level": 2, "text": headings[kind]})
        for e in entries:
            scope = "" if e.get("scope") == schema.GLOBAL_SCOPE else f" ({e['scope']})"
            blocks.append({"type": "heading", "level": 3, "text": e["title"] + scope})
            for para in (e.get("body") or "").strip().split("\n\n"):
                if para.strip():
                    blocks.append({"type": "paragraph", "text": para.strip()})
    if b["recent_tasks"]:
        blocks.append({"type": "heading", "level": 2, "text": "Recent tasks"})
        blocks.append({"type": "list", "items": [
            f"{t['completed_at']} [{t['outcome']}] {t['title']}: {t['summary']}" for t in b["recent_tasks"]]})
    write_text_document(path, blocks, title=f"Briefing: {project}")
    return len(blocks)
