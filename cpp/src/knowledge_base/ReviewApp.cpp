#include "knowledge_base/ReviewApp.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace quanta::kb {

namespace {

using Style = ScreenLine::Style;

constexpr unsigned char kUtf8TopBits = 0xC0;      // UTF-8: continuation bytes are 10xxxxxx
constexpr unsigned char kUtf8Continuation = 0x80;
constexpr int kFirstPrintable = 32;               // space; below are control characters
constexpr int kByteLimit = 256;                   // filter text takes single bytes (UTF-8 arrives byte by byte)
constexpr size_t kNumberBuffer = 32;
constexpr size_t kRowBuffer = 96;
constexpr int kJump = 1000000;                    // Home/End: further than any list

// Column widths of the list views.
constexpr size_t kScopeColumn = 14, kTimeColumn = 16, kProjectColumn = 16, kOutcomeColumn = 9,
                 kAgentColumn = 10, kSddProjectColumn = 18, kSddOutcomeColumn = 7, kCalibrationAgentColumn = 14;
constexpr size_t kIsoMinutes = 16;                // "YYYY-MM-DDTHH:MM"

bool isContinuation(unsigned char c) { return (c & kUtf8TopBits) == kUtf8Continuation; }

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string fmt(double v, const char* spec = "%.1f") {
    char buf[kNumberBuffer];
    std::snprintf(buf, sizeof buf, spec, v);
    return buf;
}

std::string joined(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : sep) + s;
    return out;
}

Style severityStyle(const std::string& s) {
    return s == "high" ? Style::High : s == "medium" ? Style::Medium : Style::Low;
}

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

const char* kTabNames[] = {"1 Findings", "2 Entries", "3 Tasks", "4 Health"};

const std::vector<std::string> kHelp = {
    "kb_review: review the knowledge base",
    "",
    "1-4, Tab, Shift-Tab   switch view: Findings, Entries, Tasks, Health",
    "Up/Down, j/k          move;  PgUp/PgDn, Home/End (g/G) scroll",
    "Enter                 show or hide details",
    "/                     filter the list (Enter applies, Esc clears)",
    "s                     Findings: cycle the severity filter",
    "m                     merge the entries of a duplicate_entries finding",
    "p                     promote a recurring lesson (Findings) or the selected entry (Entries)",
    "r                     mark reviewed: a stale_entries finding, or the selected entry",
    "d                     deprecate the selected entry (Entries)",
    "R                     run the review again",
    "q                     quit",
    "",
    "Changes ask for confirmation (y/n). Press any key to close this help.",
};

}  // namespace

size_t displayWidth(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) n += !isContinuation(c);
    return n;
}

std::string fitWidth(const std::string& s, size_t width) {
    std::string flat;
    for (char c : s) flat += (c == '\n' || c == '\t' || c == '\r') ? ' ' : c;
    if (displayWidth(flat) <= width) return flat + std::string(width - displayWidth(flat), ' ');
    if (width == 0) return "";
    std::string out;
    size_t cols = 0;
    for (size_t i = 0; i < flat.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(flat[i]);
        if (!isContinuation(c)) {
            if (cols == width - 1) break;
            ++cols;
        }
        out += flat[i];
    }
    return out + "\xE2\x80\xA6";  // …
}

std::vector<std::string> wrap(const std::string& s, size_t width) {
    std::vector<std::string> out;
    std::istringstream paragraphs(s);
    std::string para;
    while (std::getline(paragraphs, para)) {
        std::istringstream words(para);
        std::string word, line;
        while (words >> word) {
            while (displayWidth(word) > width) {  // a word longer than the line
                if (!line.empty()) {
                    out.push_back(line);
                    line.clear();
                }
                size_t bytes = 0, cols = 0;  // exactly `width` code points
                while (bytes < word.size() && cols < width) {
                    ++bytes;
                    while (bytes < word.size() && isContinuation(static_cast<unsigned char>(word[bytes]))) ++bytes;
                    ++cols;
                }
                out.push_back(word.substr(0, bytes));
                word = word.substr(bytes);
            }
            if (!line.empty() && displayWidth(line) + 1 + displayWidth(word) > width) {
                out.push_back(line);
                line.clear();
            }
            line += (line.empty() ? "" : " ") + word;
        }
        out.push_back(line);
    }
    return out;
}

