#include "knowledge_base/Connector.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <random>
#include <set>
#include <sstream>

namespace quanta::kb {

namespace {

const std::set<std::string> kTaskFields = {
    "project", "title", "summary", "outcome", "agent", "repository", "details", "files_changed", "commands",
    "lessons", "related_entries", "tags", "started_at", "completed_at", "task_id", "promote_lessons",
    "estimate_minutes", "size", "actual_minutes", "lessons_scope", "elapsed_minutes", "waiting_minutes",
    "request_id"};
const std::set<std::string> kEntryFields = {"kind", "title", "body", "scope", "tags", "priority",
                                            "author", "source_task", "entry_id", "request_id"};

void checkFields(const Json& m, const std::set<std::string>& allowed, const std::vector<std::string>& required) {
    if (!m.isObject()) throw std::invalid_argument("message is not a JSON object");
    std::string unknown;
    for (const auto& [key, value] : m.asObject()) {
        if (!allowed.count(key)) unknown += (unknown.empty() ? "" : ", ") + key;
    }
    if (!unknown.empty()) throw std::invalid_argument("unknown fields: " + unknown);
    std::string missing;
    for (const auto& key : required) {
        if (m.getString(key).empty()) missing += (missing.empty() ? "" : ", ") + key;
    }
    if (!missing.empty()) throw std::invalid_argument("missing fields: " + missing);
}

std::vector<std::string> strings(const Json& m, const std::string& key) {
    if (!m.contains(key) || m[key].isNull()) return {};
    if (m[key].isString()) return {m[key].asString()};
    if (!m[key].isArray()) throw std::invalid_argument(key + " must be a list of strings");
    std::vector<std::string> out;
    for (const auto& v : m[key].asArray()) {
        if (!v.isString()) throw std::invalid_argument(key + " must be a list of strings");
        out.push_back(v.asString());
    }
    return out;
}

// Positive number of minutes (waiting may be 0), as in Python's record_task.
void copyMinutes(const Json& m, const std::string& key, Json& extra, bool allowZero = false) {
    if (!m.contains(key) || m[key].isNull()) return;
    if (!m[key].isNumber() || m[key].asNumber() < 0 || (!allowZero && m[key].asNumber() == 0)) {
        throw std::invalid_argument(key + " must be a " + (allowZero ? "non-negative" : "positive") +
                                    " number of minutes");
    }
    extra[key] = m[key];
}

Json entryJson(const Entry& e) {
    Json j = e.toJson();
    j["id"] = e.id;
    return j;
}

Json taskJson(const TaskRecord& t) {
    Json j = t.toJson();
    j["id"] = t.id;
    return j;
}

std::string readFile(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::invalid_argument("cannot read SDD results " + path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

constexpr size_t kHexRadix = 16;
constexpr size_t kSddRunHexLen = 6;

std::string randomHex(size_t n) {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; ++i) out += digits[rng() % kHexRadix];
    return out;
}

}  // namespace

Signal makeSignal(const std::string& sender, const std::string& topic, const Json& content,
                  const std::string& receiver) {
    Signal s;
    s.sender = sender;
    s.receiver = receiver;
    s.type = topic;
    s.content = content.dump();
    s.priorityScore = 0;
    s.ethicsScore = 0;
    s.timestamp = std::chrono::system_clock::now();
    return s;
}

KnowledgeBaseConnector::KnowledgeBaseConnector(KnowledgeBase& kb, QuantaSynapse& synapse, std::string name)
    : kb_(kb), synapse_(synapse), name_(std::move(name)) {}

KnowledgeBaseConnector& KnowledgeBaseConnector::attach() {
    using C = KnowledgeBaseConnector;
    synapse_.subscribe(topics::kTaskCompleted,
                       [this](const Signal& s) { feed(topics::kTaskCompleted, s, &C::recordTask); });
    synapse_.subscribe(topics::kSddRun,
                       [this](const Signal& s) { feed(topics::kSddRun, s, &C::recordSddRun); });
    synapse_.subscribe(topics::kEntryProposed,
                       [this](const Signal& s) { feed(topics::kEntryProposed, s, &C::addEntry); });
    synapse_.subscribe(topics::kBriefingRequest,
                       [this](const Signal& s) { answer(topics::kBriefing, s, &C::briefing); });
    synapse_.subscribe(topics::kEntriesRequest,
                       [this](const Signal& s) { answer(topics::kEntries, s, &C::entries); });
    synapse_.subscribe(topics::kTasksRequest,
                       [this](const Signal& s) { answer(topics::kTasks, s, &C::tasks); });
    return *this;
}

std::vector<KnowledgeBaseConnector::Outcome> KnowledgeBaseConnector::recorded() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return recorded_;
}

std::vector<KnowledgeBaseConnector::Outcome> KnowledgeBaseConnector::rejected() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return rejected_;
}

