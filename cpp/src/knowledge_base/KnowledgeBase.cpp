#include "knowledge_base/KnowledgeBase.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <initializer_list>
#include <ctime>
#include <random>
#include <sstream>

namespace quanta::kb {

namespace {

std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    size_t e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? "" : s.substr(b, e - b + 1);
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::string> splitWords(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

// True if every whitespace-separated term of `text` occurs in `haystack` (case-insensitive).
bool matchesText(const std::vector<std::string>& haystackParts, const std::string& text) {
    if (trim(text).empty()) return true;
    std::string hay;
    for (const auto& p : haystackParts) hay += p + "\n";
    hay = lower(hay);
    for (const auto& term : splitWords(lower(text))) {
        if (hay.find(term) == std::string::npos) return false;
    }
    return true;
}

bool hasAllTags(const std::vector<std::string>& have, const std::vector<std::string>& want) {
    for (const auto& t : schema::normalizeTags(want)) {
        if (std::find(have.begin(), have.end(), t) == have.end()) return false;
    }
    return true;
}

std::vector<std::string> nonEmpty(const std::vector<std::string>& v) {
    std::vector<std::string> out;
    for (const auto& s : v) {
        if (!trim(s).empty()) out.push_back(s);
    }
    return out;
}

std::string idOf(const Json& doc) {
    return doc.getString("_id", doc.getString("id"));
}

// Copy members of `doc` that are not in `known` (and not "_id") into an object.
Json extraFields(const Json& doc, std::initializer_list<const char*> known) {
    Json extra = Json::Object{};
    if (!doc.isObject()) return extra;
    for (const auto& [key, value] : doc.asObject()) {
        if (key == "_id") continue;
        bool isKnown = false;
        for (const char* k : known) isKnown |= key == k;
        if (!isKnown) extra[key] = value;
    }
    return extra;
}

}  // namespace

std::string newId(const std::string& prefix) {
    static thread_local std::mt19937 rng{std::random_device{}()};
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char day[16];
    std::strftime(day, sizeof(day), "%Y%m%d", &tm);
    char hex[16];
    std::snprintf(hex, sizeof(hex), "%08x", static_cast<unsigned>(rng()));
    return prefix + "-" + day + "-" + hex;
}

// ===================================================================== records
Entry Entry::fromJson(const Json& d) {
    Entry e;
    e.id = idOf(d);
    e.kind = d.getString("kind");
    e.title = d.getString("title");
    e.body = d.getString("body");
    e.scope = d.getString("scope", schema::kGlobalScope);
    e.tags = schema::decodeTags(d.getString("tags"));
    e.priority = static_cast<int>(d.getNumber("priority"));
    e.status = d.getString("status", schema::kStatusActive);
    e.author = d.getString("author");
    e.sourceTask = d.getString("source_task");
    e.supersededBy = d.getString("superseded_by");
    e.version = static_cast<int>(d.getNumber("version"));
    e.createdAt = d.getString("created_at");
    e.updatedAt = d.getString("updated_at");
    e.extra = extraFields(d, {"kind", "title", "body", "scope", "tags", "priority", "status", "author",
                              "source_task", "superseded_by", "version", "created_at", "updated_at"});
    return e;
}

Json Entry::toJson() const {
    Json d = extra.isObject() ? extra : Json(Json::Object{});
    d["kind"] = kind;
    d["title"] = title;
    d["body"] = body;
    d["scope"] = scope;
    d["tags"] = schema::encodeTags(tags);
    d["priority"] = priority;
    d["status"] = status;
    d["author"] = author;
    d["source_task"] = sourceTask;
    d["superseded_by"] = supersededBy;
    d["version"] = version;
    d["created_at"] = createdAt;
    d["updated_at"] = updatedAt;
    return d;
}

TaskRecord TaskRecord::fromJson(const Json& d) {
    TaskRecord t;
    t.id = idOf(d);
    t.project = d.getString("project");
    t.repository = d.getString("repository");
    t.title = d.getString("title");
    t.summary = d.getString("summary");
    t.details = d.getString("details");
    t.outcome = d.getString("outcome");
    t.agent = d.getString("agent");
    t.filesChanged = d.getStringArray("files_changed");
    t.commands = d.getStringArray("commands");
    t.lessons = d.getStringArray("lessons");
    t.relatedEntries = d.getStringArray("related_entries");
    t.tags = schema::decodeTags(d.getString("tags"));
    t.startedAt = d.getString("started_at");
    t.completedAt = d.getString("completed_at");
    t.recordedAt = d.getString("recorded_at");
    t.extra = extraFields(d, {"project", "repository", "title", "summary", "details", "outcome", "agent",
                              "files_changed", "commands", "lessons", "related_entries", "tags",
                              "started_at", "completed_at", "recorded_at"});
    return t;
}

Json TaskRecord::toJson() const {
    Json d = extra.isObject() ? extra : Json(Json::Object{});
    d["project"] = project;
    d["repository"] = repository;
    d["title"] = title;
    d["summary"] = summary;
    d["details"] = details;
    d["outcome"] = outcome;
    d["agent"] = agent;
    d["files_changed"] = Json(filesChanged);
    d["commands"] = Json(commands);
    d["lessons"] = Json(lessons);
    d["related_entries"] = Json(relatedEntries);
    d["tags"] = schema::encodeTags(tags);
    d["started_at"] = startedAt;
    d["completed_at"] = completedAt;
    d["recorded_at"] = recordedAt;
    return d;
}

Project Project::fromJson(const Json& d) {
    Project p;
    p.name = d.getString("_id", d.getString("name"));
    p.repository = d.getString("repository");
    p.description = d.getString("description");
    p.languages = schema::decodeTags(d.getString("languages"));
    p.buildCmd = d.getString("build_cmd");
    p.testCmd = d.getString("test_cmd");
    p.notes = d.getString("notes");
    p.createdAt = d.getString("created_at");
    p.updatedAt = d.getString("updated_at");
    p.extra = extraFields(d, {"name", "repository", "description", "languages", "build_cmd", "test_cmd",
                              "notes", "created_at", "updated_at"});
    return p;
}

Json Project::toJson() const {
    Json d = extra.isObject() ? extra : Json(Json::Object{});
    d["repository"] = repository;
    d["description"] = description;
    d["languages"] = schema::encodeTags(languages);
    d["build_cmd"] = buildCmd;
    d["test_cmd"] = testCmd;
    d["notes"] = notes;
    d["created_at"] = createdAt;
    d["updated_at"] = updatedAt;
    return d;
}

// =================================================================== lifecycle
KnowledgeBase::KnowledgeBase(ClientConfig config) : client_(std::move(config)) {}

bool KnowledgeBase::isAvailable() { return client_.health(); }

std::optional<Json> KnowledgeBase::schemaInfo() {
    try {
        if (!client_.databaseExists()) return std::nullopt;
        return client_.get(schema::kMeta, schema::kMetaDocId);
    } catch (const TissDBError&) {
        return std::nullopt;
    }
}

void KnowledgeBase::ensureSchema() {
    client_.createDatabase();
    auto existing = client_.listCollections();
    for (const auto& name : schema::kCollections) {
        if (std::find(existing.begin(), existing.end(), name) == existing.end()) {
            client_.createCollection(name);
        }
    }
    Json meta = client_.get(schema::kMeta, schema::kMetaDocId).value_or(Json::Object{});
    std::string now = schema::utcNow();
    std::string collections;
    for (const auto& c : schema::kCollections) collections += (collections.empty() ? "" : ",") + c;
    meta["schema_version"] = schema::kSchemaVersion;
    meta["collections"] = collections;
    if (!meta["created_at"].isString()) meta["created_at"] = now;
    meta["updated_at"] = now;
    client_.put(schema::kMeta, schema::kMetaDocId, meta);
}

// ===================================================================== entries
std::string KnowledgeBase::addEntry(Entry e) {
    if (!schema::isEntryKind(e.kind)) throw std::invalid_argument("Invalid entry kind '" + e.kind + "'");
    e.title = trim(e.title);
    if (e.title.empty()) throw std::invalid_argument("title is required");
    if (e.priority == 0) e.priority = schema::defaultPriority(e.kind);
    if (e.priority < 1 || e.priority > 10) throw std::invalid_argument("priority must be between 1 and 10");
    if (e.id.empty()) {
        e.id = newId(e.kind);
    } else {
        TissDBClient::validateName(e.id, "entry id");
    }
    if (client_.get(schema::kEntries, e.id)) {
        throw KnowledgeBaseError("Entry '" + e.id + "' already exists");
    }
    if (e.scope.empty()) e.scope = schema::kGlobalScope;
    e.status = schema::kStatusActive;
    e.supersededBy.clear();
    e.version = 1;
    e.createdAt = e.updatedAt = schema::utcNow();
    client_.put(schema::kEntries, e.id, e.toJson());
    return e.id;
}

std::optional<Entry> KnowledgeBase::getEntry(const std::string& id) {
    auto doc = client_.get(schema::kEntries, id);
    if (!doc) return std::nullopt;
    return Entry::fromJson(*doc);
}

Entry KnowledgeBase::updateEntry(const std::string& id, const std::function<void(Entry&)>& mutate,
                                 int expectedVersion) {
    auto current = getEntry(id);
    if (!current) throw KnowledgeBaseError("Entry '" + id + "' not found");
    if (expectedVersion >= 0 && current->version != expectedVersion) {
        throw KnowledgeBaseError("Entry '" + id + "' is at version " +
                                 std::to_string(current->version) + ", expected " +
                                 std::to_string(expectedVersion));
    }
    Entry e = *current;
    mutate(e);
    e.id = id;  // identity and history fields are not editable
    e.createdAt = current->createdAt;
    if (!schema::isEntryKind(e.kind)) throw std::invalid_argument("Invalid entry kind '" + e.kind + "'");
    if (e.status != schema::kStatusActive && e.status != schema::kStatusDeprecated) {
        throw std::invalid_argument("status must be 'active' or 'deprecated'");
    }
    e.version = current->version + 1;
    e.updatedAt = schema::utcNow();
    client_.put(schema::kEntries, id, e.toJson());
    return e;
}

Entry KnowledgeBase::deprecateEntry(const std::string& id, const std::string& supersededBy,
                                    const std::string& reason) {
    return updateEntry(id, [&](Entry& e) {
        e.status = schema::kStatusDeprecated;
        e.supersededBy = supersededBy;
        if (!reason.empty()) {
            e.body += (e.body.empty() ? "" : "\n\n") + std::string("[Deprecated ") +
                      schema::utcNow() + "] " + reason;
        }
    });
}

bool KnowledgeBase::deleteEntry(const std::string& id) { return client_.remove(schema::kEntries, id); }

std::vector<Entry> KnowledgeBase::findEntries(const EntryQuery& q) {
    TissDBClient::Where where;
    if (!q.kinds.empty()) {
        for (const auto& k : q.kinds) {
            if (!schema::isEntryKind(k)) throw std::invalid_argument("Invalid entry kind '" + k + "'");
        }
        where["kind"] = q.kinds;
    }
    if (!q.project.empty()) {
        where["scope"] = q.includeGlobal ? std::vector<std::string>{q.project, schema::kGlobalScope}
                                         : std::vector<std::string>{q.project};
    }
    if (!q.status.empty()) where["status"] = {q.status};

    std::vector<Entry> out;
    for (const auto& doc : client_.select(schema::kEntries, where)) {
        Entry e = Entry::fromJson(doc);
        if (!hasAllTags(e.tags, q.tags)) continue;
        std::vector<std::string> hay = {e.title, e.body};
        hay.insert(hay.end(), e.tags.begin(), e.tags.end());
        if (!matchesText(hay, q.text)) continue;
        out.push_back(std::move(e));
    }
    std::stable_sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.updatedAt > b.updatedAt;
    });
    if (q.limit && out.size() > q.limit) out.resize(q.limit);
    return out;
}