std::string sparkline(const std::vector<double>& values) {
    static const char* bars[] = {"\xE2\x96\x81", "\xE2\x96\x82", "\xE2\x96\x83", "\xE2\x96\x84",
                                 "\xE2\x96\x85", "\xE2\x96\x86", "\xE2\x96\x87", "\xE2\x96\x88"};
    constexpr int kLevels = sizeof bars / sizeof bars[0];
    constexpr double kMaxHealth = 100.0;
    std::string out;
    for (double v : values) out += bars[std::clamp(static_cast<int>(v / kMaxHealth * kLevels), 0, kLevels - 1)];
    return out;
}

ReviewApp::ReviewApp(KnowledgeBase* kb, ReviewReport report, std::function<ReviewReport()> reload)
    : kb_(kb), report_(std::move(report)), reload_(std::move(reload)) {}

std::vector<ReviewApp::Row> ReviewApp::rows() const {
    std::vector<Row> out;
    const int t = static_cast<int>(tab_);
    const std::string q = lower(filter_[t]);
    auto keep = [&](const Row& r) {
        if (q.empty()) return true;
        if (lower(r.text).find(q) != std::string::npos) return true;
        for (const auto& d : r.details) if (lower(d).find(q) != std::string::npos) return true;
        return false;
    };
    if (tab_ == Tab::Findings) {
        for (size_t i = 0; i < report_.findings.size(); ++i) {
            const auto& f = report_.findings[i];
            if (!severity_.empty() && f.severity != severity_) continue;
            Row r;
            r.index = static_cast<int>(i);
            r.style = severityStyle(f.severity);
            r.text = "[" + upper(f.severity) + "] " + f.category + "  " + f.title;
            r.details = {"Category: " + f.category + "   Severity: " + f.severity};
            if (!f.detail.empty()) r.details.push_back(f.detail);
            if (!f.items.empty()) r.details.push_back("Items: " + joined(f.items, ", "));
            for (const auto& a : f.actions) r.details.push_back("$ " + a);
            if (!f.mergeIds.empty()) r.details.push_back("Press m to merge into " + f.keepId + ".");
            if (!f.promoteId.empty()) r.details.push_back("Press p to promote " + f.promoteId + " to a guideline.");
            if (f.category == "stale_entries") r.details.push_back("Press r to mark these entries reviewed.");
            if (keep(r)) out.push_back(r);
        }
    } else if (tab_ == Tab::Entries) {
        for (size_t i = 0; i < report_.entries.size(); ++i) {
            const auto& e = report_.entries[i];
            Row r;
            r.index = static_cast<int>(i);
            r.style = e.status == schema::kStatusActive ? Style::Normal : Style::Dim;
            char head[kRowBuffer];
            std::snprintf(head, sizeof head, "%-11s %-10s p%-2d ", e.kind.c_str(), e.status.c_str(), e.priority);
            r.text = head + fitWidth(e.scope, kScopeColumn) + " " + e.title;
            r.details = {"Id: " + e.id + "   Version: " + std::to_string(e.version),
                         "Scope: " + e.scope + "   Tags: " + (e.tags.empty() ? "-" : joined(e.tags, ", "))};
            std::string source = e.extra.getString("template").empty() ? "author " + (e.author.empty() ? "-" : e.author)
                                                                       : "template " + e.extra.getString("template");
            if (!e.sourceTask.empty()) source += ", from task " + e.sourceTask;
            r.details.push_back("Source: " + source);
            r.details.push_back("Created " + e.createdAt + "   Updated " + e.updatedAt +
                                (e.extra.getString("reviewed_at").empty() ? "" : "   Reviewed " + e.extra.getString("reviewed_at")));
            if (!e.supersededBy.empty()) r.details.push_back("Superseded by " + e.supersededBy);
            r.details.push_back("");
            r.details.push_back(e.body.empty() ? "(no body)" : e.body);
            if (keep(r)) out.push_back(r);
        }
    } else if (tab_ == Tab::Tasks) {
        for (size_t i = 0; i < report_.tasks.size(); ++i) {
            const auto& t = report_.tasks[i];
            Row r;
            r.index = static_cast<int>(i);
            r.style = t.outcome == "success" ? Style::Normal : t.outcome == "failed" ? Style::High : Style::Medium;
            r.text = fitWidth(t.completedAt.substr(0, kIsoMinutes), kTimeColumn) + " " +
                     fitWidth(t.project, kProjectColumn) + " " + fitWidth(t.outcome, kOutcomeColumn) + " " +
                     fitWidth(t.agent, kAgentColumn) + " " + t.title;
            r.details = {"Id: " + t.id + "   Agent: " + (t.agent.empty() ? "-" : t.agent), "Summary: " + t.summary};
            std::string timing;
            for (const char* k : {"size", "estimate_minutes", "actual_minutes", "elapsed_minutes", "waiting_minutes"}) {
                if (!t.extra.contains(k)) continue;
                const Json& v = t.extra[k];
                timing += std::string(timing.empty() ? "" : "   ") + k + " " +
                          (v.isNumber() ? fmt(v.asNumber(), "%g") : v.isString() ? v.asString() : std::string());
            }
            if (!timing.empty()) r.details.push_back(timing);
            if (!t.lessons.empty()) r.details.push_back("Lessons: " + joined(t.lessons, " | "));
            if (!t.filesChanged.empty()) r.details.push_back("Files: " + joined(t.filesChanged, ", "));
            if (!t.details.empty()) r.details.push_back(t.details);
            if (keep(r)) out.push_back(r);
        }
    } else {
        for (size_t i = 0; i < report_.sdd.size(); ++i) {
            const auto& s = report_.sdd[i];
            Row r;
            r.index = static_cast<int>(i);
            r.style = s.outcome == "failed" ? Style::Medium : Style::Normal;
            r.text = "SDD  " + fitWidth(s.project, kSddProjectColumn) + " " + fitWidth(s.outcome, kSddOutcomeColumn) + " health " +
                     (s.hasHealth ? fmt(s.health) : std::string("-")) + "  " + sparkline(s.history);
            std::vector<std::string> hist;
            for (double h : s.history) hist.push_back(fmt(h));
            r.details = {"Latest run " + s.recordedAt, "Health history: " + (hist.empty() ? "-" : joined(hist, " -> "))};
            for (const auto& f : s.failures) r.details.push_back("Failed: " + f);
            if (keep(r)) out.push_back(r);
        }
        for (const auto& c : report_.calibration) {
            Row r;
            r.text = "Calibration  " + fitWidth(c.agent, kCalibrationAgentColumn) + " x" + fmt(c.ratio, "%.3f") + "  (" +
                     std::to_string(c.samples) + " tasks)";
            r.details = {"Median actual/estimate over " + std::to_string(c.samples) + " tasks with both values.",
                         "Estimates for " + c.agent + " are multiplied by this ratio (estimate --agent " + c.agent + ")."};
            if (keep(r)) out.push_back(r);
        }
    }
    return out;
}

