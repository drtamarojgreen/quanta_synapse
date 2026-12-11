"""Load knowledge base SQL (TissQL) scripts such as the templates in
knowledge_base/templates/.

A script is plain TissQL plus header directives in comments::

    -- @template: testing                  (required) name that owns the rows
    -- @version: 1
    -- @description: Structured knowledge about testing
    -- @collection: kb_test_methods        (repeatable) collections the script owns

Why a loader instead of sending the file to TissDB directly (all verified
against quanta_tissu's TissDB):

* TissDB runs only the *first* statement of a request and silently ignores
  the rest, and it rejects ``--`` comments. The loader strips comments and
  sends statements one at a time.
* TissQL cannot create collections, and a write to a missing collection
  poisons TissDB's write-ahead log so the server cannot restart. The loader
  creates declared collections first and refuses statements that target
  anything else.
* ``INSERT`` always assigns a random document id (an ``_id`` column creates a
  document whose visible ``_id`` differs from its real key), so scripts stay
  re-runnable by deleting their own rows (``WHERE template = '<name>'``) and
  inserting them again. The loader checks every row carries that marker.
* Negative number literals are not supported by the TissQL parser.
"""

import hashlib
import os
import re
from dataclasses import dataclass, field
from typing import Dict, List, Optional

from . import schema
from .tissdb_client import TissDBError

_IDENT = r"([A-Za-z_][A-Za-z0-9_]*)"
_VERB_TARGET = {
    "INSERT": re.compile(r"^\s*INSERT\s+INTO\s+" + _IDENT, re.I),
    "UPDATE": re.compile(r"^\s*UPDATE\s+" + _IDENT, re.I),
    "DELETE": re.compile(r"^\s*DELETE\s+FROM\s+" + _IDENT, re.I),
    "SELECT": re.compile(r"^\s*SELECT\s.*?\bFROM\s+" + _IDENT, re.I | re.S),
}
_DIRECTIVE_RE = re.compile(r"^@([A-Za-z_]+)\s*:?\s*(.*)$")

# Core collections whose rows need fixed ids; scripts must not INSERT into them.
_NO_INSERT = {schema.TASKS, schema.PROJECTS, schema.META}

# Columns an INSERT INTO kb_entries needs so the row works with the Python and
# C++ interfaces (briefings, find_entries, update_entry).
ENTRY_REQUIRED_COLUMNS = ("template", "kind", "title", "body", "scope", "tags", "priority",
                          "status", "author", "source_task", "superseded_by", "version",
                          "created_at", "updated_at")


class SqlScriptError(Exception):
    pass


@dataclass
class Statement:
    text: str          # statement as sent to TissDB (comments removed)
    masked: str        # same text with string-literal contents blanked out
    line: int          # 1-based line where the statement starts
    verb: str = ""
    collection: str = ""
    columns: List[str] = field(default_factory=list)
    values: List[str] = field(default_factory=list)  # INSERT literals, as written


@dataclass
class Script:
    path: str
    directives: Dict[str, List[str]]
    statements: List[Statement]

    def directive(self, name, default=None):
        values = self.directives.get(name)
        return values[-1] if values else default

    @property
    def template(self) -> Optional[str]:
        return self.directive("template")

    @property
    def version(self) -> str:
        return self.directive("version", "1")

    @property
    def description(self) -> str:
        return self.directive("description", "")

    @property
    def collections(self) -> List[str]:
        out = []
        for value in self.directives.get("collection", []):
            out.extend(c.strip() for c in value.split(",") if c.strip())
        return out


# --------------------------------------------------------------------- parsing
def _split_top_level(masked, original, start, end):
    """Split original[start:end] on commas that are outside strings/parentheses."""
    parts, depth, last = [], 0, start
    for i in range(start, end):
        ch = masked[i]
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        elif ch == "," and depth == 0:
            parts.append(original[last:i].strip())
            last = i + 1
    parts.append(original[last:end].strip())
    return parts


