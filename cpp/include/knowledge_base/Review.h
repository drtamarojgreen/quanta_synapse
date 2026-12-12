#pragma once
// Reviewing the knowledge base: what needs attention, and actions that fix it.
// Used by the kb_review application (cpp/tools/kb_review.cpp).
//
// Findings (category: what it means -> how to resolve it):
//   unlearned_failures       failed/partial tasks without a lesson -> add the lesson
//   sdd_regressions          SDD health fell, or the latest run failed
//   duplicate_entries        active entries of one kind with the same title -> merge
//   recurring_lessons        a lesson recorded by several tasks -> promote to a guideline
//   broken_supersession      deprecated entry whose replacement is not active
//   edited_template_entries  template rows edited in the KB (a reinstall stops)
//   forgotten_timers         timers running for more than a day -> stop them
//   orphan_scopes            entries scoped to an unregistered project
//   stale_entries            not updated or reviewed for staleDays -> mark reviewed
//   untagged_entries         active entries without tags
//   missing_estimates        tasks without an estimate (calibration cannot use them)

#include "knowledge_base/KnowledgeBase.h"

#include <map>
#include <string>
#include <vector>

namespace quanta::kb {

constexpr int kDefaultStaleDays = 90;  // entries not updated or reviewed for this long are stale

struct Finding {
    std::string category;
    std::string severity;  // high, medium, low
    std::string title;
    std::string detail;
    std::vector<std::string> items;    // ids of entries, tasks, runs or timers
    std::vector<std::string> actions;  // commands that resolve it
    // For findings the application can act on directly:
    std::string keepId;                // duplicate_entries: the entry kept
    std::vector<std::string> mergeIds; // duplicate_entries: the entries merged into it
    std::string promoteId;             // recurring_lessons: the suggestion to promote
};

struct AgentCalibration {
    std::string agent;
    double ratio = 1.0;  // median actual / estimate
    size_t samples = 0;
};

struct SddSummary {
    std::string project;
    std::string outcome;
    std::string recordedAt;
    bool hasHealth = false;
    double health = 0;
    std::vector<double> history;     // health of every run, oldest first
    std::vector<std::string> failures;
    std::map<std::string, double> scores;  // latest run's per-card scores
};

struct ReviewReport {
    std::string generatedAt;
    std::string project;  // empty: the whole knowledge base
    int staleDays = kDefaultStaleDays;
    std::vector<Entry> entries;  // every entry in scope, any status
    std::vector<TaskRecord> tasks;
    std::vector<std::string> projects;
    std::vector<std::string> templates;
    std::vector<AgentCalibration> calibration;
    std::vector<SddSummary> sdd;
    std::vector<Finding> findings;  // most severe first

    size_t activeEntries() const;
};

// now: ISO-8601 time to review at (default: the current time).
ReviewReport review(KnowledgeBase& kb, const std::string& project = "", int staleDays = kDefaultStaleDays,
                    const std::string& now = "");

std::string normalizeTitle(const std::string& title);

// Actions.
// Deprecates each duplicate (superseded by keepId) and adds its tags to keepId.
void mergeEntries(KnowledgeBase& kb, const std::string& keepId, const std::vector<std::string>& duplicateIds);
// Changes an entry's kind (default guideline) and raises its priority to the kind's default.
Entry promoteEntry(KnowledgeBase& kb, const std::string& id, const std::string& kind = "guideline",
                   int priority = 0);
// Records that entries were checked and still hold (reviewed_at); content and version are unchanged.
void markReviewed(KnowledgeBase& kb, const std::vector<std::string>& ids, const std::string& now = "");
// Appends a lesson to an existing task record (optionally promoting it to a project-scoped suggestion).
void addTaskLesson(KnowledgeBase& kb, const std::string& taskId, const std::string& lesson, bool promote = false);

// Output.
std::string formatReview(const ReviewReport& report);
Json reviewJson(const ReviewReport& report);

}  // namespace quanta::kb