void ReviewApp::move(int delta) {
    const int t = static_cast<int>(tab_);
    const int n = static_cast<int>(rows().size());
    selected_[t] = n == 0 ? 0 : std::clamp(selected_[t] + delta, 0, n - 1);
}

void ReviewApp::ask(const std::string& question, std::function<std::string()> action) {
    if (!kb_) {
        status_ = "Read-only: no knowledge base connection.";
        return;
    }
    question_ = question + " (y/n)";
    pending_ = std::move(action);
}

void ReviewApp::refresh(const std::string& message) {
    if (reload_) report_ = reload_();
    for (int t = 0; t < kTabs; ++t) {
        const Tab saved = tab_;
        tab_ = static_cast<Tab>(t);
        move(0);  // keep selections inside the (possibly shorter) lists
        tab_ = saved;
    }
    status_ = message;
}

void ReviewApp::act(char key) {
    const auto list = rows();
    const int t = static_cast<int>(tab_);
    if (list.empty() || list[static_cast<size_t>(selected_[t])].index < 0) {
        status_ = "Nothing selected.";
        return;
    }
    const int index = list[static_cast<size_t>(selected_[t])].index;
    if (tab_ == Tab::Findings) {
        const Finding f = report_.findings[static_cast<size_t>(index)];
        if (key == 'm' && !f.mergeIds.empty()) {
            ask("Merge " + joined(f.mergeIds, ", ") + " into " + f.keepId + "?", [this, f] {
                mergeEntries(*kb_, f.keepId, f.mergeIds);
                return "Merged " + std::to_string(f.mergeIds.size()) + " entries into " + f.keepId + ".";
            });
        } else if (key == 'p' && !f.promoteId.empty()) {
            ask("Promote " + f.promoteId + " to a guideline?", [this, f] {
                promoteEntry(*kb_, f.promoteId, "guideline");
                return "Promoted " + f.promoteId + " to a guideline.";
            });
        } else if (key == 'r' && f.category == "stale_entries") {
            ask("Mark " + std::to_string(f.items.size()) + " entries reviewed?", [this, f] {
                markReviewed(*kb_, f.items);
                return "Marked " + std::to_string(f.items.size()) + " entries reviewed.";
            });
        } else {
            status_ = std::string("'") + key + "' does not apply to a " + f.category + " finding.";
        }
    } else if (tab_ == Tab::Entries) {
        const Entry e = report_.entries[static_cast<size_t>(index)];
        if (key == 'p' && e.status == schema::kStatusActive) {
            ask("Promote " + e.id + " (" + e.kind + ") to a guideline?", [this, e] {
                promoteEntry(*kb_, e.id, "guideline");
                return "Promoted " + e.id + " to a guideline.";
            });
        } else if (key == 'r') {
            ask("Mark " + e.id + " reviewed?", [this, e] {
                markReviewed(*kb_, {e.id});
                return "Marked " + e.id + " reviewed.";
            });
        } else if (key == 'd' && e.status == schema::kStatusActive) {
            ask("Deprecate " + e.id + " '" + e.title + "'?", [this, e] {
                kb_->deprecateEntry(e.id, "", "deprecated in kb_review");
                return "Deprecated " + e.id + ".";
            });
        } else {
            status_ = std::string("'") + key + "' does not apply to this entry.";
        }
    } else {
        status_ = std::string("'") + key + "' works on Findings and Entries.";
    }
}

