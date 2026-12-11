"""High-level knowledge base API used by agents.

Agents use it to
  * read the rules, instructions, guidelines and suggestions that apply to a
    project before starting work (:meth:`KnowledgeBase.briefing`),
  * record what they did once a task is complete (:meth:`KnowledgeBase.record_task`),
  * add or refine guidance for future work (:meth:`KnowledgeBase.add_entry`).

Records are returned as plain dicts. The document id is under ``"id"`` and
tags are lists of strings.
"""

import os
import secrets
from datetime import datetime, timezone

from . import schema
from .tissdb_client import TissDBClient, TissDBError, validate_name


class KnowledgeBaseError(Exception):
    pass


class KBConfig:
    """Connection settings. Defaults match scripts/install_knowledge_base.sh."""

    def __init__(self, host="127.0.0.1", port=9876, database="knowledge_base",
                 token="static_test_token", timeout=10.0):
        self.host = host
        self.port = int(port)
        self.database = database
        self.token = token
        self.timeout = float(timeout)

    @classmethod
    def from_env(cls, environ=None):
        """Read QS_KB_HOST, QS_KB_PORT, QS_KB_DB, QS_KB_TOKEN, QS_KB_TIMEOUT."""
        env = os.environ if environ is None else environ
        d = cls()
        return cls(host=env.get("QS_KB_HOST", d.host),
                   port=env.get("QS_KB_PORT", d.port),
                   database=env.get("QS_KB_DB", d.database),
                   token=env.get("QS_KB_TOKEN", d.token),
                   timeout=env.get("QS_KB_TIMEOUT", d.timeout))

    def make_client(self):
        return TissDBClient(self.host, self.port, self.database, self.token, self.timeout)


def _new_id(prefix):
    day = datetime.now(timezone.utc).strftime("%Y%m%d")
    return f"{prefix}-{day}-{secrets.token_hex(4)}"


def _clean_list(values):
    if values is None:
        return []
    if isinstance(values, str):
        values = [values]
    return [str(v) for v in values if str(v).strip()]


def _matches_text(record, fields, text):
    """True if every whitespace-separated term in ``text`` occurs (case-insensitively)."""
    if not text:
        return True
    hay = []
    for f in fields:
        v = record.get(f)
        if isinstance(v, list):
            hay.extend(str(x) for x in v)
        elif v is not None:
            hay.append(str(v))
    hay = "\n".join(hay).lower()
    return all(term in hay for term in text.lower().split())