Guidance KnowledgeBase::guidance(const std::string& project, const std::vector<std::string>& tags) {
    Guidance g;
    for (const auto& k : schema::kEntryKinds) g[k] = {};
    EntryQuery q;
    q.project = project;
    q.tags = tags;
    for (auto& e : findEntries(q)) {
        if (project.empty() && e.scope != schema::kGlobalScope) continue;
        g[e.kind].push_back(std::move(e));
    }
    return g;
}

// ======================================================================= tasks
std::string KnowledgeBase::recordTask(TaskRecord t, bool promoteLessons, const std::string& lessonsScope) {
    if (!schema::isTaskOutcome(t.outcome)) throw std::invalid_argument("Invalid outcome '" + t.outcome + "'");
    if (t.project.empty() || t.title.empty()) throw std::invalid_argument("project and title are required");
    if (t.id.empty()) {
        t.id = newId("task");
    } else {
        TissDBClient::validateName(t.id, "task id");
    }
    t.lessons = nonEmpty(t.lessons);
    t.filesChanged = nonEmpty(t.filesChanged);
    t.commands = nonEmpty(t.commands);
    t.relatedEntries = nonEmpty(t.relatedEntries);
    if (promoteLessons) {
        for (const auto& lesson : t.lessons) {
            Entry e;
            e.kind = "suggestion";
            e.title = lesson;
            e.body = "Lesson from task '" + t.title + "'.";
            e.scope = lessonsScope.empty() ? t.project : lessonsScope;
            e.tags = t.tags;
            e.author = t.agent;
            e.sourceTask = t.id;
            t.relatedEntries.push_back(addEntry(e));
        }
    }
    std::string now = schema::utcNow();
    if (t.completedAt.empty()) t.completedAt = now;
    t.recordedAt = now;
    client_.put(schema::kTasks, t.id, t.toJson());
    return t.id;
}

