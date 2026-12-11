"""Minimal, dependency-free HTTP client for a TissDB server (quanta_tissu).

Only the Python standard library is used, matching the rest of quanta_synapse.

TissDB behaviours this client accounts for (verified against the server in
quanta_tissu/tissdb):

* Every endpoint except ``/_health`` needs ``Authorization: Bearer <token>``.
* The ``params`` field of a query body is ignored by the HTTP server, so
  values must be inlined into TissQL. Use :func:`tissql_literal` to quote them.
* ``LIMIT`` is accepted by the parser but not applied; callers limit results.
* ``PUT /<db>/<collection>/<id>`` replaces the whole document.
* Writing to a collection that does not exist is logged to the write-ahead
  log *before* the server notices the collection is missing; on the next
  restart the WAL replay fails and the database will not start. This client
  therefore refuses writes to collections it has not confirmed exist.
* Creating an index makes the server fail to restart, so no index helper
  is exposed.
"""

import json
import re
import urllib.error
import urllib.request

# Document and collection names travel in the URL path and are not URL-decoded
# by the server, so they are restricted to characters that need no escaping.
_NAME_RE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.\-]{0,127}$")
_IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")


class TissDBError(Exception):
    """Raised when TissDB returns an error or cannot be reached."""

    def __init__(self, message, status=None, body=None):
        super().__init__(message)
        self.status = status
        self.body = body


def validate_name(name, what="name"):
    """Return ``name`` if it is safe to use in a URL path, else raise ValueError."""
    if not isinstance(name, str) or not _NAME_RE.match(name):
        raise ValueError(
            f"Invalid {what} {name!r}: use 1-128 characters from A-Z a-z 0-9 _ . - "
            "and do not start with '.' or '-'"
        )
    return name


def validate_identifier(name):
    """Return ``name`` if it is a valid TissQL identifier (field/collection)."""
    if not isinstance(name, str) or not _IDENT_RE.match(name):
        raise ValueError(f"Invalid TissQL identifier {name!r}")
    return name


def tissql_literal(value):
    """Render a Python value as a TissQL literal.

    Strings are single-quoted with embedded quotes doubled, which is the only
    escape the TissQL tokenizer understands.
    """
    if value is None:
        return "NULL"
    if isinstance(value, bool):
        return "TRUE" if value else "FALSE"
    if isinstance(value, (int, float)):
        if value != value or value in (float("inf"), float("-inf")):
            raise ValueError("NaN/Infinity cannot be used in TissQL")
        return repr(value) if isinstance(value, float) else str(value)
    if isinstance(value, str):
        return "'" + value.replace("'", "''") + "'"
    raise TypeError(f"Unsupported TissQL literal type: {type(value).__name__}")


