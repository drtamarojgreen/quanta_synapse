#pragma once
// Knowledge base schema constants. Mirrors python/quanta_synapse/knowledge_base/schema.py;
// keep the two in sync.

#include <array>
#include <string>
#include <vector>

namespace quanta::kb::schema {

inline constexpr int kSchemaVersion = 1;

inline const std::string kEntries = "kb_entries";
inline const std::string kTasks = "kb_tasks";
inline const std::string kProjects = "kb_projects";
inline const std::string kMeta = "kb_meta";
inline const std::string kMetaDocId = "schema";
inline const std::array<std::string, 4> kCollections = {kEntries, kTasks, kProjects, kMeta};

// Entry kinds, from most to least binding.
inline const std::array<std::string, 4> kEntryKinds = {"rule", "instruction", "guideline",
                                                       "suggestion"};
int defaultPriority(const std::string& kind);  // rule 9, instruction 7, guideline 5, suggestion 3
bool isEntryKind(const std::string& kind);

inline const std::string kStatusActive = "active";
inline const std::string kStatusDeprecated = "deprecated";

inline const std::array<std::string, 4> kTaskOutcomes = {"success", "partial", "failed",
                                                         "abandoned"};
bool isTaskOutcome(const std::string& outcome);

inline const std::string kGlobalScope = "global";

// Current UTC time as ISO-8601 (e.g. 2026-12-11T10:28:17Z).
std::string utcNow();

// Tag helpers: tags are lower-cased, sanitised to [a-z0-9_.+#-] (spaces become
// '-'), de-duplicated, and stored as ",a,b," so LIKE '%,a,%' can match them.
std::string normalizeTag(const std::string& tag);
std::vector<std::string> normalizeTags(const std::vector<std::string>& tags);
std::string encodeTags(const std::vector<std::string>& tags);
std::vector<std::string> decodeTags(const std::string& encoded);

}  // namespace quanta::kb::schema