void KnowledgeBaseConnector::feed(const std::string& topic, const Signal& signal,
                                  std::string (KnowledgeBaseConnector::*op)(const Json&)) {
    Json reply = Json::Object{};
    reply["topic"] = topic;
    std::string replyTopic = topics::kRecorded;
    try {
        Json message = Json::parse(signal.content);
        if (message.isObject() && message.contains("request_id")) reply["request_id"] = message["request_id"];
        std::string id = (this->*op)(message);
        reply["id"] = id;
        reply["ok"] = true;
        std::lock_guard<std::mutex> lock(mutex_);
        recorded_.push_back({topic, id});
    } catch (const std::exception& e) {
        reply["error"] = std::string(e.what());
        reply["ok"] = false;
        replyTopic = topics::kRejected;
        std::lock_guard<std::mutex> lock(mutex_);
        rejected_.push_back({topic, e.what()});
    }
    synapse_.publish(replyTopic, makeSignal(name_, replyTopic, reply, signal.sender));
}

void KnowledgeBaseConnector::answer(const std::string& replyTopic, const Signal& signal,
                                    Json (KnowledgeBaseConnector::*op)(const Json&)) {
    Json reply = Json::Object{};
    try {
        Json request = signal.content.empty() ? Json(Json::Object{}) : Json::parse(signal.content);
        if (!request.isObject()) throw std::invalid_argument("request is not a JSON object");
        reply = (this->*op)(request);
        if (request.contains("request_id")) reply["request_id"] = request["request_id"];
        reply["ok"] = true;
    } catch (const std::exception& e) {
        reply = Json::Object{};
        try {
            Json request = Json::parse(signal.content);
            if (request.isObject() && request.contains("request_id")) reply["request_id"] = request["request_id"];
        } catch (const std::exception&) {
            // unparseable request: the reply cannot echo a request_id
        }
        reply["ok"] = false;
        reply["error"] = std::string(e.what());
    }
    synapse_.publish(replyTopic, makeSignal(name_, replyTopic, reply, signal.sender));
}

std::string KnowledgeBaseConnector::recordTask(const Json& m) {
    checkFields(m, kTaskFields, {"project", "title", "summary"});
    TaskRecord t;
    t.project = m.getString("project");
    t.title = m.getString("title");
    t.summary = m.getString("summary");
    t.outcome = m.getString("outcome", "success");
    t.agent = m.getString("agent");
    t.repository = m.getString("repository");
    t.details = m.getString("details");
    t.filesChanged = strings(m, "files_changed");
    t.commands = strings(m, "commands");
    t.lessons = strings(m, "lessons");
    t.relatedEntries = strings(m, "related_entries");
    t.tags = strings(m, "tags");
    t.startedAt = m.getString("started_at");
    t.completedAt = m.getString("completed_at");
    t.id = m.getString("task_id");
    copyMinutes(m, "estimate_minutes", t.extra);
    copyMinutes(m, "actual_minutes", t.extra);
    copyMinutes(m, "elapsed_minutes", t.extra);
    copyMinutes(m, "waiting_minutes", t.extra, true);
    if (!m.getString("size").empty()) {
        std::string size = m.getString("size");
        for (auto& c : size) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        t.extra["size"] = size;
    }
    bool promote = m.contains("promote_lessons") && m["promote_lessons"].isBool() && m["promote_lessons"].asBool();
    return kb_.recordTask(t, promote, m.getString("lessons_scope"));
}

