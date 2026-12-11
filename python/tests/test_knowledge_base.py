"""Tests for quanta_synapse.knowledge_base.

Unit tests use an in-memory stand-in for TissDB and always run. Integration
tests run when QS_KB_TEST_PORT points at a TissDB server whose database
QS_KB_DB (default kb_test) is disposable; scripts/test_knowledge_base.sh
starts one.
"""

import copy
import os
import secrets
import sys

from quanta_synapse.knowledge_base import KBConfig, KnowledgeBase, KnowledgeBaseError, schema
from quanta_synapse.knowledge_base.bootstrap import DEFAULT_SEED_FILE, bootstrap
from quanta_synapse.knowledge_base.sql_script import (
    SqlScriptError, edited_template_entries, installed_templates, load_script_file,
    parse_script, run_script, validate_script)
from quanta_synapse.knowledge_base.scaffold import (
    ScaffoldError, project_names, render, safe_relative_path, scaffold)
from quanta_synapse.knowledge_base.tissdb_client import (
    TissDBClient, TissDBError, tissql_literal, validate_name)
from tests.test_unit import SimpleUnitTester


class FakeClient:
    """In-memory imitation of TissDBClient (exact-match select semantics)."""

    def __init__(self):
        self.database = "fake"
        self.base_url = "fake://"
        self.collections = {}
        self.db_created = False

    def health(self):
        return True

    def database_exists(self):
        return self.db_created

    def create_database(self):
        created = not self.db_created
        self.db_created = True
        return created

    def list_collections(self):
        return list(self.collections)

    def create_collection(self, name):
        created = name not in self.collections
        self.collections.setdefault(name, {})
        return created

    def get(self, coll, doc_id):
        doc = self.collections.get(coll, {}).get(doc_id)
        return None if doc is None else dict(copy.deepcopy(doc), _id=doc_id)

    def put(self, coll, doc_id, doc):
        if coll not in self.collections:
            raise TissDBError(f"Collection '{coll}' does not exist")
        validate_name(doc_id)
        self.collections[coll][doc_id] = copy.deepcopy({k: v for k, v in doc.items() if k != "_id"})
        return doc_id

    def delete(self, coll, doc_id):
        return self.collections.get(coll, {}).pop(doc_id, None) is not None

    def select(self, coll, where=None, order_by=None, descending=False):
        out = []
        for doc_id, doc in self.collections.get(coll, {}).items():
            ok = True
            for field, value in (where or {}).items():
                allowed = list(value) if isinstance(value, (list, tuple, set)) else [value]
                if doc.get(field) not in allowed:
                    ok = False
            if ok:
                out.append(dict(copy.deepcopy(doc), _id=doc_id))
        return out


def _raises(exc, fn):
    try:
        fn()
    except exc:
        return True
    return False


def _fake_kb():
    kb = KnowledgeBase(config=KBConfig(), client=FakeClient())
    kb.ensure_schema()
    return kb


# ------------------------------------------------------------------ unit tests
def test_tissql_literal_quoting():
    assert tissql_literal("plain") == "'plain'"
    assert tissql_literal("it's") == "'it''s'"
    assert tissql_literal("'; DELETE FROM x; --") == "'''; DELETE FROM x; --'"
    assert tissql_literal(5) == "5" and tissql_literal(2.5) == "2.5"
    assert tissql_literal(True) == "TRUE" and tissql_literal(None) == "NULL"
    assert _raises(ValueError, lambda: tissql_literal(float("nan")))


def test_name_validation():
    assert validate_name("rule-20261211-abc.1_x") == "rule-20261211-abc.1_x"
    for bad in ["", "../x", "a/b", "a b", ".hidden", "-x", "a?b", "a%20", None]:
        assert _raises(ValueError, lambda: validate_name(bad)), bad