std::optional<TaskRecord> KnowledgeBase::getTask(const std::string& id) {
    auto doc = client_.get(schema::kTasks, id);
    if (!doc) return std::nullopt;
    return TaskRecord::fromJson(*doc);
}

std::vector<TaskRecord> KnowledgeBase::findTasks(const TaskQuery& q) {
    TissDBClient::Where where;
    if (!q.project.empty()) where["project"] = {q.project};
    if (!q.agent.empty()) where["agent"] = {q.agent};
    if (!q.outcome.empty()) where["outcome"] = {q.outcome};
    std::vector<TaskRecord> out;
    for (const auto& doc : client_.select(schema::kTasks, where)) {
        TaskRecord t = TaskRecord::fromJson(doc);
        if (!hasAllTags(t.tags, q.tags)) continue;
        if (!q.since.empty() && t.completedAt < q.since) continue;
        std::vector<std::string> hay = {t.title, t.summary, t.details};
        hay.insert(hay.end(), t.lessons.begin(), t.lessons.end());
        hay.insert(hay.end(), t.tags.begin(), t.tags.end());
        if (!matchesText(hay, q.text)) continue;
        out.push_back(std::move(t));
    }
    std::stable_sort(out.begin(), out.end(), [](const TaskRecord& a, const TaskRecord& b) {
        return a.completedAt > b.completedAt;
    });
    if (q.limit && out.size() > q.limit) out.resize(q.limit);
    return out;
}

