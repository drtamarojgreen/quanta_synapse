#include "knowledge_base/Review.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <map>
#include <set>
#include <sstream>

namespace quanta::kb {

namespace {

const std::string kCmd = "python3 -m quanta_synapse.knowledge_base";
const std::string kReviewCmd = "kb_review";
constexpr int kIsoFields = 6;                       // year, month, day, hour, minute, second
constexpr int kTmYearBase = 1900;                   // std::tm counts years from 1900
constexpr std::time_t kSecondsPerDay = 24 * 60 * 60;
constexpr double kSecondsPerMinute = 60.0;
constexpr size_t kMinCalibrationSamples = 5;        // as MIN_CALIBRATION_SAMPLES in budget.py
constexpr size_t kCommandsListed = 5;               // commands suggested per finding
constexpr size_t kIdsPerCommand = 20;               // ids in one suggested command line
constexpr size_t kTrendShown = 5;                   // SDD health values in the text report
constexpr size_t kActionsShown = 3;                 // commands printed per finding in the text report
constexpr size_t kNumberBuffer = 32;

bool parseTime(const std::string& s, std::time_t& out) {
    std::tm tm{};
    if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour,
                    &tm.tm_min, &tm.tm_sec) != kIsoFields) {
        return false;
    }
    tm.tm_year -= kTmYearBase;
    tm.tm_mon -= 1;
    out = timegm(&tm);
    return true;
}

std::string join(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : sep) + s;
    return out;
}

std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

int severityRank(const std::string& s) { return s == "high" ? 0 : s == "medium" ? 1 : 2; }

bool collectionExists(KnowledgeBase& kb, const std::string& name) {
    auto names = kb.client().listCollections();
    return std::find(names.begin(), names.end(), name) != names.end();
}

// Active working minutes of a task: actual_minutes, else completed - started.
double actualMinutes(const TaskRecord& t) {
    if (t.extra.contains("actual_minutes") && t.extra["actual_minutes"].isNumber()) {
        return t.extra["actual_minutes"].asNumber();
    }
    std::time_t a, b;
    if (parseTime(t.startedAt, a) && parseTime(t.completedAt, b) && b > a) return (b - a) / kSecondsPerMinute;
    return 0;
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

Finding make(const std::string& category, const std::string& severity, const std::string& title,
             const std::string& detail, std::vector<std::string> items, std::vector<std::string> actions = {}) {
    Finding f;
    f.category = category;
    f.severity = severity;
    f.title = title;
    f.detail = detail;
    f.items = std::move(items);
    f.actions = std::move(actions);
    return f;
}

std::string fmt1(double v) {
    char buf[kNumberBuffer];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    return buf;
}

}  // namespace

std::string normalizeTitle(const std::string& title) {
    std::string out;
    bool space = false;
    for (unsigned char c : title) {
        if (std::isalnum(c)) {
            if (space && !out.empty()) out += ' ';
            out += static_cast<char>(std::tolower(c));
            space = false;
        } else {
            space = true;
        }
    }
    return out;
}

size_t ReviewReport::activeEntries() const {
    return static_cast<size_t>(std::count_if(entries.begin(), entries.end(),
                                             [](const Entry& e) { return e.status == schema::kStatusActive; }));
}

