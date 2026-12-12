// Tests for the knowledge base C++ interface.
//
// Unit tests always run. Integration tests run when QS_KB_TEST_PORT is set and
// expect a TissDB server there whose database QS_KB_DB (default kb_test) is
// disposable. scripts/test_knowledge_base.sh starts such a server.
//
// Cross-language checks: if QS_KB_PY_TASK_ID is set, the task written by the
// Python tests is read back; the id of a task written here is printed as
// "CPP_TASK_ID=<id>" for the Python side to verify.

#include "knowledge_base/Connector.h"
#include "knowledge_base/KnowledgeBase.h"
#include "knowledge_base/Review.h"
#include "knowledge_base/ReviewApp.h"
#include "knowledge_base/ReviewConfig.h"
#include "knowledge_base/ReviewEditor.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace quanta::kb;

namespace {

int g_run = 0, g_failed = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) throw std::runtime_error(std::string("CHECK failed: ") + #cond + \
                                              " (line " + std::to_string(__LINE__) + ")"); \
    } while (0)

template <typename Ex>
bool throws(const std::function<void()>& f) {
    try {
        f();
    } catch (const Ex&) {
        return true;
    } catch (...) {
        return false;
    }
    return false;
}

void runTest(const std::string& name, const std::function<void()>& fn) {
    ++g_run;
    try {
        fn();
        std::cout << "  - PASS: " << name << "\n";
    } catch (const std::exception& e) {
        ++g_failed;
        std::cout << "  - FAIL: " << name << ": " << e.what() << "\n";
    }
}