bool ReviewApp::handleKey(int key) {
    const int t = static_cast<int>(tab_);
    if (!question_.empty()) {
        if (key == 'y' || key == 'Y') {
            try {
                std::string message = pending_();
                refresh(message);
            } catch (const std::exception& e) {
                status_ = std::string("Failed: ") + e.what();
            }
        } else {
            status_ = "Cancelled.";
        }
        question_.clear();
        pending_ = nullptr;
        return true;
    }
    if (help_) {
        help_ = false;
        return true;
    }
    if (searching_) {
        if (key == keys::kEnter) searching_ = false;
        else if (key == keys::kEscape) { searching_ = false; filter_[t].clear(); }
        else if (key == keys::kBackspace) {
            // remove one code point: continuation bytes, then the lead byte
            while (!filter_[t].empty() && isContinuation(static_cast<unsigned char>(filter_[t].back()))) filter_[t].pop_back();
            if (!filter_[t].empty()) filter_[t].pop_back();
        }
        else if (key >= kFirstPrintable && key < kByteLimit) filter_[t] += static_cast<char>(key);
        selected_[t] = 0;
        top_[t] = 0;
        return true;
    }
    status_.clear();
    switch (key) {
        case 'q': return false;
        case '1': case '2': case '3': case '4': tab_ = static_cast<Tab>(key - '1'); break;
        case keys::kTab: tab_ = static_cast<Tab>((t + 1) % kTabs); break;
        case keys::kBackTab: tab_ = static_cast<Tab>((t + kTabs - 1) % kTabs); break;
        case keys::kUp: case 'k': move(-1); break;
        case keys::kDown: case 'j': move(1); break;
        case keys::kPageUp: move(-std::max(1, listHeight_ - 1)); break;
        case keys::kPageDown: move(std::max(1, listHeight_ - 1)); break;
        case keys::kHome: case 'g': move(-kJump); break;
        case keys::kEnd: case 'G': move(kJump); break;
        case keys::kEnter: details_ = !details_; break;
        case keys::kEscape: details_ = false; filter_[t].clear(); break;
        case '/': searching_ = true; break;
        case '?': case 'h': help_ = true; break;
        case 's':
            if (tab_ == Tab::Findings) {
                severity_ = severity_.empty() ? "high" : severity_ == "high" ? "medium" : severity_ == "medium" ? "low" : "";
                selected_[t] = 0;
                status_ = "Severity: " + (severity_.empty() ? std::string("all") : severity_);
            }
            break;
        case 'm': case 'p': case 'r': case 'd': act(static_cast<char>(key)); break;
        case 'R': refresh("Review updated."); break;
        default: break;
    }
    return true;
}