ReviewReport review(KnowledgeBase& kb, const std::string& project, int staleDays, const std::string& now) {
    ReviewReport r;
    r.generatedAt = now.empty() ? schema::utcNow() : now;
    r.project = project;
    r.staleDays = staleDays;
    std::time_t nowT = 0;
    parseTime(r.generatedAt, nowT);

    EntryQuery eq;
    eq.project = project;
    eq.status.clear();  // any status
    r.entries = kb.findEntries(eq);
    TaskQuery tq;
    tq.project = project;
    r.tasks = kb.findTasks(tq);
    for (const auto& p : kb.listProjects()) r.projects.push_back(p.name);
    for (const auto& m : kb.client().select(schema::kMeta, {{"kind", {"template"}}})) {
        r.templates.push_back(m.getString("template"));
    }
    std::sort(r.templates.begin(), r.templates.end());

    std::vector<const Entry*> active;
    std::map<std::string, const Entry*> byId;
    for (const auto& e : r.entries) {
        byId[e.id] = &e;
        if (e.status == schema::kStatusActive) active.push_back(&e);
    }
    const std::set<std::string> projects(r.projects.begin(), r.projects.end());

    // Calibration per agent (median actual/estimate, at least 5 tasks).
    std::map<std::string, std::vector<double>> ratios;
    for (const auto& t : r.tasks) {
        double est = t.extra.contains("estimate_minutes") && t.extra["estimate_minutes"].isNumber()
                         ? t.extra["estimate_minutes"].asNumber() : 0;
        double act = actualMinutes(t);
        if (!t.agent.empty() && est > 0 && act > 0) ratios[t.agent].push_back(act / est);
    }
    for (const auto& [agent, v] : ratios) {
        if (v.size() >= kMinCalibrationSamples) r.calibration.push_back({agent, median(v), v.size()});
    }

    // 1. Failed or partial tasks without a lesson.
    std::vector<std::string> unlearned;
    for (const auto& t : r.tasks) {
        if ((t.outcome == "failed" || t.outcome == "partial") && t.lessons.empty()) unlearned.push_back(t.id);
    }
    if (!unlearned.empty()) {
        std::vector<std::string> actions;
        for (size_t i = 0; i < unlearned.size() && i < kCommandsListed; ++i) actions.push_back(kCmd + " get " + unlearned[i]);
        r.findings.push_back(make("unlearned_failures", "high",
                                  std::to_string(unlearned.size()) + " failed or partial tasks recorded no lesson",
                                  "A failure without a lesson will be repeated; record what was learned.",
                                  unlearned, actions));
    }

    // 2. SDD regressions.
    if (collectionExists(kb, "kb_sdd_runs")) {
        TissDBClient::Where where;
        if (!project.empty()) where["project"] = {project};
        std::map<std::string, std::vector<Json>> runs;
        for (auto& run : kb.client().select("kb_sdd_runs", where)) runs[run.getString("project")].push_back(run);
        for (auto& [proj, list] : runs) {
            std::sort(list.begin(), list.end(), [](const Json& a, const Json& b) {
                if (a.getString("recorded_at") != b.getString("recorded_at"))
                    return a.getString("recorded_at") < b.getString("recorded_at");
                return a.getNumber("recorded_ns") < b.getNumber("recorded_ns");
            });
            SddSummary s;
            const Json& last = list.back();
            s.project = proj;
            s.outcome = last.getString("outcome");
            s.recordedAt = last.getString("recorded_at");
            s.failures = last.getStringArray("failures");
            for (const auto& run : list) {
                if (run.contains("health") && run["health"].isNumber()) s.history.push_back(run["health"].asNumber());
            }
            s.hasHealth = last.contains("health") && last["health"].isNumber();
            if (s.hasHealth) s.health = last["health"].asNumber();
            const bool fell = s.hasHealth && list.size() > 1 && list[list.size() - 2].contains("health") &&
                              list[list.size() - 2]["health"].isNumber() &&
                              s.health < list[list.size() - 2]["health"].asNumber();
            if (fell || s.outcome == "failed") {
                std::string detail = fell ? "health " + fmt1(list[list.size() - 2]["health"].asNumber()) + " -> " +
                                                fmt1(s.health) : "";
                if (!s.failures.empty()) detail += (detail.empty() ? "" : "; ") + join(s.failures, "; ");
                r.findings.push_back(make("sdd_regressions", fell ? "high" : "medium",
                                          "SDD for " + proj + ": " + (fell ? "health fell" : "latest run failed"),
                                          detail, {last.getString("_id")},
                                          {kCmd + " sdd-status --project " + proj + " --history"}));
            }
            r.sdd.push_back(s);
        }
    }

    // 3. Duplicates: keep the highest priority, then the oldest.
    std::map<std::pair<std::string, std::string>, std::vector<const Entry*>> groups;
    for (const auto* e : active) groups[{e->kind, normalizeTitle(e->title)}].push_back(e);
    for (auto& [key, group] : groups) {
        if (group.size() < 2) continue;
        std::sort(group.begin(), group.end(), [](const Entry* a, const Entry* b) {
            if (a->priority != b->priority) return a->priority > b->priority;
            if (a->createdAt != b->createdAt) return a->createdAt < b->createdAt;
            return a->id < b->id;
        });
        Finding f = make("duplicate_entries", "medium",
                         std::to_string(group.size()) + " " + key.first + "s titled '" + group[0]->title + "'", "",
                         {});
        f.keepId = group[0]->id;
        for (const auto* e : group) f.items.push_back(e->id);
        for (size_t i = 1; i < group.size(); ++i) f.mergeIds.push_back(group[i]->id);
        f.detail = "keep " + f.keepId + " (" + group[0]->scope + "), merge " + join(f.mergeIds, ", ");
        f.actions.push_back(kReviewCmd + " merge " + f.keepId + " " + join(f.mergeIds, " "));
        r.findings.push_back(f);
    }

    // 4. Recurring lessons that are not yet stronger guidance.
    std::set<std::string> strong;
    for (const auto* e : active) {
        if (e->kind != "suggestion") strong.insert(normalizeTitle(e->title));
    }
    std::map<std::string, std::pair<std::string, std::vector<std::string>>> lessons;
    for (const auto& t : r.tasks) {
        std::set<std::string> seen;
        for (const auto& l : t.lessons) {
            auto key = normalizeTitle(l);
            if (!seen.insert(key).second) continue;
            auto& slot = lessons[key];
            if (slot.first.empty()) slot.first = l;
            slot.second.push_back(t.id);
        }
    }
    for (const auto& [key, info] : lessons) {
        if (info.second.size() < 2 || strong.count(key)) continue;
        Finding f = make("recurring_lessons", "medium",
                         "Lesson recorded by " + std::to_string(info.second.size()) + " tasks: '" + info.first + "'",
                         "Promote recurring lessons into guidelines or rules.", info.second);
        for (const auto* e : active) {
            if (e->kind == "suggestion" && normalizeTitle(e->title) == key) {
                if (f.promoteId.empty()) f.promoteId = e->id;
                f.items.push_back(e->id);
            }
        }
        f.actions.push_back(f.promoteId.empty() ? kCmd + " add guideline " + shellQuote(info.first)
                                                : kReviewCmd + " promote " + f.promoteId + " --kind guideline");
        r.findings.push_back(f);
    }

    // 5. Deprecated entries whose replacement is not active.
    for (const auto& e : r.entries) {
        if (e.status != schema::kStatusDeprecated || e.supersededBy.empty()) continue;
        std::optional<Entry> target;
        if (byId.count(e.supersededBy)) target = *byId[e.supersededBy];
        else target = kb.getEntry(e.supersededBy);  // may lie outside the reviewed project
        if (!target || target->status != schema::kStatusActive) {
            r.findings.push_back(make("broken_supersession", "medium",
                                      "'" + e.title + "' is superseded by " + e.supersededBy + ", which is not active",
                                      "Readers following the replacement find nothing.", {e.id, e.supersededBy},
                                      {kCmd + " get " + e.supersededBy}));
        }
    }

    // 6. Template entries edited in the knowledge base.
    for (const auto* e : active) {
        if (!e->extra.getString("template").empty() && e->version > 1) {
            r.findings.push_back(make("edited_template_entries", "medium",
                                      "Template entry '" + e->title + "' was edited in the knowledge base",
                                      "Reinstalling template '" + e->extra.getString("template") +
                                          "' stops until the edit is copied into its source.",
                                      {e->id}, {kCmd + " get " + e->id}));
        }
    }

    // 7. Timers left running.
    if (collectionExists(kb, "kb_timers")) {
        for (const auto& t : kb.client().select("kb_timers")) {
            std::time_t started;
            if (t.getString("status") == "stopped" || !parseTime(t.getString("started_at"), started)) continue;
            if (!project.empty() && t.getString("project") != project) continue;
            if (nowT - started > kSecondsPerDay) {
                r.findings.push_back(make("forgotten_timers", "low",
                                          "Timer " + t.getString("_id") + " has run since " + t.getString("started_at"),
                                          "Stop it, or its task's time will be wrong.", {t.getString("_id")},
                                          {kCmd + " timer stop " + t.getString("_id")}));
            }
        }
    }

    // 8. Entries scoped to unregistered projects.
    std::vector<std::string> orphanIds;
    std::set<std::string> orphanScopes;
    for (const auto* e : active) {
        if (e->scope != schema::kGlobalScope && !projects.count(e->scope)) {
            orphanIds.push_back(e->id);
            orphanScopes.insert(e->scope);
        }
    }
    if (!orphanIds.empty()) {
        std::vector<std::string> actions;
        for (const auto& s : orphanScopes) actions.push_back(kCmd + " project " + s);
        r.findings.push_back(make("orphan_scopes", "low",
                                  std::to_string(orphanIds.size()) + " entries are scoped to unregistered projects",
                                  join({orphanScopes.begin(), orphanScopes.end()}, ", "), orphanIds, actions));
    }

    // 9. Stale entries (template rows are refreshed by reinstalling their template).
    std::vector<std::string> stale;
    const std::time_t cutoff = nowT - static_cast<std::time_t>(staleDays) * kSecondsPerDay;
    for (const auto* e : active) {
        if (!e->extra.getString("template").empty()) continue;
        std::time_t updated = 0, reviewed = 0;
        bool hasUpdated = parseTime(e->updatedAt, updated);
        bool hasReviewed = parseTime(e->extra.getString("reviewed_at"), reviewed);
        if ((hasUpdated || hasReviewed) && std::max(updated, reviewed) < cutoff) stale.push_back(e->id);
    }
    if (!stale.empty()) {
        std::vector<std::string> first(stale.begin(), stale.begin() + std::min(stale.size(), kIdsPerCommand));
        r.findings.push_back(make("stale_entries", "low",
                                  std::to_string(stale.size()) + " entries not updated or reviewed in " +
                                      std::to_string(staleDays) + " days",
                                  "Confirm they still hold (mark reviewed), update or deprecate them.", stale,
                                  {kReviewCmd + " mark " + join(first, " ")}));
    }

    // 10. Untagged entries.
    std::vector<std::string> untagged;
    for (const auto* e : active) {
        if (e->tags.empty() && e->extra.getString("template").empty()) untagged.push_back(e->id);
    }
    if (!untagged.empty()) {
        r.findings.push_back(make("untagged_entries", "low",
                                  std::to_string(untagged.size()) + " active entries have no tags",
                                  "Tags let briefings and searches select them.", untagged,
                                  {kCmd + " update " + untagged[0] + " --tag <tag>"}));
    }

    // 11. Tasks without estimates.
    std::vector<std::string> noEstimate;
    for (const auto& t : r.tasks) {
        if (!t.extra.contains("estimate_minutes")) noEstimate.push_back(t.id);
    }
    if (!noEstimate.empty()) {
        r.findings.push_back(make("missing_estimates", "low",
                                  std::to_string(noEstimate.size()) + " of " + std::to_string(r.tasks.size()) +
                                      " tasks have no estimate",
                                  "Estimate calibration learns only from tasks with an estimate and an actual time.",
                                  noEstimate));
    }

    std::stable_sort(r.findings.begin(), r.findings.end(), [](const Finding& a, const Finding& b) {
        return severityRank(a.severity) < severityRank(b.severity);
    });
    return r;
}