def _paren_span(masked, open_idx):
    depth = 0
    for i in range(open_idx, len(masked)):
        if masked[i] == "(":
            depth += 1
        elif masked[i] == ")":
            depth -= 1
            if depth == 0:
                return i
    return -1


def _analyse(stmt, path):
    where = f"{path}:{stmt.line}"
    first = stmt.masked.split(None, 1)[0].upper() if stmt.masked.strip() else ""
    if first not in _VERB_TARGET:
        raise SqlScriptError(f"{where}: unsupported statement '{first}' "
                             "(only INSERT, UPDATE, DELETE and SELECT are allowed)")
    m = _VERB_TARGET[first].match(stmt.masked)
    if not m:
        raise SqlScriptError(f"{where}: cannot find the target collection of this {first}")
    stmt.verb, stmt.collection = first, m.group(1)

    if first == "INSERT":
        open_cols = stmt.masked.find("(", m.end())
        close_cols = _paren_span(stmt.masked, open_cols) if open_cols >= 0 else -1
        values_kw = re.compile(r"\bVALUES\s*\(", re.I).search(stmt.masked, max(close_cols, 0))
        if open_cols < 0 or close_cols < 0 or not values_kw:
            raise SqlScriptError(f"{where}: INSERT must name its columns: "
                                 "INSERT INTO c (a, b) VALUES (x, y)")
        stmt.columns = [c.strip() for c in stmt.masked[open_cols + 1:close_cols].split(",")]
        open_vals = values_kw.end() - 1
        close_vals = _paren_span(stmt.masked, open_vals)
        if close_vals < 0:
            raise SqlScriptError(f"{where}: unbalanced parentheses in VALUES")
        stmt.values = _split_top_level(stmt.masked, stmt.text, open_vals + 1, close_vals)
        if len(stmt.columns) != len(stmt.values):
            raise SqlScriptError(f"{where}: {len(stmt.columns)} columns but "
                                 f"{len(stmt.values)} values")
        if "_id" in stmt.columns:
            raise SqlScriptError(f"{where}: do not insert an _id column; TissDB assigns "
                                 "a random id and the document would not be reachable by it")
        dup = {c for c in stmt.columns if stmt.columns.count(c) > 1}
        if dup:
            raise SqlScriptError(f"{where}: duplicate columns {sorted(dup)}")