def test_tag_encoding_matches_cpp():
    tags = [" Git ", "build output", "git", "C++", "naïve", "a,b"]
    assert schema.encode_tags(tags) == ",git,build-output,c++,nave,a,b,"
    assert schema.decode_tags(",git,ci,") == ["git", "ci"]
    assert schema.encode_tags([]) == "" and schema.decode_tags("") == []


def test_config_from_env():
    cfg = KBConfig.from_env({"QS_KB_HOST": "h", "QS_KB_PORT": "1234", "QS_KB_DB": "d"})
    assert (cfg.host, cfg.port, cfg.database) == ("h", 1234, "d")
    assert KBConfig.from_env({}).port == 9876


def test_entry_lifecycle_fake():
    kb = _fake_kb()
    eid = kb.add_entry("rule", "No force push", body="Ever.", scope="proj", tags=["Git"])
    e = kb.get_entry(eid)
    assert e["priority"] == 9 and e["tags"] == ["git"] and e["version"] == 1
    assert _raises(KnowledgeBaseError, lambda: kb.add_entry("rule", "dup", entry_id=eid))
    assert _raises(ValueError, lambda: kb.add_entry("commandment", "x"))
    assert _raises(ValueError, lambda: kb.add_entry("rule", "  "))
    assert _raises(ValueError, lambda: kb.add_entry("rule", "x", priority=11))
    e = kb.update_entry(eid, expected_version=1, priority=10)
    assert e["version"] == 2 and e["priority"] == 10
    assert _raises(KnowledgeBaseError, lambda: kb.update_entry(eid, expected_version=1, priority=1))
    assert _raises(ValueError, lambda: kb.update_entry(eid, created_at="x"))
    e = kb.deprecate_entry(eid, reason="obsolete")
    assert e["status"] == "deprecated" and "obsolete" in e["body"]
    assert kb.find_entries(project="proj") == []


def test_find_and_guidance_fake():
    kb = _fake_kb()
    g1 = kb.add_entry("guideline", "Global guideline", tags=["style"], priority=4)
    r1 = kb.add_entry("rule", "Project rule about Testing", scope="proj", tags=["testing"])
    kb.add_entry("rule", "Other project rule", scope="other")
    ids = [e["id"] for e in kb.find_entries(project="proj")]
    assert ids == [r1, g1]  # sorted by priority
    assert [e["id"] for e in kb.find_entries(project="proj", include_global=False)] == [r1]
    assert [e["id"] for e in kb.find_entries(text="testing RULE")] == [r1]
    assert [e["id"] for e in kb.find_entries(tags=["style"])] == [g1]
    assert len(kb.find_entries(limit=1)) == 1
    g = kb.guidance()
    assert [e["id"] for e in g["guideline"]] == [g1] and g["rule"] == []


def test_tasks_and_briefing_fake():
    kb = _fake_kb()
    kb.register_project("proj", repository="https://x", languages=["python"])
    kb.register_project("proj", test_cmd="make test")
    p = kb.get_project("proj")
    assert p["repository"] == "https://x" and p["test_cmd"] == "make test"
    assert p["languages"] == ["python"]
    assert _raises(ValueError, lambda: kb.register_project("global"))
    tid = kb.record_task("proj", "Did a thing", "Summary here", agent="a1",
                         lessons=["Lesson A", ""], tags=["x"], promote_lessons=True)
    t = kb.get_task(tid)
    assert t["lessons"] == ["Lesson A"] and len(t["related_entries"]) == 1
    assert kb.get_entry(t["related_entries"][0])["source_task"] == tid
    assert _raises(ValueError, lambda: kb.record_task("proj", "t", "s", outcome="great"))
    general = kb.record_task("proj", "General lesson", "s", lessons=["Applies everywhere"],
                             promote_lessons=True, lessons_scope=schema.GLOBAL_SCOPE)
    assert kb.get_entry(kb.get_task(general)["related_entries"][0])["scope"] == "global"
    assert [x["id"] for x in kb.find_tasks(agent="a1", text="thing")] == [tid]
    assert kb.find_tasks(since="2999-01-01T00:00:00Z") == []
    text = kb.format_briefing("proj")
    assert text.startswith("# Knowledge base briefing: proj")
    assert "## Suggestions" in text and "Lesson: Lesson A" in text and "make test" in text


