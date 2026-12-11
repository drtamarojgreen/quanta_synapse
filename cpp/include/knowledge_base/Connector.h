#pragma once
// KnowledgeBaseConnector: feeds and queries the knowledge base over the
// QuantaSynapse connector (the C++ counterpart of the Python
// quanta_synapse.knowledge_base.bridge).
//
// Signals carry JSON in Signal::content; Signal::type is the topic.
//
// Feeding (fields as in the Python bridge and record_task):
//   kb.task.completed   {"project","title","summary", "outcome","agent","lessons":[..],
//                        "promote_lessons","lessons_scope","estimate_minutes",
//                        "actual_minutes","elapsed_minutes","waiting_minutes","size", ...}
//   kb.sdd.run          {"project","results_path"}   card_runner --json output
//   kb.entry.proposed   {"kind","title","body","scope","tags":[..],"priority","author"}
//   -> kb.recorded {"topic","id","request_id"} or kb.rejected {"topic","error","request_id"}
//
// Accessing (replies go to the requester: Signal::receiver = request sender):
//   kb.briefing.request {"project","tags":[..],"recent":5}   -> kb.briefing {"text","briefing"}
//   kb.entries.request  {"kind","project","tags","text","status","limit"} -> kb.entries {"entries":[..]}
//   kb.tasks.request    {"project","agent","outcome","text","since","limit"} -> kb.tasks {"tasks":[..]}
//
// Every reply echoes the request's "request_id" and has "ok": true/false.
// Requests that fail are answered with "ok": false and "error"; feeding
// messages that fail are reported on kb.rejected. Nothing throws out of a
// callback, so one bad message cannot break the connector.

#include "QuantaSynapse.h"
#include "Signal.h"
#include "knowledge_base/KnowledgeBase.h"

#include <mutex>
#include <string>
#include <vector>

namespace quanta::kb {

namespace topics {
inline const std::string kTaskCompleted = "kb.task.completed";
inline const std::string kSddRun = "kb.sdd.run";
inline const std::string kEntryProposed = "kb.entry.proposed";
inline const std::string kRecorded = "kb.recorded";
inline const std::string kRejected = "kb.rejected";
inline const std::string kBriefingRequest = "kb.briefing.request";
inline const std::string kBriefing = "kb.briefing";
inline const std::string kEntriesRequest = "kb.entries.request";
inline const std::string kEntries = "kb.entries";
inline const std::string kTasksRequest = "kb.tasks.request";
inline const std::string kTasks = "kb.tasks";
}  // namespace topics

// A signal for `topic` carrying `content` as JSON.
Signal makeSignal(const std::string& sender, const std::string& topic, const Json& content,
                  const std::string& receiver = "");

class KnowledgeBaseConnector {
public:
    struct Outcome {
        std::string topic;
        std::string detail;  // stored id, or the reason it was rejected
    };

    KnowledgeBaseConnector(KnowledgeBase& kb, QuantaSynapse& synapse, std::string name = "knowledge_base");

    // Subscribes to the feeding and request topics. Returns *this.
    KnowledgeBaseConnector& attach();

    std::vector<Outcome> recorded() const;
    std::vector<Outcome> rejected() const;

    // The operations behind the topics, usable without the connector.
    // They throw std::invalid_argument / TissDBError / KnowledgeBaseError.
    std::string recordTask(const Json& message);
    std::string recordSddRun(const Json& message);
    std::string addEntry(const Json& message);
    Json briefing(const Json& request);
    Json entries(const Json& request);
    Json tasks(const Json& request);

private:
    void feed(const std::string& topic, const Signal& signal, std::string (KnowledgeBaseConnector::*op)(const Json&));
    void answer(const std::string& replyTopic, const Signal& signal, Json (KnowledgeBaseConnector::*op)(const Json&));

    KnowledgeBase& kb_;
    QuantaSynapse& synapse_;
    std::string name_;
    mutable std::mutex mutex_;
    std::vector<Outcome> recorded_;
    std::vector<Outcome> rejected_;
};

}  // namespace quanta::kb