class TissDBClient:
    """Thin wrapper over the TissDB REST API for a single database."""

    def __init__(self, host="127.0.0.1", port=9876, database="knowledge_base",
                 token="static_test_token", timeout=10.0, scheme="http"):
        self.base_url = f"{scheme}://{host}:{int(port)}"
        self.database = validate_name(database, "database name")
        self.token = token
        self.timeout = timeout
        self._known_collections = set()

    # ------------------------------------------------------------------ HTTP
    def _request(self, method, path, body=None, auth=True):
        data = None
        headers = {}
        if body is not None:
            data = body if isinstance(body, bytes) else json.dumps(body).encode("utf-8")
            headers["Content-Type"] = "application/json"
        if auth:
            headers["Authorization"] = f"Bearer {self.token}"
        req = urllib.request.Request(self.base_url + path, data=data,
                                     headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                return resp.status, resp.read().decode("utf-8")
        except urllib.error.HTTPError as e:
            text = e.read().decode("utf-8", errors="replace")
            return e.code, text
        except (urllib.error.URLError, OSError) as e:
            raise TissDBError(f"Cannot reach TissDB at {self.base_url}: {e}") from e

    @staticmethod
    def _raise_for(status, text, action):
        raise TissDBError(f"{action} failed with HTTP {status}: {text.strip()}",
                          status=status, body=text)

    # ---------------------------------------------------------------- server
    def health(self):
        """Return True if the server answers its health check."""
        try:
            status, _ = self._request("GET", "/_health", auth=False)
        except TissDBError:
            return False
        return status == 200

    def list_databases(self):
        status, text = self._request("GET", "/_databases")
        if status != 200:
            self._raise_for(status, text, "Listing databases")
        return json.loads(text)

    def database_exists(self):
        return self.database in self.list_databases()

    def create_database(self):
        """Create the database (idempotent: an existing one is left alone)."""
        if self.database_exists():
            return False
        status, text = self._request("PUT", f"/{self.database}")
        if status not in (200, 201):
            self._raise_for(status, text, f"Creating database '{self.database}'")
        return True

    # ----------------------------------------------------------- collections
    def list_collections(self):
        status, text = self._request("GET", f"/{self.database}/_collections")
        if status != 200:
            self._raise_for(status, text, "Listing collections")
        names = json.loads(text)
        self._known_collections = set(names)
        return names

    def create_collection(self, name):
        """Create a collection (idempotent). Returns True if newly created."""
        validate_identifier(name)
        status, text = self._request("PUT", f"/{self.database}/{name}")
        if status not in (200, 201):
            self._raise_for(status, text, f"Creating collection '{name}'")
        self._known_collections.add(name)
        return status == 201

    def _ensure_collection_exists(self, name):
        validate_identifier(name)
        if name in self._known_collections:
            return
        if name not in self.list_collections():
            raise TissDBError(
                f"Collection '{name}' does not exist in database '{self.database}'. "
                "Refusing to write: TissDB would log the write and then fail to restart. "
                "Run the knowledge base setup first."
            )

    # ------------------------------------------------------------- documents
    def get(self, collection, doc_id):
        """Return the document as a dict (``_id`` included) or None if missing."""
        validate_identifier(collection)
        validate_name(doc_id, "document id")
        status, text = self._request("GET", f"/{self.database}/{collection}/{doc_id}")
        if status == 404:
            return None
        if status != 200:
            self._raise_for(status, text, f"Reading {collection}/{doc_id}")
        return json.loads(text)

    def put(self, collection, doc_id, document):
        """Create or fully replace a document."""
        self._ensure_collection_exists(collection)
        validate_name(doc_id, "document id")
        body = {k: v for k, v in document.items() if k != "_id"}
        status, text = self._request("PUT", f"/{self.database}/{collection}/{doc_id}", body)
        if status != 200:
            self._raise_for(status, text, f"Writing {collection}/{doc_id}")
        return doc_id

    def delete(self, collection, doc_id):
        """Delete a document. Returns False if it did not exist."""
        self._ensure_collection_exists(collection)
        validate_name(doc_id, "document id")
        status, text = self._request("DELETE", f"/{self.database}/{collection}/{doc_id}")
        if status == 404:
            return False
        if status not in (200, 204):
            self._raise_for(status, text, f"Deleting {collection}/{doc_id}")
        return True

    def query(self, tissql):
        """Run a TissQL query against the database and return a list of dicts.

        Use :func:`tissql_literal` for every value placed in the query.
        """
        status, text = self._request("POST", f"/{self.database}/_query", {"query": tissql})
        if status != 200:
            self._raise_for(status, text, "Query")
        return json.loads(text)

    def select(self, collection, where=None, order_by=None, descending=False):
        """Build and run ``SELECT * FROM collection [WHERE ...] [ORDER BY ...]``.

        ``where`` maps field names to values; values that are lists/tuples
        become an OR group. All conditions are ANDed.
        """
        validate_identifier(collection)
        sql = f"SELECT * FROM {collection}"
        clauses = []
        for field, value in (where or {}).items():
            validate_identifier(field)
            if isinstance(value, (list, tuple, set)):
                values = list(value)
                if not values:
                    return []
                ors = " OR ".join(f"{field} = {tissql_literal(v)}" for v in values)
                clauses.append(f"({ors})" if len(values) > 1 else ors)
            else:
                clauses.append(f"{field} = {tissql_literal(value)}")
        if clauses:
            sql += " WHERE " + " AND ".join(clauses)
        if order_by:
            validate_identifier(order_by)
            sql += f" ORDER BY {order_by} {'DESC' if descending else 'ASC'}"
        return self.query(sql)
