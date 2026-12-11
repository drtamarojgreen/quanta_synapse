// kb_cli: command-line access to the knowledge base through the C++ interface.
//
//   kb_cli status
//   kb_cli briefing <project> [--tag T]...
//   kb_cli find [--kind K]... [--project P] [--no-global] [--tag T]... [--text "words"] [--limit N]
//   kb_cli get <id>
//   kb_cli add <kind> <title> [--body B] [--scope S] [--tag T]... [--priority N] [--author A]
//   kb_cli deprecate <id> [--superseded-by ID] [--reason R]
//   kb_cli record-task --project P --title T --summary S [--outcome O] [--agent A]
//                      [--file F]... [--command C]... [--lesson L]... [--tag T]... [--promote-lessons]
//   kb_cli tasks [--project P] [--agent A] [--outcome O] [--text W] [--since ISO] [--limit N]
//   kb_cli projects
//
// Connection settings: QS_KB_HOST, QS_KB_PORT, QS_KB_DB, QS_KB_TOKEN.

#include "knowledge_base/KnowledgeBase.h"

#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace quanta::kb;

namespace {

struct Args {
    std::vector<std::string> positional;
    std::map<std::string, std::vector<std::string>> options;
    std::set<std::string> flags;

    std::string get(const std::string& k, const std::string& def = "") const {
        auto it = options.find(k);
        return it == options.end() || it->second.empty() ? def : it->second.back();
    }
    std::vector<std::string> all(const std::string& k) const {
        auto it = options.find(k);
        return it == options.end() ? std::vector<std::string>{} : it->second;
    }
};

const std::set<std::string> kFlagOptions = {"--no-global", "--promote-lessons"};

Args parseArgs(int argc, char** argv, int start) {
    Args a;
    for (int i = start; i < argc; ++i) {
        std::string s = argv[i];
        if (s.rfind("--", 0) == 0) {
            if (kFlagOptions.count(s)) {
                a.flags.insert(s);
            } else if (i + 1 < argc) {
                a.options[s].push_back(argv[++i]);
            } else {
                throw std::invalid_argument("Option " + s + " requires a value");
            }
        } else {
            a.positional.push_back(s);
        }
    }
    return a;
}

std::string join(const std::vector<std::string>& v, const std::string& sep = ", ") {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : sep) + s;
    return out;
}

void printEntry(const Entry& e) {
    std::cout << e.id << "  " << e.kind << "  p" << e.priority << "  " << e.scope
              << (e.status == "active" ? "" : "  [" + e.status + "]") << "\n    " << e.title << "\n";
    if (!e.tags.empty()) std::cout << "    tags: " << join(e.tags) << "\n";
}

void printTask(const TaskRecord& t) {
    std::cout << t.id << "  " << t.completedAt << "  " << t.outcome << "  " << t.project
              << (t.agent.empty() ? "" : "  by " + t.agent) << "\n    " << t.title << ": "
              << t.summary << "\n";
}

int usage() {
    std::cerr << "Usage: kb_cli <status|briefing|find|get|add|deprecate|record-task|tasks|projects> ...\n"
                 "See the comment at the top of cpp/tools/kb_cli.cpp for options.\n";
    return 2;
}

int run(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string cmd = argv[1];
    Args a = parseArgs(argc, argv, 2);
    KnowledgeBase kb;

    if (cmd == "status") {
        if (!kb.isAvailable()) {
            std::cout << "TissDB is NOT reachable at " << kb.client().baseUrl() << "\n";
            return 1;
        }
        auto info = kb.schemaInfo();
        std::cout << "TissDB reachable at " << kb.client().baseUrl() << "\n";
        if (!info) {
            std::cout << "Knowledge base '" << kb.client().config().database << "' is not set up\n";
            return 1;
        }
        std::cout << "Knowledge base '" << kb.client().config().database << "' schema v"
                  << info->getNumber("schema_version") << " (created "
                  << info->getString("created_at") << ")\n";
    } else if (cmd == "briefing") {
        if (a.positional.empty()) return usage();
        std::cout << kb.formatBriefing(a.positional[0], a.all("--tag"));
    } else if (cmd == "find") {
        EntryQuery q;
        q.kinds = a.all("--kind");
        q.project = a.get("--project");
        q.includeGlobal = !a.flags.count("--no-global");
        q.tags = a.all("--tag");
        q.text = a.get("--text");
        q.status = a.get("--status", "active");
        if (q.status == "any") q.status.clear();
        q.limit = std::stoul(a.get("--limit", "0"));
        auto res = kb.findEntries(q);
        if (res.empty()) std::cout << "(no entries)\n";
        for (const auto& e : res) printEntry(e);
    } else if (cmd == "get") {
        if (a.positional.empty()) return usage();
        const std::string& id = a.positional[0];
        if (auto doc = kb.client().get(schema::kEntries, id)) {
            std::cout << doc->dump() << "\n";
        } else if (auto task = kb.client().get(schema::kTasks, id)) {
            std::cout << task->dump() << "\n";
        } else if (auto proj = kb.client().get(schema::kProjects, id)) {
            std::cout << proj->dump() << "\n";
        } else {
            std::cerr << "No entry, task or project with id '" << id << "'\n";
            return 1;
        }
    } else if (cmd == "add") {
        if (a.positional.size() < 2) return usage();
        Entry e;
        e.kind = a.positional[0];
        e.title = a.positional[1];
        e.body = a.get("--body");
        e.scope = a.get("--scope", schema::kGlobalScope);
        e.tags = a.all("--tag");
        e.priority = std::stoi(a.get("--priority", "0"));
        e.author = a.get("--author");
        e.sourceTask = a.get("--source-task");
        e.id = a.get("--id");
        std::cout << kb.addEntry(e) << "\n";
    } else if (cmd == "deprecate") {
        if (a.positional.empty()) return usage();
        auto e = kb.deprecateEntry(a.positional[0], a.get("--superseded-by"), a.get("--reason"));
        printEntry(e);
    } else if (cmd == "record-task") {
        TaskRecord t;
        t.project = a.get("--project");
        t.title = a.get("--title");
        t.summary = a.get("--summary");
        t.outcome = a.get("--outcome", "success");
        t.agent = a.get("--agent");
        t.repository = a.get("--repository");
        t.details = a.get("--details");
        t.filesChanged = a.all("--file");
        t.commands = a.all("--command");
        t.lessons = a.all("--lesson");
        t.relatedEntries = a.all("--related");
        t.tags = a.all("--tag");
        t.startedAt = a.get("--started-at");
        t.id = a.get("--id");
        if (t.summary.empty()) throw std::invalid_argument("--summary is required");
        std::cout << kb.recordTask(t, a.flags.count("--promote-lessons") > 0) << "\n";
    } else if (cmd == "tasks") {
        TaskQuery q;
        q.project = a.get("--project");
        q.agent = a.get("--agent");
        q.outcome = a.get("--outcome");
        q.tags = a.all("--tag");
        q.text = a.get("--text");
        q.since = a.get("--since");
        q.limit = std::stoul(a.get("--limit", "0"));
        auto res = kb.findTasks(q);
        if (res.empty()) std::cout << "(no tasks)\n";
        for (const auto& t : res) printTask(t);
    } else if (cmd == "projects") {
        for (const auto& p : kb.listProjects()) {
            std::cout << p.name << "  " << p.repository << "\n";
            if (!p.description.empty()) std::cout << "    " << p.description << "\n";
        }
    } else {
        return usage();
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
