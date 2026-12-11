"""Create the knowledge base schema in TissDB and load seed content."""

import json
import os

from . import schema
from .knowledge_base import KnowledgeBase

DEFAULT_SEED_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "seed.json")


def load_seed(kb, path, overwrite=False, log=print):
    """Load projects and entries from a seed JSON file.

    Seed entries carry fixed ids, so re-running is idempotent. Existing
    entries are left untouched (agents may have refined them) unless
    ``overwrite`` is True.
    """
    with open(path, encoding="utf-8") as f:
        seed = json.load(f)

    added = skipped = 0
    for p in seed.get("projects", []):
        if kb.get_project(p["name"]) is None or overwrite:
            kb.register_project(**p)
            added += 1
        else:
            skipped += 1

    for e in seed.get("entries", []):
        e = dict(e)
        entry_id = e.pop("id")
        existing = kb.get_entry(entry_id)
        if existing is not None and not overwrite:
            skipped += 1
            continue
        if existing is not None:
            kb.delete_entry(entry_id)
        e.setdefault("author", "seed")
        kb.add_entry(entry_id=entry_id, **e)
        added += 1
    log(f"Seed '{os.path.basename(path)}': {added} added/updated, {skipped} already present")
    return added, skipped


def bootstrap(kb=None, seed_files=None, overwrite=False, log=print):
    """Ensure the database, collections and seed content exist."""
    kb = kb or KnowledgeBase()
    if not kb.is_available():
        raise RuntimeError(f"TissDB is not reachable at {kb.client.base_url}")
    created = kb.ensure_schema()
    log(f"Database '{kb.client.database}': "
        f"{'created' if created['database'] else 'already exists'}")
    for name in schema.COLLECTIONS:
        log(f"  collection {name}: "
            f"{'created' if name in created['collections'] else 'already exists'}")
    for path in (seed_files if seed_files is not None else [DEFAULT_SEED_FILE]):
        load_seed(kb, path, overwrite=overwrite, log=log)
    return kb.stats()