// ==================================================================== projects
std::string KnowledgeBase::registerProject(const Project& p) {
    TissDBClient::validateName(p.name, "project name");
    if (p.name == schema::kGlobalScope) throw std::invalid_argument("'global' is reserved");
    Project merged = p;
    auto existing = getProject(p.name);
    std::string now = schema::utcNow();
    if (existing) {
        auto keep = [](std::string& field, const std::string& old) {
            if (field.empty()) field = old;
        };
        keep(merged.repository, existing->repository);
        keep(merged.description, existing->description);
        keep(merged.buildCmd, existing->buildCmd);
        keep(merged.testCmd, existing->testCmd);
        keep(merged.notes, existing->notes);
        if (merged.languages.empty()) merged.languages = existing->languages;
        merged.createdAt = existing->createdAt.empty() ? now : existing->createdAt;
    } else {
        merged.createdAt = now;
    }
    merged.updatedAt = now;
    client_.put(schema::kProjects, p.name, merged.toJson());
    return p.name;
}

std::optional<Project> KnowledgeBase::getProject(const std::string& name) {
    auto doc = client_.get(schema::kProjects, name);
    if (!doc) return std::nullopt;
    return Project::fromJson(*doc);
}

std::vector<Project> KnowledgeBase::listProjects() {
    std::vector<Project> out;
    for (const auto& doc : client_.select(schema::kProjects)) out.push_back(Project::fromJson(doc));
    std::sort(out.begin(), out.end(), [](const Project& a, const Project& b) { return a.name < b.name; });
    return out;
}

