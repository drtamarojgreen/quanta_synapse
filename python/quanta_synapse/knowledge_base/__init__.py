"""TissDB-backed knowledge base for agents working across Quanta repositories.

Quick start::

    from quanta_synapse.knowledge_base import KnowledgeBase
    kb = KnowledgeBase()                       # settings from QS_KB_* env vars
    print(kb.format_briefing("quanta_synapse"))  # read before working
    kb.record_task(project="quanta_synapse", title="Add X", summary="...",
                   lessons=["Run make clean after editing headers"])
"""

from .knowledge_base import KBConfig, KnowledgeBase, KnowledgeBaseError
from .tissdb_client import TissDBClient, TissDBError, tissql_literal
from . import schema

__all__ = ["KBConfig", "KnowledgeBase", "KnowledgeBaseError", "TissDBClient",
           "TissDBError", "tissql_literal", "schema"]