void mergeEntries(KnowledgeBase& kb, const std::string& keepId, const std::vector<std::string>& duplicateIds) {
    auto keep = kb.getEntry(keepId);
    if (!keep || keep->status != schema::kStatusActive) {
        throw KnowledgeBaseError("Entry '" + keepId + "' is not an active entry");
    }
    if (duplicateIds.empty()) throw std::invalid_argument("give the entries to merge into " + keepId);
    std::vector<std::string> tags = keep->tags;
    std::vector<Entry> dups;
    for (const auto& id : duplicateIds) {
        if (id == keepId) throw KnowledgeBaseError("An entry cannot be merged into itself");
        auto dup = kb.getEntry(id);
        if (!dup) throw KnowledgeBaseError("Entry '" + id + "' not found");
        for (const auto& t : dup->tags) {
            if (std::find(tags.begin(), tags.end(), t) == tags.end()) tags.push_back(t);
        }
        dups.push_back(*dup);
    }
    for (const auto& dup : dups) kb.deprecateEntry(dup.id, keepId, "duplicate of " + keepId + " (kb_review merge)");
    if (tags != keep->tags) kb.updateEntry(keepId, [&](Entry& e) { e.tags = tags; });
}

Entry promoteEntry(KnowledgeBase& kb, const std::string& id, const std::string& kind, int priority) {
    if (!schema::isEntryKind(kind)) throw std::invalid_argument("Invalid entry kind '" + kind + "'");
    return kb.updateEntry(id, [&](Entry& e) {
        e.kind = kind;
        e.priority = priority > 0 ? priority : std::max(e.priority, schema::defaultPriority(kind));
    });
}