// ==================================================================== briefing
Briefing KnowledgeBase::briefing(const std::string& project, const std::vector<std::string>& tags,
                                 size_t recentTasks) {
    Briefing b;
    b.project = getProject(project);
    b.guidance = guidance(project, tags);
    TaskQuery q;
    q.project = project;
    q.limit = recentTasks;
    b.recentTasks = findTasks(q);
    return b;
}

std::string KnowledgeBase::formatBriefing(const std::string& project,
                                          const std::vector<std::string>& tags, size_t recentTasks) {
    Briefing b = briefing(project, tags, recentTasks);
    std::vector<std::string> lines = {"# Knowledge base briefing: " + project, ""};
    if (b.project) {
        const Project& p = *b.project;
        const std::pair<const char*, const std::string*> fields[] = {
            {"Repository", &p.repository}, {"Description", &p.description},
            {"Build", &p.buildCmd}, {"Test", &p.testCmd}, {"Notes", &p.notes}};
        for (const auto& [label, value] : fields) {
            if (!value->empty()) lines.push_back(std::string("- **") + label + ":** " + *value);
        }
        if (!p.languages.empty()) {
            std::string langs;
            for (const auto& l : p.languages) langs += (langs.empty() ? "" : ", ") + l;
            lines.push_back("- **Languages:** " + langs);
        }
        lines.push_back("");
    }
    const std::map<std::string, std::string> headings = {{"rule", "Rules (must follow)"},
                                                         {"instruction", "Instructions"},
                                                         {"guideline", "Guidelines"},
                                                         {"suggestion", "Suggestions"}};
    for (const auto& kind : schema::kEntryKinds) {
        const auto& entries = b.guidance[kind];
        if (entries.empty()) continue;
        lines.push_back("## " + headings.at(kind));
        for (const auto& e : entries) {
            std::string where = e.scope == schema::kGlobalScope ? "" : " (" + e.scope + ")";
            lines.push_back("- **" + e.title + "**" + where + " [`" + e.id + "`]");
            std::istringstream body(trim(e.body));
            std::string line;
            while (std::getline(body, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                lines.push_back("  " + line);
            }
        }
        lines.push_back("");
    }
    if (!b.recentTasks.empty()) {
        lines.push_back("## Recent tasks");
        for (const auto& t : b.recentTasks) {
            lines.push_back("- " + t.completedAt + " [" + t.outcome + "] **" + t.title + "**" +
                            (t.agent.empty() ? "" : " by " + t.agent) + ": " + t.summary);
            for (const auto& lesson : t.lessons) lines.push_back("  - Lesson: " + lesson);
        }
        lines.push_back("");
    }
    std::string out;
    for (const auto& l : lines) out += l + "\n";
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out + "\n";
}

}  // namespace quanta::kb