// ------------------------------------------------------------------ unit tests
void unitTests() {
    std::cout << "Unit tests\n";
    runTest("json round trip", [] {
        Json j = Json::parse(R"({"a":[1,2.5,-3e2,true,false,null],"b":{"c":"d"},"e":""})");
        CHECK(j["a"].asArray().size() == 6);
        CHECK(j["a"].asArray()[1].asNumber() == 2.5);
        CHECK(j["a"].asArray()[2].asNumber() == -300);
        CHECK(j["b"]["c"].asString() == "d");
        CHECK(Json::parse(j.dump()) == j);
        CHECK(Json(5).dump() == "5");
        CHECK(Json(0.25).dump() == "0.25");
    });
    runTest("json string escapes and unicode", [] {
        std::string s = "quote\" back\\ nl\n tab\t ctl\x01 \xc3\xa9";
        Json j = Json(s);
        CHECK(j.dump() == "\"quote\\\" back\\\\ nl\\n tab\\t ctl\\u0001 \xc3\xa9\"");
        CHECK(Json::parse(j.dump()).asString() == s);
        CHECK(Json::parse(R"("\u00e9\u65e5\ud83d\ude00")").asString() ==
              "\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80");
    });
    runTest("json rejects malformed input", [] {
        for (const char* bad : {"", "{", "[1,]", "{\"a\" 1}", "\"abc", "tru", "01x", "\"\\ud800\"",
                                "{\"a\":1} x"}) {
            CHECK(throws<JsonParseError>([&] { Json::parse(bad); }));
        }
    });
    runTest("json escapes, separators and type errors", [] {
        CHECK(Json(std::string("\b\f\r")).dump() == "\"\\b\\f\\r\"");
        CHECK(Json::parse(R"("\b\f\r\/")").asString() == "\b\f\r/");
        CHECK(Json::parse(R"("\u00E9")").asString() == "\xc3\xa9");   // upper-case hex digits
        CHECK(Json::parse("{ }").asObject().empty() && Json::parse("[ ]").asArray().empty());
        for (const char* bad : {"\"\\ud800\\u0041\"", "\"\\q\"", "\"\\u00G0\"", "{\"a\":1 \"b\":2}", "[1 2]"}) {
            CHECK(throws<JsonParseError>([&] { Json::parse(bad); }));
        }
        CHECK(Json(true).asBool() && !Json(false).asBool());
        CHECK(throws<std::runtime_error>([] { Json(1).asBool(); }));
        CHECK(throws<std::runtime_error>([] { Json("x").asNumber(); }));
    });
    runTest("client reports unreachable, silent and unresolvable servers", [] {
        // A listening socket that never accepts: connect succeeds, no response ever comes.
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0 && ::listen(fd, 4) == 0);
        socklen_t len = sizeof addr;
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
        ClientConfig silent;
        silent.port = ntohs(addr.sin_port);
        silent.timeoutMs = 300;
        TissDBClient client(silent);
        std::string error;
        try {
            client.listDatabases();
        } catch (const TissDBError& e) {
            error = e.what();
        }
        ::close(fd);
        CHECK(error.rfind("Timed out", 0) == 0);
        CHECK(!client.health());  // health() reports instead of throwing
        ClientConfig nowhere;
        nowhere.host = "no-such-host.invalid";
        nowhere.timeoutMs = 2000;
        CHECK(throws<TissDBError>([&] { TissDBClient(nowhere).listDatabases(); }));
    });
    runTest("connector publish is reentrant and rejects bad messages without a server", [] {
        QuantaSynapse synapse;
        ClientConfig dead;
        dead.port = 1;  // nothing listens: a message must be rejected before any request
        dead.timeoutMs = 500;
        KnowledgeBase kb(dead);
        KnowledgeBaseConnector connector(kb, synapse, "kb-test");
        connector.attach();
        std::vector<Json> rejected, briefings;
        synapse.subscribe(topics::kRejected, [&](const Signal& s) { rejected.push_back(Json::parse(s.content)); });
        synapse.subscribe(topics::kBriefing, [&](const Signal& s) {
            CHECK(s.receiver == "agent-1" && s.sender == "kb-test");
            briefings.push_back(Json::parse(s.content));
        });
        synapse.publish(topics::kTaskCompleted, makeSignal("agent-1", topics::kTaskCompleted, Json("not json {")));
        Signal broken = makeSignal("agent-1", topics::kTaskCompleted, Json::Object{});
        broken.content = "{not json";
        synapse.publish(topics::kTaskCompleted, broken);
        Json missing = Json::Object{};
        missing["project"] = "p";
        missing["title"] = "no summary";
        missing["request_id"] = "r1";
        synapse.publish(topics::kTaskCompleted, makeSignal("agent-1", topics::kTaskCompleted, missing));
        Json unknown = missing;
        unknown["summary"] = "s";
        unknown["colour"] = "red";
        synapse.publish(topics::kTaskCompleted, makeSignal("agent-1", topics::kTaskCompleted, unknown));
        Json negative = missing;
        negative.erase("request_id");
        negative["summary"] = "s";
        negative["estimate_minutes"] = -5;
        synapse.publish(topics::kTaskCompleted, makeSignal("agent-1", topics::kTaskCompleted, negative));
        Json request = Json::Object{};
        request["request_id"] = "b1";  // no project
        synapse.publish(topics::kBriefingRequest, makeSignal("agent-1", topics::kBriefingRequest, request));
        CHECK(rejected.size() == 5 && connector.rejected().size() == 5 && connector.recorded().empty());
        CHECK(rejected[2]["request_id"].asString() == "r1" && !rejected[2]["ok"].asBool());
        CHECK(rejected[2]["error"].asString() == "missing fields: summary");
        CHECK(rejected[3]["error"].asString() == "unknown fields: colour");
        CHECK(rejected[4]["error"].asString().find("estimate_minutes") != std::string::npos);
        CHECK(briefings.size() == 1 && briefings[0]["request_id"].asString() == "b1" &&
              briefings[0]["error"].asString() == "missing fields: project");
        CHECK(synapse.getMessagesSent() == 12);  // 6 published + 6 replies, without deadlock
    });
    runTest("review display helpers handle UTF-8", [] {
        CHECK(displayWidth("na\xc3\xafve") == 5);
        CHECK(fitWidth("abc", 5) == "abc  " && fitWidth("abcdef", 4) == "abc\xE2\x80\xA6");
        CHECK(fitWidth("\xc3\xa9\xc3\xa9\xc3\xa9", 2) == "\xc3\xa9\xE2\x80\xA6");  // never splits a code point
        CHECK(fitWidth("a\nb", 3) == "a b");
        CHECK((wrap("one two three", 7) == std::vector<std::string>{"one two", "three"}));
        CHECK((wrap("abcdefghij", 4) == std::vector<std::string>{"abcd", "efgh", "ij"}));
        CHECK((wrap("\xc3\xa9\xc3\xa9\xc3\xa9", 2) == std::vector<std::string>{"\xc3\xa9\xc3\xa9", "\xc3\xa9"}));
        CHECK(sparkline({0, 50, 100}) == "\xE2\x96\x81\xE2\x96\x85\xE2\x96\x88");  // 8 levels: 50 -> 5th
        CHECK(normalizeTitle("  Use Decimal, never FLOAT!  ") == "use decimal never float");
    });
    runTest("review application keys and screens (no server)", [] {
        ReviewReport r;
        r.generatedAt = "2026-12-11T00:00:00Z";
        Finding dup;
        dup.category = "duplicate_entries";
        dup.severity = "medium";
        dup.title = "2 rules titled 'X'";
        dup.keepId = "a";
        dup.mergeIds = {"b"};
        dup.items = {"a", "b"};
        Finding failed;
        failed.category = "unlearned_failures";
        failed.severity = "high";
        failed.title = "1 failed or partial tasks recorded no lesson";
        failed.items = {"t1"};
        r.findings = {failed, dup};
        Entry e;
        e.id = "a";
        e.kind = "rule";
        e.title = "Quote \xe2\x80\x9cliterals\xe2\x80\x9d";
        e.body = "Body text that is long enough to wrap across more than one line of the details pane.";
        e.scope = "global";
        r.entries = {e};
        TaskRecord t;
        t.id = "t1";
        t.title = "Task one";
        t.project = "p";
        t.outcome = "failed";
        t.extra["estimate_minutes"] = 30;
        r.tasks = {t};
        SddSummary s;
        s.project = "p";
        s.outcome = "passed";
        s.hasHealth = true;
        s.health = 90;
        s.history = {80, 90};
        r.sdd = {s};
        r.calibration = {{"agent-x", 0.5, 6}};
        ReviewApp app(nullptr, r);
        auto screen = [&](int w = 100, int h = 20) {
            std::string all;
            for (const auto& l : app.render(w, h)) {
                CHECK(displayWidth(l.text) == static_cast<size_t>(w));  // every line fills the width exactly
                all += l.text + "\n";
            }
            return all;
        };
        CHECK(app.render(100, 20).size() == 20);
        std::string s1 = screen();
        CHECK(s1.find("2 findings (1 high)") != std::string::npos && s1.find("> [HIGH] unlearned_failures") != std::string::npos);
        app.handleKey(keys::kDown);
        app.handleKey(keys::kEnter);
        std::string s2 = screen();
        CHECK(s2.find("> [MEDIUM] duplicate_entries") != std::string::npos && s2.find("Press m to merge into a.") != std::string::npos);
        app.handleKey('m');  // no knowledge base: refused, nothing asked
        CHECK(app.status().find("Read-only") != std::string::npos);
        app.handleKey('s');
        CHECK(app.status() == "Severity: high" && screen().find("duplicate_entries") == std::string::npos);
        app.handleKey('s');
        app.handleKey('s');
        app.handleKey('s');  // back to all severities
        app.handleKey('2');
        std::string s3 = screen();
        CHECK(app.tab() == ReviewApp::Tab::Entries && s3.find("[2 Entries]") != std::string::npos);
        CHECK(s3.find("Body text that is long enough") != std::string::npos);  // details stay open across views
        app.handleKey('/');
        for (char c : std::string("zzz")) app.handleKey(c);
        app.handleKey(keys::kEnter);
        CHECK(screen().find("(nothing to show)") != std::string::npos && screen().find("filter: zzz") != std::string::npos);
        app.handleKey(keys::kEscape);
        CHECK(screen().find("Quote") != std::string::npos);
        app.handleKey(keys::kTab);
        app.handleKey(keys::kEnter);  // Escape closed the details
        std::string s4 = screen();
        CHECK(s4.find("Task one") != std::string::npos && s4.find("estimate_minutes 30") != std::string::npos);
        app.handleKey('4');
        std::string s5 = screen();
        CHECK(s5.find("health 90.0") != std::string::npos && s5.find("x0.500") != std::string::npos);
        app.handleKey('?');
        CHECK(screen().find("Changes ask for confirmation") != std::string::npos);
        app.handleKey('x');  // any key closes help
        CHECK(screen(30, 8).size() > 0 && app.render(10, 3).size() == 8);  // tiny terminals still render
        CHECK(!app.handleKey('q'));
    });
    runTest("review config themes, key names and JSON persistence", [] {
        ReviewConfig cfg;
        cfg.theme = "solarized";
        cfg.staleDays = 45;
        cfg.defaultTab = 2;
        cfg.detailSplitPercent = 65;
        cfg.showDetails = true;
        cfg.showLineNumbers = true;
        cfg.mouseEnabled = false;
        cfg.confirmActions = false;
        cfg.macros["sweep"] = {keys::kDown, keys::kEnter, 'r', 'y', keys::kF10};
        CHECK(isValidTheme("solarized") && !isValidTheme("neon"));
        CHECK(cycleTheme("default", 1) == "solarized" && cycleTheme("default", -1) == "monochrome");
        CHECK(std::string(themeAnsiCode("solarized", ScreenLine::Style::Title)).find("\x1b[") == 0);
        CHECK(nameToKey(keyToName(keys::kPageDown)) == keys::kPageDown && nameToKey("x") == 'x');
        CHECK(formatMacroPreview(cfg.macros["sweep"]).find("<Down>") != std::string::npos);

        const char* tmp = std::getenv("TMPDIR");
        const std::string path = std::string(tmp && *tmp ? tmp : "/tmp") + "/qs_review_cfg_test.json";
        saveReviewConfig(path, cfg);
        ReviewConfig loaded = loadReviewConfig(path);
        std::remove(path.c_str());
        CHECK(loaded.theme == "solarized" && loaded.staleDays == 45 && loaded.defaultTab == 2);
        CHECK(loaded.detailSplitPercent == 65 && loaded.showDetails && loaded.showLineNumbers);
        CHECK(!loaded.mouseEnabled && !loaded.confirmActions);
        CHECK(loaded.macros["sweep"] == cfg.macros["sweep"]);
    });
    runTest("review TUI main menu, mouse, macros, customization and editor", [] {
        ReviewReport r;
        r.generatedAt = "2026-12-11T00:00:00Z";
        Entry e;
        e.id = "e1";
        e.kind = "guideline";
        e.title = "Keep functions small";
        e.body = "Split long routines.";
        e.scope = "global";
        e.priority = 6;
        e.version = 1;
        r.entries = {e};
        SddSummary s;
        s.project = "p";
        s.outcome = "passed";
        s.hasHealth = true;
        s.health = 91.2;
        s.history = {88.0, 91.2};
        s.scores["modularity_score"] = 85.0;
        s.scores["legibility_score"] = 94.0;
        r.sdd = {s};

        const char* tmp = std::getenv("TMPDIR");
        const std::string cfgPath = std::string(tmp && *tmp ? tmp : "/tmp") + "/qs_tui_app_cfg.json";
        ReviewApp app(nullptr, r, {}, ReviewConfig{}, cfgPath);

        // Main menu via M and mouse click on [Menu]
        app.handleKey('M');
        CHECK(app.overlay() == ReviewApp::Overlay::MainMenu);
        app.handleKey('4');  // shortcut inside main menu switches to Health tab
        CHECK(app.overlay() == ReviewApp::Overlay::None && app.tab() == ReviewApp::Tab::Health);
        app.handleKey(keys::kEnter);
        std::string healthScreen;
        for (const auto& l : app.render(100, 24)) healthScreen += l.text + "\n";
        CHECK(healthScreen.find("modularity_score") != std::string::npos);

        // Mouse click on tab bar switches to Entries; right-click toggles Main Menu
        app.handleMouse({30, 1, MouseEvent::Button::Left, true}, 100, 24);
        CHECK(app.tab() == ReviewApp::Tab::Entries);
        app.handleMouse({5, 5, MouseEvent::Button::Right, true}, 100, 24);
        CHECK(app.overlay() == ReviewApp::Overlay::MainMenu);
        app.handleKey(keys::kEscape);

        // Macro recording, playback, repeat and config save/load
        app.startMacroRecording("hop");
        CHECK(app.recordingMacro() && app.recordingName() == "hop");
        app.handleKey(keys::kTab);
        app.stopMacroRecording();
        CHECK(!app.recordingMacro() && app.config().macros.count("hop") == 1);
        app.handleKey('1');
        app.playMacro("hop", 2);
        CHECK(app.tab() == ReviewApp::Tab::Tasks);
        CHECK(app.saveConfig(cfgPath));

        // Live customization via Settings overlay
        app.handleKey('c');
        CHECK(app.overlay() == ReviewApp::Overlay::Settings);
        app.handleKey(keys::kRight);  // theme: default -> solarized
        CHECK(app.config().theme == "solarized");
        app.handleKey(keys::kEscape);
        CHECK(app.loadConfig(cfgPath));
        CHECK(app.config().theme == "default" && app.config().macros.count("hop") == 1);
        std::remove(cfgPath.c_str());

        // Editor form validation, text cursor editing and cancel
        ReviewEditor ed;
        ed.openEditEntry(e);
        CHECK(ed.active() && ed.fields()[1].value == "Keep functions small");
        ed.handleKey('!');
        CHECK(ed.fields()[1].value == "Keep functions small!");
        ed.handleKey(keys::kBackspace);
        CHECK(ed.fields()[1].value == "Keep functions small");
        CHECK(ed.handleKey(keys::kCtrlS) == ReviewEditor::Action::Save);
        CHECK(ed.handleKey(keys::kEscape) == ReviewEditor::Action::Cancel);
    });
    runTest("json lenient getters", [] {
        Json j = Json::parse(R"({"s":"x","n":3,"arr":["a",1,"b"]})");
        CHECK(j.getString("s") == "x");
        CHECK(j.getString("n", "def") == "def");
        CHECK(j.getNumber("n") == 3);
        CHECK(j.getString("missing") == "");
        CHECK((j.getStringArray("arr") == std::vector<std::string>{"a", "b"}));
        CHECK(j["missing"]["deeper"].isNull());
    });
    runTest("tissql literal quoting", [] {
        CHECK(TissDBClient::literal("plain") == "'plain'");
        CHECK(TissDBClient::literal("it's") == "'it''s'");
        CHECK(TissDBClient::literal("'; DELETE FROM x; --") == "'''; DELETE FROM x; --'");
        CHECK(TissDBClient::literal(5.0) == "5");
        CHECK(TissDBClient::literal(2.5) == "2.5");
    });
    runTest("name and identifier validation", [] {
        CHECK(TissDBClient::validateName("rule-20261211-abc.1_x", "id") == "rule-20261211-abc.1_x");
        for (const char* bad : {"", "../x", "a/b", "a b", ".hidden", "-x", "a?b", "a%20"}) {
            CHECK(throws<std::invalid_argument>([&] { TissDBClient::validateName(bad, "id"); }));
        }
        CHECK(throws<std::invalid_argument>([] { TissDBClient::validateIdentifier("kb-entries"); }));
        CHECK(throws<std::invalid_argument>([] { TissDBClient::validateIdentifier("1abc"); }));
    });
    runTest("tag normalisation matches Python format", [] {
        CHECK(schema::encodeTags({" Git ", "build output", "git", "C++", "naïve", "a,b"}) ==
              ",git,build-output,c++,nave,a,b,");
        CHECK((schema::decodeTags(",git,ci,") == std::vector<std::string>{"git", "ci"}));
        CHECK(schema::encodeTags({}) == "");
        CHECK(schema::decodeTags("").empty());
    });
    runTest("ids and timestamps", [] {
        std::string id = newId("rule");
        CHECK(id.size() == std::string("rule-20261211-1a2b3c4d").size());
        CHECK(id.rfind("rule-", 0) == 0);
        CHECK(newId("task") != newId("task"));
        std::string now = schema::utcNow();
        CHECK(now.size() == 20 && now[10] == 'T' && now.back() == 'Z');
    });
    runTest("records preserve fields they do not model", [] {
        Json doc = Json::parse(R"({"_id":"e1","kind":"rule","title":"T","version":1,)"
                               R"("template":"testing","template_key":"k1"})");
        Entry e = Entry::fromJson(doc);
        e.priority = 7;
        Json out = e.toJson();
        CHECK(out.getString("template") == "testing");
        CHECK(out.getString("template_key") == "k1");
        CHECK(out.getNumber("priority") == 7);
        CHECK(!out.contains("_id"));
        Json p = Project::fromJson(Json::parse(R"({"_id":"p","owner_team":"qa"})")).toJson();
        CHECK(p.getString("owner_team") == "qa");
        Json t = TaskRecord::fromJson(Json::parse(R"({"_id":"t","ci_run":"42"})")).toJson();
        CHECK(t.getString("ci_run") == "42");
    });
    runTest("unreachable server reports cleanly", [] {
        ClientConfig c;
        c.port = 1;  // nothing listens here
        c.timeoutMs = 2000;
        TissDBClient client(c);
        CHECK(!client.health());
        CHECK(throws<TissDBError>([&] { client.listDatabases(); }));
    });
}