def test_seed_file_loads_and_is_idempotent_fake():
    kb = _fake_kb()
    logs = []
    bootstrap(kb, seed_files=[DEFAULT_SEED_FILE], log=logs.append)
    count = len(kb.client.collections[schema.ENTRIES])
    assert count > 5 and kb.get_project("quanta_tissu") is not None
    kb.update_entry("seed-rule-no-secrets", body="edited by an agent")
    bootstrap(kb, seed_files=[DEFAULT_SEED_FILE], log=logs.append)
    assert kb.get_entry("seed-rule-no-secrets")["body"] == "edited by an agent"
    assert len(kb.client.collections[schema.ENTRIES]) == count


# ------------------------------------------------------- SQL template scripts
TESTING_TEMPLATE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                                "knowledge_base", "templates", "testing", "testing_kb.tissql")

_ENTRY_COLS = ("template, kind, title, body, scope, tags, priority, status, author, "
               "source_task, superseded_by, version, created_at, updated_at")


def _entry_insert(template="demo", kind="rule", tags=",a,", version="1"):
    return (f"INSERT INTO kb_entries ({_ENTRY_COLS}) VALUES ('{template}', '{kind}', 'T', 'B', "
            f"'global', '{tags}', 5, 'active', 'x', '', '', {version}, 'd', 'd');")


def _script(body, header="-- @template: demo\n-- @collection: kb_demo\n"):
    return parse_script(header + body, path="t.tissql")


def test_sql_split_strings_comments_directives():
    sc = _script("-- a comment; with a semicolon\n"
                 "INSERT INTO kb_demo (template, a) VALUES ('demo', 'x;y -- not a comment');\n"
                 "UPDATE kb_demo SET a = 'it''s' WHERE template = 'demo'\n;\n"
                 "DELETE FROM kb_demo WHERE template = 'demo'")
    assert sc.template == "demo" and sc.collections == ["kb_demo"]
    assert [s.verb for s in sc.statements] == ["INSERT", "UPDATE", "DELETE"]
    assert sc.statements[0].values == ["'demo'", "'x;y -- not a comment'"]
    assert sc.statements[1].text == "UPDATE kb_demo SET a = 'it''s' WHERE template = 'demo'"
    assert [s.line for s in sc.statements] == [4, 5, 7]
    assert "comment" not in sc.statements[0].text.split("VALUES")[0]


def test_sql_multiline_strings_keep_line_numbers():
    sc = _script("INSERT INTO kb_demo (template, a) VALUES ('demo', 'line1\nline2\nline3');\n"
                 "DELETE FROM kb_demo WHERE template = 'demo';")
    assert "line1\nline2\nline3" in sc.statements[0].text
    assert sc.statements[1].line == 6


def test_sql_rejects_tissql_pitfalls():
    bad = {
        "negative": "INSERT INTO kb_demo (template, n) VALUES ('demo', -1);",
        "id column": "INSERT INTO kb_demo (template, _id) VALUES ('demo', 'x');",
        "unterminated": "INSERT INTO kb_demo (template) VALUES ('demo);",
        "count mismatch": "INSERT INTO kb_demo (template, a) VALUES ('demo');",
        "verb": "DROP TABLE kb_demo;",
        "no columns": "INSERT INTO kb_demo VALUES ('demo');",
    }
    for label, body in bad.items():
        assert _raises(SqlScriptError, lambda: _script(body)), label
    # a minus inside a string or between identifiers is fine
    _script("INSERT INTO kb_demo (template, a) VALUES ('demo', '-1 and --x');")


