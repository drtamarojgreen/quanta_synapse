"""Knowledge base schema: collection names, field vocabularies and helpers.

The C++ interface (cpp/include/knowledge_base/Schema.h) mirrors these values;
keep the two in sync when changing them.
"""

import re
from datetime import datetime, timezone

SCHEMA_VERSION = 1

# Collections inside the knowledge base database.
ENTRIES = "kb_entries"     # instructions, rules, guidelines, suggestions
TASKS = "kb_tasks"         # records of completed agent tasks
PROJECTS = "kb_projects"   # registry of projects / repositories
META = "kb_meta"           # schema bookkeeping (single document "schema")
COLLECTIONS = (ENTRIES, TASKS, PROJECTS, META)
META_DOC_ID = "schema"

# Kinds of guidance, from most to least binding.
#   rule        - must always be followed
#   instruction - how to carry out a specific procedure
#   guideline   - recommended practice; deviate only with reason
#   suggestion  - idea or lesson worth considering in future work
ENTRY_KINDS = ("rule", "instruction", "guideline", "suggestion")
DEFAULT_PRIORITY = {"rule": 9, "instruction": 7, "guideline": 5, "suggestion": 3}
ENTRY_STATUSES = ("active", "deprecated")

TASK_OUTCOMES = ("success", "partial", "failed", "abandoned")

# Scope value meaning "applies to every project".
GLOBAL_SCOPE = "global"

_TAG_CLEAN_RE = re.compile(r"[^a-z0-9_.+#\-]")


def utc_now():
    """Current UTC time as an ISO-8601 string (sorts lexically)."""
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def normalize_tag(tag):
    tag = _TAG_CLEAN_RE.sub("", str(tag).strip().lower().replace(" ", "-"))
    return tag


def normalize_tags(tags):
    """Lower-case, de-duplicate and sanitise tags, preserving order."""
    if tags is None:
        return []
    if isinstance(tags, str):
        tags = [tags]
    out = []
    for item in tags:
        for t in str(item).split(","):  # "a,b" counts as two tags
            n = normalize_tag(t)
            if n and n not in out:
                out.append(n)
    return out


def encode_tags(tags):
    """Store tags as ',a,b,' so a tag can be matched with LIKE '%,a,%'."""
    tags = normalize_tags(tags)
    return "," + ",".join(tags) + "," if tags else ""


def decode_tags(value):
    if isinstance(value, list):
        return normalize_tags(value)
    if not value:
        return []
    return [t for t in str(value).split(",") if t]