std::vector<ScreenLine> ReviewApp::render(int width, int height) const {
    const size_t w = static_cast<size_t>(std::max(width, 20));
    const int h = std::max(height, 8);
    std::vector<ScreenLine> out;
    size_t high = 0;
    for (const auto& f : report_.findings) high += f.severity == "high";
    out.push_back({fitWidth(" kb_review  " + (report_.project.empty() ? std::string("all projects") : report_.project) +
                                "  |  " + std::to_string(report_.findings.size()) + " findings (" + std::to_string(high) +
                                " high)  |  " + std::to_string(report_.activeEntries()) + " active entries, " +
                                std::to_string(report_.tasks.size()) + " tasks  |  " + report_.generatedAt, w),
                   Style::Title});
    std::string tabs;
    for (int i = 0; i < kTabs; ++i) {
        tabs += i == static_cast<int>(tab_) ? std::string(" [") + kTabNames[i] + "] " : std::string("  ") + kTabNames[i] + "  ";
    }
    const int t = static_cast<int>(tab_);
    if (!filter_[t].empty() || searching_) tabs += "   filter: " + filter_[t] + (searching_ ? "_" : "");
    if (tab_ == Tab::Findings && !severity_.empty()) tabs += "   severity: " + severity_;
    out.push_back({fitWidth(tabs, w), Style::Tab});

    if (help_) {
        for (const auto& l : kHelp) out.push_back({fitWidth(" " + l, w), Style::Normal});
        while (static_cast<int>(out.size()) < h) out.push_back({std::string(w, ' '), Style::Normal});
        out.resize(static_cast<size_t>(h));
        return out;
    }

    const auto list = rows();
    const int footer = 2;
    const int bodyHeight = h - static_cast<int>(out.size()) - footer;
    const int detailHeight = details_ && !list.empty() ? bodyHeight / 2 : 0;
    listHeight_ = std::max(1, bodyHeight - detailHeight);
    int& top = top_[t];  // scrolling follows the selection while drawing
    const int sel = selected_[t];
    if (sel < top) top = sel;
    if (sel >= top + listHeight_) top = sel - listHeight_ + 1;
    if (list.empty()) {
        out.push_back({fitWidth(tab_ == Tab::Findings && report_.findings.empty() ? "  Nothing needs attention."
                                                                                   : "  (nothing to show)", w),
                       Style::Dim});
    }
    for (int i = top; i < static_cast<int>(list.size()) && i < top + listHeight_; ++i) {
        const auto& r = list[static_cast<size_t>(i)];
        out.push_back({fitWidth((i == sel ? "> " : "  ") + r.text, w), i == sel ? Style::Selected : r.style});
    }
    while (static_cast<int>(out.size()) < 2 + listHeight_) out.push_back({std::string(w, ' '), Style::Normal});
    if (detailHeight > 0) {
        out.push_back({fitWidth(std::string(w, '-'), w), Style::Dim});
        std::vector<std::string> lines;
        for (const auto& d : list[static_cast<size_t>(sel)].details) {
            for (const auto& l : wrap(d, w - 2)) lines.push_back(l);
        }
        for (int i = 0; i < detailHeight - 1; ++i) {
            out.push_back({fitWidth(i < static_cast<int>(lines.size()) ? " " + lines[static_cast<size_t>(i)] : "", w),
                           Style::Normal});
        }
    }
    while (static_cast<int>(out.size()) < h - footer) out.push_back({std::string(w, ' '), Style::Normal});
    const std::string position = list.empty() ? "0/0" : std::to_string(sel + 1) + "/" + std::to_string(list.size());
    out.push_back({fitWidth(" " + (!question_.empty() ? question_ : status_), w),
                   question_.empty() ? Style::Status : Style::Medium});
    out.push_back({fitWidth(" " + position + "  Enter details  / filter  m merge  p promote  r reviewed  d deprecate"
                                "  s severity  R refresh  ? help  q quit", w), Style::Dim});
    return out;
}

}  // namespace quanta::kb