// ----------------------------------------------------------- integration tests
void integrationTests() {
    std::cout << "Integration tests (TissDB on port " << std::getenv("QS_KB_TEST_PORT") << ")\n";
    ClientConfig cfg = ClientConfig::fromEnv();
    cfg.port = std::atoi(std::getenv("QS_KB_TEST_PORT"));
    if (!std::getenv("QS_KB_DB")) cfg.database = "kb_test";
    KnowledgeBase kb(cfg);
    // Unique names per run so the suite can be re-run against the same database.
    const std::string run = newId("run");
    const std::string proj = "cpp_test_" + run;
    const std::string tag = "cpp-" + run;

    runTest("server available and schema created", [&] {
        CHECK(kb.isAvailable());
        kb.ensureSchema();
        kb.ensureSchema();  // idempotent
        auto info = kb.schemaInfo();
        CHECK(info.has_value());
        CHECK(info->getNumber("schema_version") == schema::kSchemaVersion);
    });

    runTest("client creates a database and collections, removes and orders documents", [&] {
        ClientConfig fresh = cfg;
        fresh.database = "cpp_fresh_" + run;
        KnowledgeBase created(fresh);
        CHECK(!created.client().databaseExists());
        created.ensureSchema();  // creates the database and every collection
        CHECK(created.client().databaseExists() && created.schemaInfo().has_value());
        CHECK(!created.client().createDatabase());  // already there
        CHECK(created.client().createCollection("cpp_extra") && !created.client().createCollection("cpp_extra"));
        for (const char* id : {"b", "a", "c"}) {
            Json::Object o;
            o["name"] = Json(std::string(id));
            created.client().put("cpp_extra", id, Json(o));
        }
        auto desc = created.client().select("cpp_extra", {}, "name", true);
        CHECK(desc.size() == 3 && desc[0]["name"].asString() == "c" && desc[2]["name"].asString() == "a");
        CHECK(created.client().remove("cpp_extra", "a") && !created.client().remove("cpp_extra", "a"));
        CHECK(created.client().select("cpp_extra").size() == 2);
        int status = 0;
        try {
            created.client().query("SELEC broken FROM cpp_extra");
        } catch (const TissDBError& e) {
            status = e.status();
        }
        CHECK(status == 400);  // the server's error status reaches the caller
    });

    runTest("connector feeds and answers through QuantaSynapse", [&] {
        QuantaSynapse synapse;
        KnowledgeBaseConnector connector(kb, synapse);
        connector.attach();
        std::map<std::string, std::vector<Json>> replies;
        for (const auto& t : {topics::kRecorded, topics::kRejected, topics::kBriefing, topics::kEntries, topics::kTasks}) {
            synapse.subscribe(t, [&replies, t](const Signal& s) {
                CHECK(s.receiver == "cpp-agent");
                replies[t].push_back(Json::parse(s.content));
            });
        }
        const std::string cproj = "cpp_conn_" + run;
        Json task = Json::Object{};
        task["project"] = cproj;
        task["title"] = "Connector task";
        task["summary"] = "fed from C++";
        task["agent"] = "cpp-agent";
        task["task_id"] = "conn-" + run;
        task["lessons"] = Json::Array{Json("Connector lesson " + run)};
        task["promote_lessons"] = true;
        task["lessons_scope"] = "global";
        task["estimate_minutes"] = 90;
        task["actual_minutes"] = 45.5;
        task["waiting_minutes"] = 0;
        task["size"] = "m";
        task["request_id"] = "t1";
        synapse.publish(topics::kTaskCompleted, makeSignal("cpp-agent", topics::kTaskCompleted, task));
        CHECK(replies[topics::kRecorded].size() == 1);
        CHECK(replies[topics::kRecorded][0]["id"].asString() == "conn-" + run);
        CHECK(replies[topics::kRecorded][0]["request_id"].asString() == "t1");
        auto stored = kb.client().get(schema::kTasks, "conn-" + run);
        CHECK(stored && stored->getNumber("estimate_minutes") == 90 && stored->getNumber("actual_minutes") == 45.5);
        CHECK(stored->getString("size") == "M" && stored->getStringArray("related_entries").size() == 1);
        auto lesson = kb.getEntry(stored->getStringArray("related_entries")[0]);
        CHECK(lesson && lesson->scope == "global" && lesson->kind == "suggestion");

        Json entry = Json::Object{};
        entry["kind"] = "guideline";
        entry["title"] = "Connector guideline " + run;
        entry["scope"] = "global";
        entry["tags"] = Json::Array{Json(tag + "-conn")};  // own tag: other tests count guidelines by tag
        synapse.publish(topics::kEntryProposed, makeSignal("cpp-agent", topics::kEntryProposed, entry));
        Json badOutcome = task;
        badOutcome["task_id"] = "conn-bad-" + run;
        badOutcome["outcome"] = "maybe";
        synapse.publish(topics::kTaskCompleted, makeSignal("cpp-agent", topics::kTaskCompleted, badOutcome));
        CHECK(replies[topics::kRecorded].size() == 2 && replies[topics::kRejected].size() == 1);
        CHECK(!kb.getTask("conn-bad-" + run).has_value());

        // An SDD run fed from C++, stored like Python's sdd-record.
        const char* tmp = std::getenv("TMPDIR");
        const std::string results = std::string(tmp && *tmp ? tmp : "/tmp") + "/qs_cpp_sdd_" + run + ".json";
        std::ofstream(results) << R"({"passed":2,"failed":1,"skipped":0,"health":82.5,)"
                                  R"("scores":{"placeholder_score":82.5},"cards":[{"name":"a","status":"passed"},)"
                                  R"({"name":"b","status":"failed","detail":"x"}]})";
        Json sddRun = Json::Object{};
        sddRun["project"] = cproj;
        sddRun["results_path"] = results;
        synapse.publish(topics::kSddRun, makeSignal("cpp-agent", topics::kSddRun, sddRun));
        std::remove(results.c_str());
        auto runs = kb.client().select("kb_sdd_runs", {{"project", {cproj}}});
        CHECK(runs.size() == 1 && runs[0].getString("outcome") == "failed" && runs[0].getNumber("health") == 82.5);
        CHECK((runs[0].getStringArray("failures") == std::vector<std::string>{"b: x"}));
        std::cout << "CPP_SDD_PROJECT=" << cproj << "\n";

        Json brief = Json::Object{};
        brief["project"] = cproj;
        brief["request_id"] = "b1";
        synapse.publish(topics::kBriefingRequest, makeSignal("cpp-agent", topics::kBriefingRequest, brief));
        CHECK(replies[topics::kBriefing].size() == 1 && replies[topics::kBriefing][0]["ok"].asBool());
        CHECK(replies[topics::kBriefing][0]["text"].asString().find("Connector lesson " + run) != std::string::npos);
        CHECK(replies[topics::kBriefing][0]["recent_tasks"].asArray().size() == 1);
        Json find = Json::Object{};
        find["tags"] = Json::Array{Json(tag + "-conn")};
        find["kind"] = "guideline";
        synapse.publish(topics::kEntriesRequest, makeSignal("cpp-agent", topics::kEntriesRequest, find));
        auto found = replies[topics::kEntries].at(0)["entries"].asArray();
        CHECK(found.size() == 1 && found[0].getString("title") == "Connector guideline " + run);
        Json taskQuery = Json::Object{};
        taskQuery["project"] = cproj;
        taskQuery["agent"] = "cpp-agent";
        synapse.publish(topics::kTasksRequest, makeSignal("cpp-agent", topics::kTasksRequest, taskQuery));
        auto foundTasks = replies[topics::kTasks].at(0)["tasks"].asArray();
        CHECK(foundTasks.size() == 1 && foundTasks[0].getString("id") == "conn-" + run);
        CHECK(connector.recorded().size() == 3 && connector.rejected().size() == 1);
    });

    runTest("review finds what needs attention, and its actions resolve it", [&] {
        ClientConfig rc = cfg;
        rc.database = "cpp_review_" + run;
        KnowledgeBase rkb(rc);
        rkb.ensureSchema();
        Project p;
        p.name = "rproj";
        rkb.registerProject(p);
        auto add = [&](const std::string& kind, const std::string& title, const std::string& scope,
                       std::vector<std::string> tags, int priority = 0, const std::string& body = "") {
            Entry e;
            e.kind = kind;
            e.title = title;
            e.scope = scope;
            e.tags = std::move(tags);
            e.priority = priority;
            e.body = body;
            return rkb.addEntry(e);
        };
        std::string keep = add("rule", "Quote TissQL literals", "global", {"tissql"}, 9);
        std::string dup = add("rule", "quote tissql literals!", "rproj", {"quoting"}, 5);
        add("guideline", "Unrelated", "global", {"x"});
        add("guideline", "Untagged guidance", "global", {}, 0, "</script><script>alert(1)</script>");
        add("suggestion", "Orphan", "no_such_project", {"x"});
        std::string stale = add("guideline", "Old advice", "global", {"x"});
        auto doc = *rkb.client().get(schema::kEntries, stale);
        doc.erase("_id");
        doc["updated_at"] = "2020-01-01T00:00:00Z";
        rkb.client().put(schema::kEntries, stale, doc);
        std::string gone = add("guideline", "Replacement", "global", {"x"});
        std::string old = add("guideline", "Superseded", "global", {"x"});
        rkb.deprecateEntry(old, gone);
        rkb.deprecateEntry(gone);
        Entry tmpl;
        tmpl.kind = "rule";
        tmpl.title = "Template rule";
        tmpl.tags = {"t"};
        tmpl.extra["template"] = "testing";
        std::string templ = rkb.addEntry(tmpl);
        rkb.updateEntry(templ, [](Entry& e) { e.priority = 8; });
        for (int i = 0; i < 2; ++i) {
            TaskRecord t;
            t.project = "rproj";
            t.title = "lesson task " + std::to_string(i);
            t.summary = "s";
            t.lessons = {"Check the exit status"};
            t.extra["estimate_minutes"] = 10;
            rkb.recordTask(t, i == 0);  // the first one also stores the lesson as a suggestion
        }
        TaskRecord failedTask;
        failedTask.project = "rproj";
        failedTask.title = "broke it";
        failedTask.summary = "s";
        failedTask.outcome = "failed";
        rkb.recordTask(failedTask);
        rkb.client().createCollection("kb_sdd_runs");
        for (double h : {90.0, 70.0}) {
            Json run = Json::Object{};
            run["project"] = "rproj";
            run["recorded_at"] = h > 80 ? "2026-12-01T00:00:00Z" : "2026-12-02T00:00:00Z";
            run["health"] = h;
            run["outcome"] = "passed";
            rkb.client().put("kb_sdd_runs", "run" + std::to_string(static_cast<int>(h)), run);
        }
        rkb.client().createCollection("kb_timers");
        Json timer = Json::Object{};
        timer["status"] = "running";
        timer["started_at"] = "2026-12-01T00:00:00Z";
        timer["project"] = "rproj";
        rkb.client().put("kb_timers", "old-timer", timer);

        ReviewReport r = review(rkb, "", 90, "2026-12-11T00:00:00Z");
        std::map<std::string, const Finding*> by;
        for (const auto& f : r.findings) by[f.category] = &f;
        for (const char* c : {"duplicate_entries", "recurring_lessons", "broken_supersession", "edited_template_entries",
                              "unlearned_failures", "sdd_regressions", "forgotten_timers", "orphan_scopes",
                              "stale_entries", "untagged_entries", "missing_estimates"}) {
            if (!by.count(c)) throw std::runtime_error(std::string("review did not report ") + c);
        }
        CHECK(r.findings.front().severity == "high");  // most severe first
        CHECK(by["duplicate_entries"]->keepId == keep && by["duplicate_entries"]->mergeIds == std::vector<std::string>{dup});
        CHECK(by["sdd_regressions"]->detail.find("health 90.0 -> 70.0") != std::string::npos);
        CHECK(by["stale_entries"]->items == std::vector<std::string>{stale});
        CHECK(!by["recurring_lessons"]->promoteId.empty());
        CHECK(formatReview(r).find("[high  ] unlearned_failures") != std::string::npos);
        CHECK(reviewJson(r)["findings"].asArray().size() == r.findings.size());

        // Actions, also through the application's keys.
        ReviewApp app(&rkb, r, [&] { return review(rkb, "", 90, "2026-12-11T00:00:00Z"); });
        auto selectedLine = [&] {
            for (const auto& l : app.render(120, 30)) if (l.text.rfind("> ", 0) == 0) return l.text;
            return std::string();
        };
        for (int i = 0; i < 20 && selectedLine().find("duplicate_entries") == std::string::npos; ++i) app.handleKey(keys::kDown);
        CHECK(selectedLine().find("duplicate_entries") != std::string::npos);
        app.handleKey('m');
        CHECK(app.render(120, 30)[28].text.find("Merge " + dup + " into " + keep + "? (y/n)") != std::string::npos);
        app.handleKey('n');
        CHECK(app.status() == "Cancelled." && rkb.getEntry(dup)->status == "active");
        app.handleKey('m');
        app.handleKey('y');
        CHECK(app.status() == "Merged 1 entries into " + keep + ".");
        CHECK(rkb.getEntry(dup)->status == "deprecated" && rkb.getEntry(dup)->supersededBy == keep);
        CHECK((rkb.getEntry(keep)->tags == std::vector<std::string>{"tissql", "quoting"}));
        promoteEntry(rkb, by["recurring_lessons"]->promoteId);
        markReviewed(rkb, {stale}, "2026-12-10T00:00:00Z");
        CHECK(rkb.getEntry(stale)->version == 1);  // reviewing does not change the entry
        ReviewReport after = review(rkb, "", 90, "2026-12-11T00:00:00Z");
        for (const auto& f : after.findings) {
            CHECK(f.category != "duplicate_entries" && f.category != "recurring_lessons" && f.category != "stale_entries");
        }
        CHECK(throws<KnowledgeBaseError>([&] { mergeEntries(rkb, keep, {keep}); }));
        CHECK(throws<std::invalid_argument>([&] { promoteEntry(rkb, keep, "commandment"); }));
        ReviewReport scoped = review(rkb, "rproj", 90, "2026-12-11T00:00:00Z");
        for (const auto& e : scoped.entries) CHECK(e.scope == "rproj" || e.scope == "global");
    });

    runTest("refuses writes to missing collections", [&] {
        CHECK(throws<TissDBError>([&] { kb.client().put("no_such_collection", "x", Json::Object{}); }));
        CHECK(throws<TissDBError>([&] { kb.client().remove("no_such_collection", "x"); }));
    });

    std::string ruleId, guideId;
    runTest("add and get entries", [&] {
        Entry e;
        e.kind = "rule";
        e.title = "C++ test rule: don't skip tests \xe2\x80\x94 ever";
        e.body = "Line one\nLine \"two\" with 'quotes'";
        e.scope = proj;
        e.tags = {"Testing", tag};
        ruleId = kb.addEntry(e);
        auto got = kb.getEntry(ruleId);
        CHECK(got.has_value());
        CHECK(got->title == e.title);
        CHECK(got->body == e.body);
        CHECK(got->priority == 9);
        CHECK(got->version == 1);
        CHECK((got->tags == std::vector<std::string>{"testing", tag}));
        CHECK(!kb.getEntry("does-not-exist"));

        Entry g;
        g.kind = "guideline";
        g.title = "Global C++ test guideline";
        g.tags = {tag};
        g.priority = 4;
        guideId = kb.addEntry(g);

        Entry dup = e;
        dup.id = ruleId;
        CHECK(throws<KnowledgeBaseError>([&] { kb.addEntry(dup); }));
        Entry bad;
        bad.kind = "commandment";
        bad.title = "x";
        CHECK(throws<std::invalid_argument>([&] { kb.addEntry(bad); }));
    });

    runTest("find entries by kind, scope, tags and text", [&] {
        EntryQuery q;
        q.project = proj;
        auto withGlobal = kb.findEntries(q);
        bool sawRule = false, sawGuide = false;
        for (const auto& e : withGlobal) {
            sawRule |= e.id == ruleId;
            sawGuide |= e.id == guideId;
        }
        CHECK(sawRule && sawGuide);
        CHECK(withGlobal.front().priority >= withGlobal.back().priority);

        q.includeGlobal = false;
        auto onlyProject = kb.findEntries(q);
        CHECK(onlyProject.size() == 1 && onlyProject[0].id == ruleId);

        EntryQuery t;
        t.text = "SKIP tests";
        t.tags = {"testing", tag};
        auto byText = kb.findEntries(t);
        CHECK(byText.size() == 1 && byText[0].id == ruleId);

        EntryQuery k;
        k.kinds = {"guideline"};
        k.tags = {tag};
        auto byKind = kb.findEntries(k);
        CHECK(byKind.size() == 1 && byKind[0].id == guideId);

        EntryQuery wildcard;  // '_' is a LIKE wildcard server-side; must not over-match
        wildcard.tags = {"c_p"};
        CHECK(kb.findEntries(wildcard).empty());
    });

    runTest("update with optimistic version check", [&] {
        auto updated = kb.updateEntry(ruleId, [](Entry& e) { e.priority = 10; }, 1);
        CHECK(updated.version == 2 && updated.priority == 10);
        CHECK(throws<KnowledgeBaseError>([&] {
            kb.updateEntry(ruleId, [](Entry& e) { e.priority = 1; }, 1);
        }));
        CHECK(kb.getEntry(ruleId)->priority == 10);
    });

    runTest("deprecate removes entry from active guidance", [&] {
        auto d = kb.deprecateEntry(guideId, ruleId, "Replaced by the rule");
        CHECK(d.status == "deprecated" && d.supersededBy == ruleId);
        CHECK(d.body.find("Replaced by the rule") != std::string::npos);
        auto g = kb.guidance(proj);
        for (const auto& e : g["guideline"]) CHECK(e.id != guideId);
        EntryQuery q;
        q.status = "deprecated";
        q.tags = {tag};
        CHECK(kb.findEntries(q).size() == 1);
    });

    runTest("record and find tasks, promote lessons", [&] {
        TaskRecord t;
        t.project = proj;
        t.title = "C++ integration task";
        t.summary = "Exercised the C++ interface";
        t.outcome = "partial";
        t.agent = "cpp-test-agent";
        t.filesChanged = {"cpp/src/a.cpp", ""};
        t.lessons = {"Always quote TissQL literals"};
        t.tags = {tag};
        std::string id = kb.recordTask(t, true);
        auto got = kb.getTask(id);
        CHECK(got.has_value());
        CHECK(got->filesChanged.size() == 1);
        CHECK(got->relatedEntries.size() == 1);
        auto lesson = kb.getEntry(got->relatedEntries[0]);
        CHECK(lesson && lesson->kind == "suggestion" && lesson->scope == proj);
        CHECK(lesson->sourceTask == id);

        TaskQuery q;
        q.agent = "cpp-test-agent";
        q.project = proj;
        q.text = "tissql";
        auto found = kb.findTasks(q);
        CHECK(found.size() == 1 && found[0].id == id);
        q.since = "2999-01-01T00:00:00Z";
        CHECK(kb.findTasks(q).empty());
        TaskRecord bad = t;
        bad.outcome = "great";
        CHECK(throws<std::invalid_argument>([&] { kb.recordTask(bad); }));
        std::cout << "CPP_TASK_ID=" << id << "\n";
    });

    runTest("projects register, merge and list", [&] {
        Project p;
        p.name = proj;
        p.repository = "https://example.invalid/" + proj;
        p.languages = {"cpp"};
        kb.registerProject(p);
        Project update;
        update.name = proj;
        update.testCmd = "make test";
        kb.registerProject(update);
        auto got = kb.getProject(proj);
        CHECK(got && got->repository == p.repository && got->testCmd == "make test");
        CHECK((got->languages == std::vector<std::string>{"cpp"}));
        bool listed = false;
        for (const auto& p2 : kb.listProjects()) listed |= p2.name == proj;
        CHECK(listed);
        Project reserved;
        reserved.name = "global";
        CHECK(throws<std::invalid_argument>([&] { kb.registerProject(reserved); }));
    });

    runTest("briefing contains project, rules and tasks", [&] {
        std::string text = kb.formatBriefing(proj);
        CHECK(text.find("# Knowledge base briefing: " + proj) == 0);
        CHECK(text.find("## Rules (must follow)") != std::string::npos);
        CHECK(text.find(ruleId) != std::string::npos);
        CHECK(text.find("## Recent tasks") != std::string::npos);
        CHECK(text.find("Lesson: Always quote TissQL literals") != std::string::npos);
        CHECK(text.find(guideId) == std::string::npos);  // deprecated
    });

    if (const char* pyTask = std::getenv("QS_KB_PY_TASK_ID")) {
        runTest("reads task written by Python", [&] {
            auto t = kb.getTask(pyTask);
            CHECK(t.has_value());
            CHECK(t->project == "py_test_project");
            CHECK(t->summary == "Written by Python: it's \"quoted\" \xc3\xbcnicode");
            CHECK((t->lessons == std::vector<std::string>{"Python lesson one", "Python lesson two"}));
            CHECK((t->tags == std::vector<std::string>{"python", "cross-language"}));
        });
    }
}

}  // namespace

int main() {
    unitTests();
    if (std::getenv("QS_KB_TEST_PORT")) {
        integrationTests();
    } else {
        std::cout << "Integration tests skipped (set QS_KB_TEST_PORT or run "
                     "scripts/test_knowledge_base.sh)\n";
    }
    std::cout << "\n" << (g_run - g_failed) << "/" << g_run << " tests passed\n";
    return g_failed == 0 ? 0 : 1;
}