void markReviewed(KnowledgeBase& kb, const std::vector<std::string>& ids, const std::string& now) {
    const std::string stamp = now.empty() ? schema::utcNow() : now;
    for (const auto& id : ids) {
        auto doc = kb.client().get(schema::kEntries, id);
        if (!doc) throw KnowledgeBaseError("Entry '" + id + "' not found");
        doc->erase("_id");
        (*doc)["reviewed_at"] = stamp;
        kb.client().put(schema::kEntries, id, *doc);
    }
}

std::string formatReview(const ReviewReport& r) {
    std::map<std::string, int> byKind, byStatus, byOutcome;
    for (const auto& e : r.entries) {
        byKind[e.kind]++;
        byStatus[e.status]++;
    }
    for (const auto& t : r.tasks) byOutcome[t.outcome]++;
    auto counts = [](const std::map<std::string, int>& m) {
        std::string out;
        for (const auto& [k, v] : m) out += (out.empty() ? "" : ", ") + k + " " + std::to_string(v);
        return out;
    };
    std::ostringstream out;
    out << "Knowledge base review" << (r.project.empty() ? "" : " for " + r.project) << " (" << r.generatedAt
        << ")\n\n"
        << "Entries: " << r.entries.size() << "  " << counts(byKind) << "  |  " << counts(byStatus) << "\n"
        << "Tasks:   " << r.tasks.size() << "  " << counts(byOutcome) << "\n"
        << "Projects: " << (r.projects.empty() ? "-" : join(r.projects, ", ")) << "\n"
        << "Templates: " << (r.templates.empty() ? "-" : join(r.templates, ", ")) << "\n";
    if (!r.calibration.empty()) {
        out << "Calibration:";
        for (const auto& c : r.calibration) {
            char ratio[kNumberBuffer];
            std::snprintf(ratio, sizeof ratio, "%.3f", c.ratio);
            out << " " << c.agent << " x" << ratio << " (" << c.samples << " tasks)";
        }
        out << "\n";
    }
    for (const auto& s : r.sdd) {
        std::vector<std::string> trend;
        for (size_t i = s.history.size() > kTrendShown ? s.history.size() - kTrendShown : 0; i < s.history.size(); ++i) {
            trend.push_back(fmt1(s.history[i]));
        }
        out << "SDD " << s.project << ": " << s.outcome << ", health " << (trend.empty() ? "-" : join(trend, " -> "))
            << "\n";
    }
    out << "\nFindings: " << r.findings.size() << "\n";
    if (r.findings.empty()) out << "  nothing needs attention\n";
    for (const auto& f : r.findings) {
        char sev[kNumberBuffer];
        std::snprintf(sev, sizeof sev, "%-6s", f.severity.c_str());
        out << "  [" << sev << "] " << f.category << ": " << f.title << "\n";
        if (!f.detail.empty()) out << "           " << f.detail << "\n";
        for (size_t i = 0; i < f.actions.size() && i < kActionsShown; ++i) out << "           $ " << f.actions[i] << "\n";
    }
    return out.str();
}