def test_sql_validation_protects_data():
    ok = _script("DELETE FROM kb_entries WHERE template = 'demo';\n" + _entry_insert())
    assert validate_script(ok)
    bad = {
        "undeclared collection": "INSERT INTO kb_other (template) VALUES ('demo');",
        "insert into projects": "INSERT INTO kb_projects (template) VALUES ('demo');",
        "missing marker": "INSERT INTO kb_demo (a) VALUES ('x');",
        "wrong marker": "INSERT INTO kb_demo (template) VALUES ('other');",
        "unscoped delete": "DELETE FROM kb_entries WHERE kind = 'rule';",
        "delete everything": "DELETE FROM kb_entries;",
        "other template's rows": "UPDATE kb_entries SET a = 'x' WHERE template = 'other';",
        "bad kind": _entry_insert(kind="law"),
        "bad tags": _entry_insert(tags="A,b"),
        "version": _entry_insert(version="2"),
        "missing entry column": "INSERT INTO kb_entries (template, kind) VALUES ('demo', 'rule');",
    }
    for label, body in bad.items():
        assert _raises(SqlScriptError, lambda: validate_script(_script(body))), label
    assert _raises(SqlScriptError, lambda: validate_script(_script(_entry_insert(), header="")))
    core_decl = "-- @template: demo\n-- @collection: kb_entries\n"
    assert _raises(SqlScriptError, lambda: validate_script(_script(_entry_insert(), core_decl)))
    # spacing in the WHERE guard does not matter
    validate_script(_script("DELETE FROM kb_entries WHERE template='demo';"))


def testing_template_counts():
    """Rows per collection that the testing template inserts (derived, not pinned)."""
    counts = {}
    for st in load_script_file(TESTING_TEMPLATE).statements:
        if st.verb == "INSERT":
            counts[st.collection] = counts.get(st.collection, 0) + 1
    return counts


def test_testing_template_sdd_tooling_in_sync():
    import subprocess
    sync = os.path.join(os.path.dirname(TESTING_TEMPLATE), "sync_artifacts.py")
    proc = subprocess.run([sys.executable, sync, "--check"], capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    artifacts = {dict(zip(s.columns, s.values))["artifact"].strip("'")
                 for s in load_script_file(TESTING_TEMPLATE).statements
                 if s.verb == "INSERT" and s.collection == "kb_test_artifacts"}
    assert {"sdd-card-runner-source", "sdd-makefile", "sdd-detect-facts", "sdd-gitignore"} <= artifacts


def test_testing_template_is_valid():
    sc = load_script_file(TESTING_TEMPLATE)
    assert validate_script(sc)
    assert sc.template == "testing"
    assert set(sc.collections) == {"kb_test_methods", "kb_test_artifacts", "kb_test_suites", "kb_sdd_facts"}
    inserts = [s for s in sc.statements if s.verb == "INSERT"]
    methods = {dict(zip(s.columns, s.values))["method"].strip("'")
               for s in inserts if s.collection == "kb_test_methods"}
    assert methods == {"sdd", "bdd", "unit", "integration"}
    # every artifact and suite points at a method defined in the template
    for s in inserts:
        if s.collection in ("kb_test_artifacts", "kb_test_suites"):
            assert dict(zip(s.columns, s.values))["method"].strip("'") in methods
    # every artifact listed by a method exists
    artifacts = {dict(zip(s.columns, s.values))["artifact"].strip("'")
                 for s in inserts if s.collection == "kb_test_artifacts"}
    for s in inserts:
        if s.collection == "kb_test_methods":
            listed = dict(zip(s.columns, s.values))["artifacts"].strip("'").split(",")
            assert set(listed) <= artifacts, set(listed) - artifacts
    keys = [dict(zip(s.columns, s.values))["template_key"] for s in inserts
            if s.collection == "kb_entries"]
    assert len(keys) == len(set(keys))


def test_template_load_with_fake_server():
    kb = _fake_kb()

    class Queries:
        sent = []

    def fake_query(sql):
        Queries.sent.append(sql)
        return [{"_id": "summary", "inserted_count": 1}] if sql.startswith("INSERT") else []
    kb.client.query = fake_query
    sc = _script("DELETE FROM kb_demo WHERE template = 'demo';\n"
                 "INSERT INTO kb_demo (template, a) VALUES ('demo', 'x');")
    counts = run_script(kb, sc, log=lambda *_: None)
    assert counts["inserted"] == 1 and len(Queries.sent) == 2
    assert "kb_demo" in kb.client.collections  # created before any statement ran
    assert kb.client.get(schema.META, "template-demo")["template"] == "demo"
    assert installed_templates(kb)[0]["template"] == "demo"
    # dry run never touches the client
    Queries.sent.clear()
    run_script(kb, sc, dry_run=True, log=lambda *_: None)
    assert Queries.sent == []


# ------------------------------------------------- test framework templates
TF_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                      "knowledge_base", "templates", "test_frameworks")
TF_LANGUAGES = ("cpp", "python", "ruby", "php", "typescript", "go")