class KnowledgeBase:
    """Agent-facing interface to the TissDB-backed knowledge base."""

    def __init__(self, config=None, client=None):
        self.config = config or KBConfig.from_env()
        self.client = client or self.config.make_client()

    # ============================================================ lifecycle
    def is_available(self):
        return self.client.health()

    def schema_info(self):
        """Return the kb_meta schema document, or None if setup has not run."""
        try:
            if not self.client.database_exists():
                return None
            return self.client.get(schema.META, schema.META_DOC_ID)
        except TissDBError:
            return None  # schema info unreadable: reported as "not set up" by the callers

    def ensure_schema(self):
        """Create the database and collections if needed (idempotent).

        Returns a dict describing what was created.
        """
        created = {"database": self.client.create_database(), "collections": []}
        existing = set(self.client.list_collections())
        for name in schema.COLLECTIONS:
            if name not in existing:
                self.client.create_collection(name)
                created["collections"].append(name)
        meta = self.client.get(schema.META, schema.META_DOC_ID) or {}
        now = schema.utc_now()
        meta.update({
            "schema_version": schema.SCHEMA_VERSION,
            "collections": ",".join(schema.COLLECTIONS),
            "created_at": meta.get("created_at", now),
            "updated_at": now,
        })
        self.client.put(schema.META, schema.META_DOC_ID, meta)
        return created

    # ============================================================== entries
    @staticmethod
    def _entry_out(doc):
        if doc is None:
            return None
        out = dict(doc)
        out["id"] = out.pop("_id", out.get("id"))
        out["tags"] = schema.decode_tags(out.get("tags"))
        return out

    @staticmethod
    def _entry_in(entry):
        doc = {k: v for k, v in entry.items() if k not in ("id", "_id")}
        doc["tags"] = schema.encode_tags(entry.get("tags"))
        return doc

    @staticmethod
    def _check_kind(kind):
        if kind not in schema.ENTRY_KINDS:
            raise ValueError(f"kind must be one of {schema.ENTRY_KINDS}, got {kind!r}")

    def add_entry(self, kind, title, body="", scope=schema.GLOBAL_SCOPE, tags=None,
                  priority=None, author="", source_task="", entry_id=None):
        """Add a rule, instruction, guideline or suggestion. Returns its id.

        ``scope`` is ``"global"`` or the name of a project in kb_projects.
        ``priority`` is 1 (low) .. 10 (high); defaults depend on ``kind``.
        """
        self._check_kind(kind)
        if not title or not str(title).strip():
            raise ValueError("title is required")
        priority = schema.DEFAULT_PRIORITY[kind] if priority is None else priority
        if not 1 <= int(priority) <= 10:
            raise ValueError("priority must be between 1 and 10")
        entry_id = validate_name(entry_id, "entry id") if entry_id else _new_id(kind)
        if entry_id and self.client.get(schema.ENTRIES, entry_id) is not None:
            raise KnowledgeBaseError(f"Entry '{entry_id}' already exists")
        now = schema.utc_now()
        entry = {
            "kind": kind, "title": str(title).strip(), "body": body or "",
            "scope": scope or schema.GLOBAL_SCOPE, "tags": tags,
            "priority": int(priority), "status": "active",
            "author": author or "", "source_task": source_task or "",
            "superseded_by": "", "version": 1,
            "created_at": now, "updated_at": now,
        }
        self.client.put(schema.ENTRIES, entry_id, self._entry_in(entry))
        return entry_id

    def get_entry(self, entry_id):
        return self._entry_out(self.client.get(schema.ENTRIES, entry_id))

    def update_entry(self, entry_id, expected_version=None, **changes):
        """Update fields of an entry; bumps ``version`` and ``updated_at``.

        If ``expected_version`` is given and differs from the stored version
        (another agent changed it meanwhile), KnowledgeBaseError is raised.
        """
        current = self.get_entry(entry_id)
        if current is None:
            raise KnowledgeBaseError(f"Entry '{entry_id}' not found")
        if expected_version is not None and current.get("version") != expected_version:
            raise KnowledgeBaseError(
                f"Entry '{entry_id}' is at version {current.get('version')}, "
                f"expected {expected_version}")
        allowed = {"kind", "title", "body", "scope", "tags", "priority", "status",
                   "author", "source_task", "superseded_by"}
        unknown = set(changes) - allowed
        if unknown:
            raise ValueError(f"Cannot update fields: {sorted(unknown)}")
        if "kind" in changes:
            self._check_kind(changes["kind"])
        if "status" in changes and changes["status"] not in schema.ENTRY_STATUSES:
            raise ValueError(f"status must be one of {schema.ENTRY_STATUSES}")
        current.update(changes)
        current["version"] = int(current.get("version") or 0) + 1
        current["updated_at"] = schema.utc_now()
        self.client.put(schema.ENTRIES, entry_id, self._entry_in(current))
        return self.get_entry(entry_id)

    def deprecate_entry(self, entry_id, superseded_by="", reason=""):
        """Retire an entry (kept for history, excluded from active guidance)."""
        current = self.get_entry(entry_id)
        if current is None:
            raise KnowledgeBaseError(f"Entry '{entry_id}' not found")
        body = current.get("body", "")
        if reason:
            body = (body + "\n\n" if body else "") + f"[Deprecated {schema.utc_now()}] {reason}"
        return self.update_entry(entry_id, status="deprecated",
                                 superseded_by=superseded_by or "", body=body)

    def delete_entry(self, entry_id):
        """Permanently delete an entry. Prefer deprecate_entry to keep history."""
        return self.client.delete(schema.ENTRIES, entry_id)

    def find_entries(self, kind=None, project=None, include_global=True, tags=None,
                     text=None, status="active", limit=None):
        """Search entries. Results are sorted by priority (high first), then recency.

        kind:    one kind or a list of kinds (default: all)
        project: restrict to this project's scope (plus global if include_global)
        tags:    entries must carry *all* of these tags
        text:    every word must appear in title, body or tags (case-insensitive)
        status:  "active" (default), "deprecated", or None for any
        """
        where = {}
        if kind:
            kinds = [kind] if isinstance(kind, str) else list(kind)
            for k in kinds:
                self._check_kind(k)
            where["kind"] = kinds
        if project:
            where["scope"] = [project, schema.GLOBAL_SCOPE] if include_global else [project]
        if status:
            where["status"] = status
        docs = self.client.select(schema.ENTRIES, where)
        wanted_tags = schema.normalize_tags(tags)
        out = []
        for d in docs:
            e = self._entry_out(d)
            if wanted_tags and not all(t in e["tags"] for t in wanted_tags):
                continue
            if not _matches_text(e, ("title", "body", "tags"), text):
                continue
            out.append(e)
        out.sort(key=lambda e: e.get("updated_at", ""), reverse=True)
        out.sort(key=lambda e: e.get("priority", 0), reverse=True)
        return out[:limit] if limit else out

    def guidance(self, project=None, tags=None, text=None):
        """Active entries for a project (and global), grouped by kind."""
        grouped = {k: [] for k in schema.ENTRY_KINDS}
        for e in self.find_entries(project=project, tags=tags, text=text):
            if project is None and e.get("scope") != schema.GLOBAL_SCOPE:
                continue
            grouped.setdefault(e["kind"], []).append(e)
        return grouped

    # ================================================================ tasks
    @staticmethod
    def _task_out(doc):
        if doc is None:
            return None
        out = dict(doc)
        out["id"] = out.pop("_id", out.get("id"))
        out["tags"] = schema.decode_tags(out.get("tags"))
        for f in ("files_changed", "commands", "lessons", "related_entries"):
            out[f] = out.get(f) or []
        return out

    def record_task(self, project, title, summary, outcome="success", agent="",
                    repository="", details="", files_changed=None, commands=None,
                    lessons=None, related_entries=None, tags=None, started_at="",
                    completed_at="", task_id=None, promote_lessons=False,
                    estimate_minutes=None, size="", actual_minutes=None, lessons_scope=None,
                    elapsed_minutes=None, waiting_minutes=None):
        """Store a completed task. Returns the task id.

        ``lessons`` are short, actionable statements learned during the task.
        With ``promote_lessons=True`` each lesson is also added as a
        project-scoped ``suggestion`` entry so future agents see it in their
        briefing.

        ``lessons_scope`` sets the scope of promoted lessons (default: the
        project); use "global" for lessons that apply beyond this project.

        ``estimate_minutes`` (made before starting), ``size`` (XS..XL) and
        ``actual_minutes`` (active working time) feed estimate calibration;
        without actual_minutes the duration is taken from started_at and
        completed_at. ``elapsed_minutes`` and ``waiting_minutes`` (from a
        timer) record wall-clock time and time spent waiting.
        """
        if outcome not in schema.TASK_OUTCOMES:
            raise ValueError(f"outcome must be one of {schema.TASK_OUTCOMES}")
        if not project or not title:
            raise ValueError("project and title are required")
        for name, value in (("estimate_minutes", estimate_minutes), ("actual_minutes", actual_minutes),
                            ("elapsed_minutes", elapsed_minutes)):
            if value is not None and (not isinstance(value, (int, float)) or value <= 0):
                raise ValueError(f"{name} must be a positive number of minutes")
        if waiting_minutes is not None and (not isinstance(waiting_minutes, (int, float)) or waiting_minutes < 0):
            raise ValueError("waiting_minutes must be a number of minutes >= 0")
        task_id = validate_name(task_id, "task id") if task_id else _new_id("task")
        lessons = _clean_list(lessons)
        related = _clean_list(related_entries)
        if promote_lessons:
            for lesson in lessons:
                related.append(self.add_entry(
                    "suggestion", lesson, body=f"Lesson from task '{title}'.",
                    scope=lessons_scope or project, tags=tags, author=agent, source_task=task_id))
        doc = {
            "project": project, "repository": repository or "", "title": title,
            "summary": summary or "", "details": details or "", "outcome": outcome,
            "agent": agent or "", "files_changed": _clean_list(files_changed),
            "commands": _clean_list(commands), "lessons": lessons,
            "related_entries": related, "tags": schema.encode_tags(tags),
            "started_at": started_at or "", "completed_at": completed_at or schema.utc_now(),
            "recorded_at": schema.utc_now(),
        }
        if estimate_minutes is not None:
            doc["estimate_minutes"] = estimate_minutes
        if actual_minutes is not None:
            doc["actual_minutes"] = actual_minutes
        if elapsed_minutes is not None:
            doc["elapsed_minutes"] = elapsed_minutes
        if waiting_minutes is not None:
            doc["waiting_minutes"] = waiting_minutes
        if size:
            doc["size"] = str(size).upper()
        self.client.put(schema.TASKS, task_id, doc)
        return task_id

    def get_task(self, task_id):
        return self._task_out(self.client.get(schema.TASKS, task_id))

    def find_tasks(self, project=None, agent=None, outcome=None, tags=None, text=None,
                   since=None, limit=None):
        """Search task records, newest first. ``since`` is an ISO-8601 timestamp."""
        where = {}
        if project:
            where["project"] = project
        if agent:
            where["agent"] = agent
        if outcome:
            where["outcome"] = outcome
        wanted_tags = schema.normalize_tags(tags)
        out = []
        for d in self.client.select(schema.TASKS, where):
            t = self._task_out(d)
            if wanted_tags and not all(x in t["tags"] for x in wanted_tags):
                continue
            if since and t.get("completed_at", "") < since:
                continue
            if not _matches_text(t, ("title", "summary", "details", "lessons", "tags"), text):
                continue
            out.append(t)
        out.sort(key=lambda t: t.get("completed_at", ""), reverse=True)
        return out[:limit] if limit else out

    # ============================================================= projects
    def register_project(self, name, repository="", description="", languages=None,
                         build_cmd="", test_cmd="", notes=""):
        """Create or update a project record. Returns the project name."""
        validate_name(name, "project name")
        if name == schema.GLOBAL_SCOPE:
            raise ValueError(f"'{schema.GLOBAL_SCOPE}' is reserved")
        existing = self.client.get(schema.PROJECTS, name) or {}
        now = schema.utc_now()
        # Start from the stored document so fields this method does not manage
        # (e.g. "template" on rows created by a SQL template) are preserved.
        doc = {k: v for k, v in existing.items() if k != "_id"}
        doc.update({
            "repository": repository or existing.get("repository", ""),
            "description": description or existing.get("description", ""),
            "languages": schema.encode_tags(languages) if languages is not None
            else existing.get("languages", ""),
            "build_cmd": build_cmd or existing.get("build_cmd", ""),
            "test_cmd": test_cmd or existing.get("test_cmd", ""),
            "notes": notes or existing.get("notes", ""),
            "created_at": existing.get("created_at", now),
            "updated_at": now,
        })
        self.client.put(schema.PROJECTS, name, doc)
        return name

    @staticmethod
    def _project_out(doc):
        if doc is None:
            return None
        out = dict(doc)
        out["name"] = out.pop("_id", out.get("name"))
        out["languages"] = schema.decode_tags(out.get("languages"))
        return out

    def get_project(self, name):
        return self._project_out(self.client.get(schema.PROJECTS, name))

    def list_projects(self):
        projects = [self._project_out(d) for d in self.client.select(schema.PROJECTS)]
        return sorted(projects, key=lambda p: p["name"])

    # ============================================================= briefing
    def briefing(self, project, tags=None, recent_tasks=5):
        """Everything an agent should read before starting work on ``project``."""
        return {
            "project": self.get_project(project),
            "guidance": self.guidance(project=project, tags=tags),
            "recent_tasks": self.find_tasks(project=project, limit=recent_tasks),
        }

    def format_briefing(self, project, tags=None, recent_tasks=5):
        """Render :meth:`briefing` as Markdown, ready to include in an agent prompt."""
        b = self.briefing(project, tags=tags, recent_tasks=recent_tasks)
        lines = [f"# Knowledge base briefing: {project}", ""]
        p = b["project"]
        if p:
            for label, key in (("Repository", "repository"), ("Description", "description"),
                               ("Build", "build_cmd"), ("Test", "test_cmd"), ("Notes", "notes")):
                if p.get(key):
                    lines.append(f"- **{label}:** {p[key]}")
            if p.get("languages"):
                lines.append(f"- **Languages:** {', '.join(p['languages'])}")
            lines.append("")
        headings = {"rule": "Rules (must follow)", "instruction": "Instructions",
                    "guideline": "Guidelines", "suggestion": "Suggestions"}
        for kind in schema.ENTRY_KINDS:
            entries = b["guidance"].get(kind) or []
            if not entries:
                continue
            lines.append(f"## {headings[kind]}")
            for e in entries:
                where = "" if e.get("scope") == schema.GLOBAL_SCOPE else f" ({e['scope']})"
                lines.append(f"- **{e['title']}**{where} [`{e['id']}`]")
                for body_line in (e.get("body") or "").strip().splitlines():
                    lines.append(f"  {body_line}")
            lines.append("")
        if b["recent_tasks"]:
            lines.append("## Recent tasks")
            for t in b["recent_tasks"]:
                lines.append(f"- {t['completed_at']} [{t['outcome']}] **{t['title']}**"
                             f"{' by ' + t['agent'] if t.get('agent') else ''}: {t['summary']}")
                for lesson in t["lessons"]:
                    lines.append(f"  - Lesson: {lesson}")
            lines.append("")
        return "\n".join(lines).rstrip() + "\n"

    def stats(self):
        entries = [self._entry_out(d) for d in self.client.select(schema.ENTRIES)]
        tasks = self.client.select(schema.TASKS)
        by_kind = {k: 0 for k in schema.ENTRY_KINDS}
        for e in entries:
            if e.get("status") == "active":
                by_kind[e.get("kind")] = by_kind.get(e.get("kind"), 0) + 1
        by_outcome = {}
        for t in tasks:
            by_outcome[t.get("outcome")] = by_outcome.get(t.get("outcome"), 0) + 1
        return {
            "active_entries": by_kind,
            "deprecated_entries": sum(1 for e in entries if e.get("status") == "deprecated"),
            "tasks": by_outcome,
            "projects": len(self.client.select(schema.PROJECTS)),
        }