Json reviewJson(const ReviewReport& r) {
    Json out = Json::Object{};
    out["generated_at"] = r.generatedAt;
    out["project"] = r.project;
    out["stale_days"] = r.staleDays;
    Json::Array findings;
    for (const auto& f : r.findings) {
        Json j = Json::Object{};
        j["category"] = f.category;
        j["severity"] = f.severity;
        j["title"] = f.title;
        j["detail"] = f.detail;
        j["items"] = Json(f.items);
        j["actions"] = Json(f.actions);
        findings.push_back(j);
    }
    out["findings"] = findings;
    Json::Array entries, tasks, sdd, calibration;
    for (const auto& e : r.entries) {
        Json j = e.toJson();
        j["id"] = e.id;
        entries.push_back(j);
    }
    for (const auto& t : r.tasks) {
        Json j = t.toJson();
        j["id"] = t.id;
        tasks.push_back(j);
    }
    for (const auto& s : r.sdd) {
        Json j = Json::Object{};
        j["project"] = s.project;
        j["outcome"] = s.outcome;
        j["recorded_at"] = s.recordedAt;
        j["health"] = s.hasHealth ? Json(s.health) : Json();
        Json::Array hist;
        for (double h : s.history) hist.push_back(h);
        j["history"] = hist;
        j["failures"] = Json(s.failures);
        sdd.push_back(j);
    }
    for (const auto& c : r.calibration) {
        Json j = Json::Object{};
        j["agent"] = c.agent;
        j["ratio"] = c.ratio;
        j["samples"] = static_cast<double>(c.samples);
        calibration.push_back(j);
    }
    out["entries"] = entries;
    out["tasks"] = tasks;
    out["sdd"] = sdd;
    out["calibration"] = calibration;
    out["projects"] = Json(r.projects);
    out["templates"] = Json(r.templates);
    return out;
}

}  // namespace quanta::kb
