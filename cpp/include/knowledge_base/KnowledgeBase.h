#pragma once
// Agent-facing knowledge base API (C++). Mirrors the Python KnowledgeBase class
// (python/quanta_synapse/knowledge_base/knowledge_base.py); both read and write
// the same documents, so agents in either language share one knowledge base.
//
//   quanta::kb::KnowledgeBase kb;                       // QS_KB_* env settings
//   std::cout << kb.formatBriefing("quanta_synapse");   // read before working
//   quanta::kb::TaskRecord t;
//   t.project = "quanta_synapse"; t.title = "Add X"; t.summary = "...";
//   t.lessons = {"Run make clean after editing headers"};
//   kb.recordTask(t);

#include "knowledge_base/Json.h"
#include "knowledge_base/Schema.h"
#include "knowledge_base/TissDBClient.h"

#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace quanta::kb {

class KnowledgeBaseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// A rule, instruction, guideline or suggestion.
struct Entry {
    std::string id;
    std::string kind;                         // see schema::kEntryKinds
    std::string title;
    std::string body;
    std::string scope = schema::kGlobalScope;  // "global" or a project name
    std::vector<std::string> tags;
    int priority = 0;                         // 1..10; 0 = default for kind
    std::string status = schema::kStatusActive;
    std::string author;
    std::string sourceTask;
    std::string supersededBy;
    int version = 0;
    std::string createdAt;
    std::string updatedAt;
    // Fields this struct does not model (e.g. 'template' on rows created by a
    // knowledge base SQL template). Preserved on read-modify-write.
    Json extra = Json::Object{};

    static Entry fromJson(const Json& doc);
    Json toJson() const;  // storage form (no _id)
};

// Record of a completed agent task.
struct TaskRecord {
    std::string id;
    std::string project;
    std::string repository;
    std::string title;
    std::string summary;
    std::string details;
    std::string outcome = "success";  // see schema::kTaskOutcomes
    std::string agent;
    std::vector<std::string> filesChanged;
    std::vector<std::string> commands;
    std::vector<std::string> lessons;
    std::vector<std::string> relatedEntries;
    std::vector<std::string> tags;
    std::string startedAt;
    std::string completedAt;  // defaults to now
    std::string recordedAt;
    // Fields this struct does not model (e.g. 'template' on rows created by a
    // knowledge base SQL template). Preserved on read-modify-write.
    Json extra = Json::Object{};

    static TaskRecord fromJson(const Json& doc);
    Json toJson() const;
};

struct Project {
    std::string name;
    std::string repository;
    std::string description;
    std::vector<std::string> languages;
    std::string buildCmd;
    std::string testCmd;
    std::string notes;
    std::string createdAt;
    std::string updatedAt;
    // Fields this struct does not model (e.g. 'template' on rows created by a
    // knowledge base SQL template). Preserved on read-modify-write.
    Json extra = Json::Object{};

    static Project fromJson(const Json& doc);
    Json toJson() const;
};

struct EntryQuery {
    std::vector<std::string> kinds;  // empty = all kinds
    std::string project;             // empty = all scopes
    bool includeGlobal = true;       // with project: also return global entries
    std::vector<std::string> tags;   // entries must have all of these
    std::string text;                // every word must appear (case-insensitive)
    std::string status = schema::kStatusActive;  // empty = any status
    size_t limit = 0;                // 0 = no limit
};

struct TaskQuery {
    std::string project;
    std::string agent;
    std::string outcome;
    std::vector<std::string> tags;
    std::string text;
    std::string since;  // ISO-8601; only tasks completed at/after this time
    size_t limit = 0;
};

using Guidance = std::map<std::string, std::vector<Entry>>;  // kind -> entries

struct Briefing {
    std::optional<Project> project;
    Guidance guidance;
    std::vector<TaskRecord> recentTasks;
};

class KnowledgeBase {
public:
    explicit KnowledgeBase(ClientConfig config = ClientConfig::fromEnv());

    TissDBClient& client() { return client_; }

    // Lifecycle
    bool isAvailable();
    std::optional<Json> schemaInfo();  // nullopt if setup has not run
    void ensureSchema();               // create database + collections (idempotent)

    // Entries
    std::string addEntry(Entry entry);  // returns id; fills defaults
    std::optional<Entry> getEntry(const std::string& id);
    // Apply `mutate` to the stored entry and save it (bumps version/updatedAt).
    // If expectedVersion >= 0 and differs from the stored version, throws.
    Entry updateEntry(const std::string& id, const std::function<void(Entry&)>& mutate,
                      int expectedVersion = -1);
    Entry deprecateEntry(const std::string& id, const std::string& supersededBy = "",
                         const std::string& reason = "");
    bool deleteEntry(const std::string& id);
    std::vector<Entry> findEntries(const EntryQuery& query = {});
    Guidance guidance(const std::string& project = "", const std::vector<std::string>& tags = {});

    // Tasks
    // promoteLessons adds each lesson as a suggestion entry, scoped lessonsScope
    // ("global" or a project; default: the task's project).
    std::string recordTask(TaskRecord task, bool promoteLessons = false, const std::string& lessonsScope = "");
    std::optional<TaskRecord> getTask(const std::string& id);
    std::vector<TaskRecord> findTasks(const TaskQuery& query = {});

    // Projects
    std::string registerProject(const Project& project);  // create or merge-update
    std::optional<Project> getProject(const std::string& name);
    std::vector<Project> listProjects();

    static constexpr size_t kDefaultRecentTasks = 5;

    // Briefing for an agent about to work on a project.
    Briefing briefing(const std::string& project, const std::vector<std::string>& tags = {},
                      size_t recentTasks = kDefaultRecentTasks);
    std::string formatBriefing(const std::string& project,
                               const std::vector<std::string>& tags = {},
                               size_t recentTasks = kDefaultRecentTasks);

private:
    TissDBClient client_;
};

// Generates ids like "rule-20261211-1a2b3c4d" (same format as Python).
std::string newId(const std::string& prefix);

}  // namespace quanta::kb