def test_tf_generated_templates_are_current_and_valid():
    import subprocess
    build = os.path.join(TF_DIR, "build.py")
    proc = subprocess.run([sys.executable, build, "--check"], capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
    names = ["base"] + list(TF_LANGUAGES)
    for name in names:
        sc = load_script_file(os.path.join(TF_DIR, f"test_framework_{name}.tissql"))
        assert validate_script(sc) and sc.template == f"test_framework_{name}"
    # every language has a stack row, files and steps
    for lang in TF_LANGUAGES:
        sc = load_script_file(os.path.join(TF_DIR, f"test_framework_{lang}.tissql"))
        colls = [s.collection for s in sc.statements if s.verb == "INSERT"]
        assert colls.count("kb_tf_languages") >= 1, lang
        assert colls.count("kb_tf_files") >= 5, lang
        assert colls.count("kb_tf_steps") >= 3, lang


def test_tf_project_names_and_render():
    names = project_names("My-Cool Project!")
    assert names == {"{{project}}": "my_cool_project", "{{Project}}": "MyCoolProject",
                     "{{PROJECT}}": "MY_COOL_PROJECT"}
    assert project_names("2fast")["{{project}}"] == "p_2fast"
    assert _raises(ScaffoldError, lambda: project_names("!!!"))
    assert render("src/{{project}}/{{Project}}.{{PROJECT}}", names) == \
        "src/my_cool_project/MyCoolProject.MY_COOL_PROJECT"


def test_tf_safe_relative_path():
    assert safe_relative_path("src/a/b.py") == os.path.join("src", "a", "b.py")
    for bad in ["", "/etc/passwd", "../x", "a/../../x", "./a", "C:/x", "\\\\server\\x"]:
        assert _raises(ScaffoldError, lambda: safe_relative_path(bad)), bad


def _tf_fake_kb(files):
    kb = _fake_kb()
    for c in ("kb_tf_languages", "kb_tf_files", "kb_tf_steps"):
        kb.client.create_collection(c)
    kb.client.put("kb_tf_languages", "s1", {"language": "py", "variant": "standard", "name": "Py",
                                            "test_cmd": "run", "install_cmd": ""})
    for i, (path, text) in enumerate(files, 1):
        kb.client.put("kb_tf_files", f"f{i}", {"language": "py", "variant": "standard",
                                               "path": path, "skeleton": text, "sort_order": i})
    return kb


def test_tf_scaffold_writes_renders_and_protects():
    import tempfile
    kb = _tf_fake_kb([("src/{{project}}/x.py", "name = '{{Project}}'\\n"), ("README", "hi")])
    with tempfile.TemporaryDirectory() as tmp:
        dest = os.path.join(tmp, "Demo App")
        result = scaffold(kb, "py", dest)
        assert result["files"] == [os.path.join("src", "demo_app", "x.py"), "README"]
        with open(os.path.join(dest, "src", "demo_app", "x.py")) as f:
            assert f.read() == "name = 'DemoApp'\\n"
        # existing files are not overwritten without force, and nothing is written
        assert _raises(ScaffoldError, lambda: scaffold(kb, "py", dest))
        scaffold(kb, "py", dest, force=True)
        assert _raises(ScaffoldError, lambda: scaffold(kb, "py", dest, variant="nope"))
    evil = _tf_fake_kb([("../escape.txt", "x")])
    with tempfile.TemporaryDirectory() as tmp:
        assert _raises(ScaffoldError, lambda: scaffold(evil, "py", os.path.join(tmp, "p")))
        assert not os.path.exists(os.path.join(tmp, "escape.txt"))


# ----------------------------------------------------------- integration tests
def _real_kb():
    cfg = KBConfig.from_env()
    cfg.port = int(os.environ["QS_KB_TEST_PORT"])
    if "QS_KB_DB" not in os.environ:
        cfg.database = "kb_test"
    return KnowledgeBase(cfg)


def test_integration_setup_and_seed():
    kb = _real_kb()
    assert kb.is_available()
    bootstrap(kb, log=lambda *_: None)
    bootstrap(kb, log=lambda *_: None)
    assert kb.schema_info()["schema_version"] == schema.SCHEMA_VERSION
    assert kb.get_entry("seed-rule-no-secrets") is not None


def test_integration_refuses_missing_collection():
    kb = _real_kb()
    assert _raises(TissDBError, lambda: kb.client.put("no_such_collection", "x", {"a": 1}))
    assert _raises(TissDBError, lambda: kb.client.delete("no_such_collection", "x"))


def test_integration_round_trip_and_queries():
    kb = _real_kb()
    run = secrets.token_hex(4)  # unique per run so the suite can be re-run
    project = f"py_test_{run}"
    title = f"Py rule {run}: it's \"quoted\" — ünïcode _%"
    eid = kb.add_entry("rule", title, body="a\nb\\c", scope=project, tags=["py_tag"])
    e = kb.get_entry(eid)
    assert e["title"] == title and e["body"] == "a\nb\\c"
    # '_' and '%' must not act as wildcards in our filters
    assert kb.find_entries(tags=["pyxtag"]) == []
    assert [x["id"] for x in kb.find_entries(project=project, include_global=False)] == [eid]
    assert [x["id"] for x in kb.find_entries(text=f"QUOTED {run} ünïcode _%")] == [eid]
    # an injection attempt is treated as a plain value, not as TissQL
    assert kb.find_entries(project="x' OR kind = 'rule", include_global=False) == []
    assert kb.client.select(schema.ENTRIES, {"scope": "x' OR scope = 'global"}) == []


def test_integration_record_task_for_cpp():
    kb = _real_kb()
    tid = kb.record_task("py_test_project", "Python cross-language task",
                         "Written by Python: it's \"quoted\" ünicode", agent="py-agent",
                         files_changed=["a.py"], lessons=["Python lesson one", "Python lesson two"],
                         tags=["Python", "cross language"])
    with open(os.environ.get("QS_KB_PY_TASK_FILE", os.devnull), "w") as f:
        f.write(tid)
    assert kb.get_task(tid)["files_changed"] == ["a.py"]


def test_integration_reads_cpp_task():
    tid = os.environ.get("QS_KB_CPP_TASK_ID")
    if not tid:
        return
    t = _real_kb().get_task(tid)
    assert t is not None and t["agent"] == "cpp-test-agent"
    assert t["lessons"] == ["Always quote TissQL literals"] and t["outcome"] == "partial"
    assert t["files_changed"] == ["cpp/src/a.cpp"]


def test_integration_testing_template():
    kb = _real_kb()
    sc = load_script_file(TESTING_TEMPLATE)
    first = run_script(kb, sc, log=lambda *_: None)
    second = run_script(kb, sc, log=lambda *_: None)  # idempotent
    assert first["inserted"] == second["inserted"] == second["deleted"] > 40
    expected = testing_template_counts()
    counts = {c: len(kb.client.select(c, {"template": "testing"})) for c in expected}
    assert counts == expected and expected["kb_test_methods"] == 4, (counts, expected)
    # template rows work with the normal interfaces
    text = kb.format_briefing("quanta_tissu", tags=["testing"])
    assert "No step definition found" in text and "## Rules (must follow)" in text
    skel = kb.client.select("kb_test_artifacts", {"artifact": "sdd-card"})[0]["skeleton"]
    assert skel.startswith("// @Card: measure_<property>") and "// @Facts <property>.facts" in skel
    assert "health::run_card" in skel and ">= min_score" in skel
    # agent edits to template entries are protected
    rule_id = kb.client.select("kb_entries", {"template_key": "sdd-compile-cards"})[0]["_id"]
    kb.update_entry(rule_id, priority=8)
    assert edited_template_entries(kb, "testing") == [rule_id]
    assert _raises(SqlScriptError, lambda: run_script(kb, sc, log=lambda *_: None))
    run_script(kb, sc, force=True, log=lambda *_: None)
    assert edited_template_entries(kb, "testing") == []


def test_integration_tf_scaffold_stdlib_python_and_run():
    import subprocess
    import tempfile
    kb = _real_kb()
    for name in ("base", "python"):
        run_script(kb, load_script_file(os.path.join(TF_DIR, f"test_framework_{name}.tissql")),
                   force=True, log=lambda *_: None)
    with tempfile.TemporaryDirectory() as tmp:
        project = os.path.join(tmp, "demo_stdlib")
        result = scaffold(kb, "python", project, variant="stdlib")
        assert "run_tests.py" in result["files"]
        proc = subprocess.run([sys.executable, "run_tests.py"], cwd=project,
                              capture_output=True, text=True, timeout=120)
        assert proc.returncode == 0, proc.stderr[-2000:]
        assert "OK" in proc.stderr


def _errors_as_failures(fn):
    """SimpleUnitTester only records AssertionError; report other errors too."""
    def wrapper():
        try:
            fn()
        except AssertionError:
            raise
        except Exception as e:  # noqa: BLE001 - surface any error as a test failure
            raise AssertionError(f"{type(e).__name__}: {e}") from e
    wrapper.__name__ = fn.__name__
    return wrapper


def run_kb_tests():
    tester = SimpleUnitTester()
    print("Running Knowledge Base Tests...")
    tests = [test_tissql_literal_quoting, test_name_validation, test_tag_encoding_matches_cpp,
             test_config_from_env, test_entry_lifecycle_fake, test_find_and_guidance_fake,
             test_tasks_and_briefing_fake, test_seed_file_loads_and_is_idempotent_fake,
             test_sql_split_strings_comments_directives, test_sql_multiline_strings_keep_line_numbers,
             test_sql_rejects_tissql_pitfalls, test_sql_validation_protects_data,
             test_testing_template_is_valid, test_testing_template_sdd_tooling_in_sync,
             test_template_load_with_fake_server,
             test_tf_generated_templates_are_current_and_valid, test_tf_project_names_and_render,
             test_tf_safe_relative_path, test_tf_scaffold_writes_renders_and_protects]
    if os.environ.get("QS_KB_TEST_PORT"):
        tests += [test_integration_setup_and_seed, test_integration_refuses_missing_collection,
                  test_integration_round_trip_and_queries, test_integration_record_task_for_cpp,
                  test_integration_reads_cpp_task, test_integration_testing_template,
                  test_integration_tf_scaffold_stdlib_python_and_run]
    else:
        print("  (integration tests skipped: set QS_KB_TEST_PORT or run "
              "scripts/test_knowledge_base.sh)")
    for t in tests:
        tester.run_test(_errors_as_failures(t))
    summary, ok = tester.get_summary()
    print(summary)
    return ok


if __name__ == "__main__":
    import sys
    sys.exit(0 if run_kb_tests() else 1)
