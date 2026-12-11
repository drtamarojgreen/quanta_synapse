"""Connects the QuantaSynapse message connector to the knowledge base.

Projects publish what happened on the connector; the bridge records it:

    kb.task.completed   a finished task: record_task() fields (project, title,
                        summary, outcome, agent, lessons, estimate_minutes,
                        actual_minutes, started_at, completed_at, ...)
    kb.sdd.run          an SDD run: project and results_path (card_runner --json)
    kb.entry.proposed   guidance to add: kind, title, body, scope, tags, author

    from quanta_synapse import QuantaSynapse
    from quanta_synapse.knowledge_base import KnowledgeBase
    from quanta_synapse.knowledge_base.bridge import KnowledgeBaseBridge, TOPIC_TASK

    synapse = QuantaSynapse()
    bridge = KnowledgeBaseBridge(KnowledgeBase(), synapse).attach()
    synapse.publish(TOPIC_TASK, {"project": "p", "title": "Fix login", "summary": "..."})

A message is acknowledged once it is stored, and rejected (nack: it stays in
the connector's queue) when it is invalid or the knowledge base refuses it;
bridge.rejected lists why.

Access (same topics and replies as the C++ KnowledgeBaseConnector):

    kb.briefing.request {"project", "tags", "recent"}       -> kb.briefing {"text", "guidance", "recent_tasks"}
    kb.entries.request  {"kind", "project", "tags", "text", "status", "limit"} -> kb.entries {"entries"}
    kb.tasks.request    {"project", "agent", "outcome", "text", "since", "limit"} -> kb.tasks {"tasks"}

Replies echo "request_id" and carry "ok" (and "error" when the request
failed). Standard library only.
"""

from . import sdd, schema
from .knowledge_base import KnowledgeBaseError
from .tissdb_client import TissDBError

TOPIC_TASK = "kb.task.completed"
TOPIC_SDD = "kb.sdd.run"
TOPIC_ENTRY = "kb.entry.proposed"
TOPIC_BRIEFING_REQUEST, TOPIC_BRIEFING = "kb.briefing.request", "kb.briefing"
TOPIC_ENTRIES_REQUEST, TOPIC_ENTRIES = "kb.entries.request", "kb.entries"
TOPIC_TASKS_REQUEST, TOPIC_TASKS = "kb.tasks.request", "kb.tasks"

TASK_FIELDS = {"project", "title", "summary", "outcome", "agent", "repository", "details", "files_changed",
               "commands", "lessons", "related_entries", "tags", "started_at", "completed_at", "task_id",
               "promote_lessons", "estimate_minutes", "size", "actual_minutes", "lessons_scope",
               "elapsed_minutes", "waiting_minutes"}
ENTRY_FIELDS = {"kind", "title", "body", "scope", "tags", "priority", "author", "source_task", "entry_id"}


class BridgeMessageError(ValueError):
    pass


class KnowledgeBaseBridge:
    def __init__(self, kb, synapse):
        self.kb = kb
        self.synapse = synapse
        self.recorded = []   # (topic, id of what was stored)
        self.rejected = []   # (topic, reason)

    def attach(self):
        self.synapse.subscribe(TOPIC_TASK, self._handler(TOPIC_TASK, self._record_task))
        self.synapse.subscribe(TOPIC_SDD, self._handler(TOPIC_SDD, self._record_sdd))
        self.synapse.subscribe(TOPIC_ENTRY, self._handler(TOPIC_ENTRY, self._add_entry))
        self.synapse.subscribe(TOPIC_BRIEFING_REQUEST, self._responder(TOPIC_BRIEFING, self._briefing))
        self.synapse.subscribe(TOPIC_ENTRIES_REQUEST, self._responder(TOPIC_ENTRIES, self._entries))
        self.synapse.subscribe(TOPIC_TASKS_REQUEST, self._responder(TOPIC_TASKS, self._tasks))
        return self

    def _responder(self, reply_topic, answer):
        def on_request(message, ack, nack):
            request = message if isinstance(message, dict) else {}
            try:
                if not isinstance(message, dict):
                    raise BridgeMessageError("request is not a dictionary")
                reply = dict(answer(request), ok=True)
            except (BridgeMessageError, ValueError, KnowledgeBaseError, TissDBError) as e:
                reply = {"ok": False, "error": str(e)}
            if "request_id" in request:
                reply["request_id"] = request["request_id"]
            ack()  # the request is answered, successfully or with the error
            self.synapse.publish(reply_topic, reply)
        return on_request

    def _briefing(self, r):
        if not r.get("project"):
            raise BridgeMessageError("missing fields: project")
        tags, recent = r.get("tags"), int(r.get("recent", 5))
        b = self.kb.briefing(r["project"], tags=tags, recent_tasks=recent)
        return {"project": r["project"], "text": self.kb.format_briefing(r["project"], tags=tags, recent_tasks=recent),
                "guidance": b["guidance"], "recent_tasks": b["recent_tasks"]}

    def _entries(self, r):
        status = r.get("status", "active")
        return {"entries": self.kb.find_entries(kind=r.get("kind"), project=r.get("project"), tags=r.get("tags"),
                                                text=r.get("text"), status=None if status == "any" else status,
                                                limit=r.get("limit"))}

    def _tasks(self, r):
        return {"tasks": self.kb.find_tasks(project=r.get("project"), agent=r.get("agent"), outcome=r.get("outcome"),
                                            tags=r.get("tags"), text=r.get("text"), since=r.get("since"),
                                            limit=r.get("limit"))}

    def pending(self, topic):
        """Messages still in the connector's queue (rejected ones stay there)."""
        return len(self.synapse._topics.get(topic, []))

    def _handler(self, topic, store):
        def on_message(message, ack, nack):
            try:
                if not isinstance(message, dict):
                    raise BridgeMessageError("message is not a dictionary")
                stored = store(message)
            except (BridgeMessageError, ValueError, KnowledgeBaseError, TissDBError, sdd.SddError) as e:
                self.rejected.append((topic, str(e)))
                nack()
                return
            self.recorded.append((topic, stored))
            ack()
        return on_message

    @staticmethod
    def _fields(message, allowed, required):
        unknown = sorted(set(message) - allowed)
        if unknown:
            raise BridgeMessageError(f"unknown fields: {', '.join(unknown)}")
        missing = [f for f in required if not message.get(f)]
        if missing:
            raise BridgeMessageError(f"missing fields: {', '.join(missing)}")
        return dict(message)

    def _record_task(self, message):
        fields = self._fields(message, TASK_FIELDS, ("project", "title", "summary"))
        if fields.get("outcome", "success") not in schema.TASK_OUTCOMES:
            raise BridgeMessageError(f"outcome must be one of {schema.TASK_OUTCOMES}")
        return self.kb.record_task(**fields)

    def _record_sdd(self, message):
        fields = self._fields(message, {"project", "results_path", "repo"}, ("project", "results_path"))
        return sdd.record(self.kb, fields["project"], fields["results_path"], repo=fields.get("repo"))

    def _add_entry(self, message):
        fields = self._fields(message, ENTRY_FIELDS, ("kind", "title"))
        return self.kb.add_entry(**fields)