std::string KnowledgeBaseConnector::recordSddRun(const Json& m) {
    checkFields(m, {"project", "results_path", "repo", "request_id"}, {"project", "results_path"});
    const std::string project = m.getString("project");
    TissDBClient::validateName(project, "project name");
    Json results = Json::parse(readFile(m.getString("results_path")));
    for (const char* key : {"passed", "failed", "skipped", "cards"}) {
        if (!results.contains(key)) {
            throw std::invalid_argument(m.getString("results_path") + " is not card_runner --json output (no '" +
                                        key + "')");
        }
    }
    const std::string runs = "kb_sdd_runs";
    auto collections = kb_.client().listCollections();
    if (std::find(collections.begin(), collections.end(), runs) == collections.end()) {
        kb_.client().createCollection(runs);
    }

    // Same document as Python's sdd.record, so sdd-status shows C++ and Python runs alike.
    const std::string now = schema::utcNow();
    std::string stamp;
    for (char c : now) {
        if (c != ':' && c != '-') stamp += c;
    }
    const double notRunnable = results.getNumber("not_runnable", 0);
    Json doc = Json::Object{};
    doc["project"] = project;
    doc["recorded_at"] = now;
    doc["recorded_ns"] = static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    doc["passed"] = results["passed"];
    doc["failed"] = results["failed"];
    doc["skipped"] = results["skipped"];
    doc["not_runnable"] = notRunnable;
    doc["outcome"] = results.getNumber("failed") == 0 && notRunnable == 0 ? "passed" : "failed";
    if (results.contains("health") && results["health"].isNumber()) doc["health"] = results["health"];
    doc["scores"] = (results.contains("scores") ? results["scores"] : Json(Json::Object{})).dump();
    Json::Array cards, failures;
    for (const auto& c : results["cards"].asArray()) {
        const std::string status = c.getString("status");
        cards.push_back(c.getString("name") + ":" + status);
        if (status != "passed" && status != "skipped") {
            failures.push_back(c.getString("name") + ": " + c.getString("detail"));
        }
    }
    doc["cards"] = cards;
    doc["failures"] = failures;
    doc["commit"] = "";
    const std::string id = "sdd-" + project + "-" + stamp + "-" + randomHex(kSddRunHexLen);
    kb_.client().put(runs, id, doc);
    return id;
}

std::string KnowledgeBaseConnector::addEntry(const Json& m) {
    checkFields(m, kEntryFields, {"kind", "title"});
    Entry e;
    e.kind = m.getString("kind");
    e.title = m.getString("title");
    e.body = m.getString("body");
    e.scope = m.getString("scope", schema::kGlobalScope);
    e.tags = strings(m, "tags");
    e.priority = static_cast<int>(m.getNumber("priority", 0));
    e.author = m.getString("author");
    e.sourceTask = m.getString("source_task");
    e.id = m.getString("entry_id");
    return kb_.addEntry(e);
}

Json KnowledgeBaseConnector::briefing(const Json& r) {
    const std::string project = r.getString("project");
    if (project.empty()) throw std::invalid_argument("missing fields: project");
    const auto tags = strings(r, "tags");
    const size_t recent = static_cast<size_t>(r.getNumber("recent", 5));
    Briefing b = kb_.briefing(project, tags, recent);
    Json out = Json::Object{};
    out["project"] = project;
    out["text"] = kb_.formatBriefing(project, tags, recent);
    Json guidance = Json::Object{};
    for (const auto& [kind, list] : b.guidance) {
        Json::Array arr;
        for (const auto& e : list) arr.push_back(entryJson(e));
        guidance[kind] = arr;
    }
    out["guidance"] = guidance;
    Json::Array recentTasks;
    for (const auto& t : b.recentTasks) recentTasks.push_back(taskJson(t));
    out["recent_tasks"] = recentTasks;
    return out;
}

Json KnowledgeBaseConnector::entries(const Json& r) {
    EntryQuery q;
    q.kinds = strings(r, "kind");
    q.project = r.getString("project");
    q.tags = strings(r, "tags");
    q.text = r.getString("text");
    q.status = r.getString("status", schema::kStatusActive);
    if (q.status == "any") q.status.clear();
    q.limit = static_cast<size_t>(r.getNumber("limit", 0));
    Json::Array arr;
    for (const auto& e : kb_.findEntries(q)) arr.push_back(entryJson(e));
    Json out = Json::Object{};
    out["entries"] = arr;
    return out;
}

Json KnowledgeBaseConnector::tasks(const Json& r) {
    TaskQuery q;
    q.project = r.getString("project");
    q.agent = r.getString("agent");
    q.outcome = r.getString("outcome");
    q.text = r.getString("text");
    q.since = r.getString("since");
    q.tags = strings(r, "tags");
    q.limit = static_cast<size_t>(r.getNumber("limit", 0));
    Json::Array arr;
    for (const auto& t : kb_.findTasks(q)) arr.push_back(taskJson(t));
    Json out = Json::Object{};
    out["tasks"] = arr;
    return out;
}

}  // namespace quanta::kb