def parse_script(text, path="<script>"):
    """Split a script into statements and directives (no server access)."""
    directives: Dict[str, List[str]] = {}
    statements: List[Statement] = []
    buf, mbuf = [], []
    stmt_line = None
    line = 1
    i, n = 0, len(text)
    last_sig = ""  # last significant char outside strings, for negative-literal check

    def flush():
        nonlocal buf, mbuf, stmt_line
        stmt_text = "".join(buf).strip()
        if stmt_text:
            s = Statement(text=stmt_text, masked="".join(mbuf).strip(), line=stmt_line)
            _analyse(s, path)
            statements.append(s)
        buf, mbuf, stmt_line = [], [], None

    while i < n:
        ch = text[i]
        if ch == "-" and text.startswith("--", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            comment = text[i + 2:end].strip()
            dm = _DIRECTIVE_RE.match(comment)
            if dm:
                directives.setdefault(dm.group(1).lower(), []).append(dm.group(2).strip())
            i = end
            continue
        if ch == "'":
            if stmt_line is None:
                stmt_line = line
            start_line = line
            buf.append(ch)
            mbuf.append(ch)
            i += 1
            while True:
                if i >= n:
                    raise SqlScriptError(f"{path}:{start_line}: unterminated string literal")
                c = text[i]
                if c == "'":
                    if i + 1 < n and text[i + 1] == "'":
                        buf.append("''")
                        mbuf.append("  ")
                        i += 2
                        continue
                    buf.append(c)
                    mbuf.append(c)
                    i += 1
                    break
                if c == "\n":
                    line += 1
                buf.append(c)
                mbuf.append("\n" if c == "\n" else " ")
                i += 1
            last_sig = "'"
            continue
        if ch == ";":
            flush()
            last_sig = ""
            i += 1
            continue
        if ch == "-" and i + 1 < n and text[i + 1].isdigit() and last_sig in ("(", ",", "=", "<",
                                                                                ">", ""):
            raise SqlScriptError(f"{path}:{line}: negative number literals are not supported "
                                 "by TissQL; store the value differently (e.g. as a string)")
        if ch == "\n":
            line += 1
        elif not ch.isspace():
            if stmt_line is None:
                stmt_line = line
            last_sig = ch
        buf.append(ch)
        mbuf.append(ch)
        i += 1
    flush()
    return Script(path=path, directives=directives, statements=statements)


def load_script_file(path):
    with open(path, encoding="utf-8") as f:
        return parse_script(f.read(), path=path)


# ------------------------------------------------------------------ validation
def _literal_value(raw):
    raw = raw.strip()
    if len(raw) >= 2 and raw[0] == "'" and raw[-1] == "'":
        return raw[1:-1].replace("''", "'")
    return raw


def validate_script(script):
    """Check a template script for problems that would break TissDB or the
    knowledge base interfaces. Raises SqlScriptError with file:line context."""
    name = script.template
    if not name:
        raise SqlScriptError(f"{script.path}: missing '-- @template: <name>' directive")
    if not re.match(r"^[a-z0-9_]+$", name):
        raise SqlScriptError(f"{script.path}: template name must match [a-z0-9_]+")
    if not script.statements:
        raise SqlScriptError(f"{script.path}: no statements")
    owned = set(script.collections)
    for c in owned:
        if c in schema.COLLECTIONS:
            raise SqlScriptError(f"{script.path}: @collection {c} is a core collection; "
                                 "declare only collections this template owns")
        if not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", c):
            raise SqlScriptError(f"{script.path}: invalid collection name {c!r}")
    allowed = owned | set(schema.COLLECTIONS)
    marker = f"template = '{name}'"
    marker_re = re.compile(r"\btemplate\s*=\s*'" + re.escape(name) + "'")

    for s in script.statements:
        where = f"{script.path}:{s.line}"
        if s.collection not in allowed:
            raise SqlScriptError(
                f"{where}: {s.verb} targets '{s.collection}', which is neither a core "
                f"collection nor declared with '-- @collection: {s.collection}'")
        core = s.collection in schema.COLLECTIONS
        if s.verb == "INSERT":
            if s.collection in _NO_INSERT:
                raise SqlScriptError(
                    f"{where}: rows in {s.collection} need fixed ids, which INSERT cannot "
                    "set; use the Python/C++ API or a seed JSON file instead")
            row = dict(zip(s.columns, (_literal_value(v) for v in s.values)))
            if row.get("template") != name:
                raise SqlScriptError(f"{where}: every inserted row needs template = '{name}' "
                                     "so re-running the script can replace it")
            if s.collection == schema.ENTRIES:
                missing = [c for c in ENTRY_REQUIRED_COLUMNS if c not in row]
                if missing:
                    raise SqlScriptError(f"{where}: kb_entries row is missing columns {missing}")
                if row["kind"] not in schema.ENTRY_KINDS:
                    raise SqlScriptError(f"{where}: kind must be one of {schema.ENTRY_KINDS}")
                if row["status"] not in schema.ENTRY_STATUSES:
                    raise SqlScriptError(f"{where}: status must be one of {schema.ENTRY_STATUSES}")
                if row["version"] != "1":
                    raise SqlScriptError(f"{where}: version must be 1 for template rows")
                tags = row["tags"]
                if tags and tags != schema.encode_tags(schema.decode_tags(tags)):
                    raise SqlScriptError(f"{where}: tags must be normalised and written as "
                                         f"',a,b,' (expected {schema.encode_tags(schema.decode_tags(tags))!r})")
        elif s.verb in ("UPDATE", "DELETE") and core:
            # Never touch rows that do not belong to this template.
            if not re.search(r"\bWHERE\b", s.masked, re.I) or not marker_re.search(s.text):
                raise SqlScriptError(f"{where}: {s.verb} on core collection {s.collection} "
                                     f"must be limited with WHERE {marker}")
    return True


# --------------------------------------------------------------------- running
def _summary_count(result, key):
    for row in result or []:
        if isinstance(row, dict) and key in row:
            try:
                return int(row[key])
            except (TypeError, ValueError):
                return 0
    return 0


def edited_template_entries(kb, template):
    """Template-owned entries changed since installation (version > 1)."""
    rows = kb.client.select(schema.ENTRIES, {"template": template})
    return [r.get("_id") for r in rows if int(r.get("version") or 1) > 1]


def run_script(kb, script, dry_run=False, force=False, log=print):
    """Validate and execute a template script against the knowledge base.

    Statements run in order, one request each. There are no transactions in
    TissDB, so if a statement fails the earlier ones stay applied; fix the
    script and run it again (it deletes and re-inserts its own rows).
    """
    validate_script(script)
    name = script.template
    counts = {"statements": len(script.statements), "inserted": 0, "updated": 0,
              "deleted": 0, "selected": 0}
    if dry_run:
        for s in script.statements:
            log(f"  [dry-run] line {s.line}: {s.verb} {s.collection}")
        log(f"Template '{name}' v{script.version}: {len(script.statements)} statements valid")
        return counts

    if not kb.is_available():
        raise SqlScriptError(f"TissDB is not reachable at {kb.client.base_url}")
    kb.ensure_schema()
    existing = set(kb.client.list_collections())
    for c in script.collections:
        if c not in existing:
            kb.client.create_collection(c)
            log(f"  created collection {c}")
    existing = set(kb.client.list_collections())

    edited = edited_template_entries(kb, name)
    if edited and not force:
        raise SqlScriptError(
            f"{len(edited)} entries from template '{name}' were edited after installation "
            f"({', '.join(edited[:5])}{'...' if len(edited) > 5 else ''}). Re-running the "
            "script replaces them and would lose those edits. Copy the changes into the "
            "SQL file, then re-run with --force.")

    for idx, s in enumerate(script.statements, 1):
        if s.collection not in existing:  # belt and braces: never risk the WAL
            raise SqlScriptError(f"{script.path}:{s.line}: collection {s.collection} "
                                 "does not exist; refusing to send the statement")
        try:
            result = kb.client.query(s.text)
        except TissDBError as e:
            raise SqlScriptError(
                f"{script.path}:{s.line}: statement {idx}/{len(script.statements)} failed: {e}. "
                f"Statements 1-{idx - 1} were applied; fix the script and run it again.") from e
        counts["inserted"] += _summary_count(result, "inserted_count")
        counts["updated"] += _summary_count(result, "updated_count")
        counts["deleted"] += _summary_count(result, "deleted_count")
        if s.verb == "SELECT":
            counts["selected"] += len(result)

    digest = ""
    if os.path.exists(script.path):
        with open(script.path, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
    kb.client.put(schema.META, f"template-{name}", {
        "kind": "template", "template": name, "version": script.version,
        "description": script.description, "collections": ",".join(script.collections),
        "source": os.path.basename(script.path), "sha256": digest,
        "statements": counts["statements"], "inserted": counts["inserted"],
        "installed_at": schema.utc_now(),
    })
    log(f"Template '{name}' v{script.version}: {counts['deleted']} rows removed, "
        f"{counts['inserted']} inserted, {counts['updated']} updated")
    return counts


def installed_templates(kb):
    """Metadata for every template loaded into the knowledge base."""
    rows = [r for r in kb.client.select(schema.META, {"kind": "template"})]
    return sorted(rows, key=lambda r: r.get("template", ""))
