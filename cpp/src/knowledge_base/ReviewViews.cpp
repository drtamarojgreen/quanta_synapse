#include "knowledge_base/ReviewApp.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace quanta::kb {

namespace {

using Style = ScreenLine::Style;

constexpr unsigned char kUtf8TopBits = 0xC0;
constexpr unsigned char kUtf8Continuation = 0x80;
constexpr size_t kNumberBuffer = 32;
constexpr size_t kRowBuffer = 96;
constexpr size_t kScopeColumn = 14, kTimeColumn = 16, kProjectColumn = 16, kOutcomeColumn = 9,
                 kAgentColumn = 10, kSddProjectColumn = 18, kSddOutcomeColumn = 7, kCalibrationAgentColumn = 14;
constexpr size_t kIsoMinutes = 16;
constexpr int kMinWidth = 20;
constexpr int kMinHeight = 8;
constexpr int kHeaderLines = 2;
constexpr int kFooterLines = 2;
constexpr int kPercentScale = 100;
constexpr int kMenuTarget = -2;
constexpr size_t kMenuSectionCol = 14;
constexpr size_t kSettingsLabelCol = 20;
constexpr size_t kMacroNameCol = 16;
constexpr size_t kScoreNameCol = 30;

bool isContinuation(unsigned char c) { return (c & kUtf8TopBits) == kUtf8Continuation; }

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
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

const char* kTabNames[] = {"1 Findings", "2 Entries", "3 Tasks", "4 Health"};

const std::vector<std::string> kHelpLines = {
    "kb_review: full-screen TUI for reviewing, editing and customizing the knowledge base",
    "",
    "Navigation & Views:",
    "  1-4, Tab, Shift-Tab   switch view (Findings, Entries, Tasks, Health)",
    "  Up/Down, j/k          move;  PgUp/PgDn, g/G scroll;  {/} scroll details",
    "  Enter                 show or hide details;  [/] resize details split",
    "  /                     filter list (Enter applies, Esc clears);  s severity filter",
    "  M, F10, Right-Click   open Main Menu (or click [Menu] / any tab / any row)",
    "",
    "Editing & Triage:",
    "  a / t                 New Entry (a) or Record New Task (t)",
    "  e / l                 Edit selected Entry (e) or Add Lesson to Task (l)",
    "  m / p / r / d         merge duplicates, promote, mark reviewed, deprecate",
    "  R                     refresh review from the knowledge base",
    "",
    "Macros & Customization:",
    "  Q, F3                 start or stop macro recording;  @, F4 play macro (name*count)",
    "  x                     open Macro Manager (play, record, delete, save)",
    "  c, F2                 Customize Settings & Theme (theme, split, mouse, stale days)",
    "  L / W / S             Load config, Save config, Save config as...",
    "  q                     quit",
    "",
    "Changes ask for confirmation (y/n) unless disabled in Settings. Press any key to close.",
};

bool matchesFilter(const std::string& query, const std::string& text, const std::vector<std::string>& details) {
    if (query.empty()) return true;
    if (lower(text).find(query) != std::string::npos) return true;
    for (const auto& d : details) {
        if (lower(d).find(query) != std::string::npos) return true;
    }
    return false;
}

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
    return out + "\xE2\x80\xA6";
}

std::vector<std::string> wrap(const std::string& s, size_t width) {
    std::vector<std::string> out;
    std::istringstream paragraphs(s);
    std::string para;
    while (std::getline(paragraphs, para)) {
        std::istringstream words(para);
        std::string word, line;
        while (words >> word) {
            while (displayWidth(word) > width) {
                if (!line.empty()) {
                    out.push_back(line);
                    line.clear();
                }
                size_t bytes = 0, cols = 0;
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

std::vector<ReviewApp::Row> ReviewApp::findingRows() const {
    std::vector<Row> out;
    const std::string q = lower(filter_[static_cast<int>(Tab::Findings)]);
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
        if (f.category == "unlearned_failures") r.details.push_back("Press l to add a lesson to the failed task.");
        if (matchesFilter(q, r.text, r.details)) out.push_back(r);
    }
    return out;
}

std::vector<ReviewApp::Row> ReviewApp::entryRows() const {
    std::vector<Row> out;
    const std::string q = lower(filter_[static_cast<int>(Tab::Entries)]);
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
        std::string source = e.extra.getString("template").empty()
                                 ? "author " + (e.author.empty() ? "-" : e.author)
                                 : "template " + e.extra.getString("template");
        if (!e.sourceTask.empty()) source += ", from task " + e.sourceTask;
        r.details.push_back("Source: " + source);
        const std::string reviewed = e.extra.getString("reviewed_at");
        r.details.push_back("Created " + e.createdAt + "   Updated " + e.updatedAt +
                            (reviewed.empty() ? "" : "   Reviewed " + reviewed));
        if (!e.supersededBy.empty()) r.details.push_back("Superseded by " + e.supersededBy);
        r.details.push_back("Press e to edit, a to add new, p to promote, r to mark reviewed, d to deprecate.");
        r.details.push_back("");
        r.details.push_back(e.body.empty() ? "(no body)" : e.body);
        if (matchesFilter(q, r.text, r.details)) out.push_back(r);
    }
    return out;
}

std::vector<ReviewApp::Row> ReviewApp::taskRows() const {
    std::vector<Row> out;
    const std::string q = lower(filter_[static_cast<int>(Tab::Tasks)]);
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
        r.details.push_back("Press l to add a lesson, t to record a new task.");
        if (matchesFilter(q, r.text, r.details)) out.push_back(r);
    }
    return out;
}

std::vector<ReviewApp::Row> ReviewApp::healthRows() const {
    std::vector<Row> out;
    const std::string q = lower(filter_[static_cast<int>(Tab::Health)]);
    for (size_t i = 0; i < report_.sdd.size(); ++i) {
        const auto& s = report_.sdd[i];
        Row r;
        r.index = static_cast<int>(i);
        r.style = s.outcome == "failed" ? Style::Medium : Style::Normal;
        r.text = "SDD  " + fitWidth(s.project, kSddProjectColumn) + " " + fitWidth(s.outcome, kSddOutcomeColumn) +
                 " health " + (s.hasHealth ? fmt(s.health) : std::string("-")) + "  " + sparkline(s.history);
        std::vector<std::string> hist;
        for (double h : s.history) hist.push_back(fmt(h));
        r.details = {"Latest run " + s.recordedAt, "Health history: " + (hist.empty() ? "-" : joined(hist, " -> "))};
        if (!s.scores.empty()) {
            r.details.push_back("Card scores:");
            for (const auto& [name, score] : s.scores) {
                r.details.push_back("  " + fitWidth(name, kScoreNameCol) + " " + fmt(score));
            }
        }
        for (const auto& f : s.failures) r.details.push_back("Failed: " + f);
        if (matchesFilter(q, r.text, r.details)) out.push_back(r);
    }
    for (const auto& c : report_.calibration) {
        Row r;
        r.text = "Calibration  " + fitWidth(c.agent, kCalibrationAgentColumn) + " x" + fmt(c.ratio, "%.3f") + "  (" +
                 std::to_string(c.samples) + " tasks)";
        r.details = {"Median actual/estimate over " + std::to_string(c.samples) + " tasks with both values.",
                     "Estimates for " + c.agent + " are multiplied by this ratio (estimate --agent " + c.agent + ")."};
        if (matchesFilter(q, r.text, r.details)) out.push_back(r);
    }
    return out;
}

std::vector<ReviewApp::Row> ReviewApp::rows() const {
    if (tab_ == Tab::Findings) return findingRows();
    if (tab_ == Tab::Entries) return entryRows();
    if (tab_ == Tab::Tasks) return taskRows();
    return healthRows();
}

std::string ReviewApp::buildTabLine(std::vector<TabHit>* hits) const {
    std::string line;
    auto pushChunk = [&](const std::string& chunk, int target) {
        const int start = static_cast<int>(displayWidth(line));
        line += chunk;
        if (hits && target != -1) hits->push_back({start, static_cast<int>(displayWidth(line)), target});
    };
    pushChunk(overlay_ == Overlay::MainMenu ? " [*Menu*] " : "  [Menu]  ", kMenuTarget);
    for (int i = 0; i < kTabs; ++i) {
        const std::string name = kTabNames[i];
        const std::string label = i == static_cast<int>(tab_) ? " [" + name + "] " : "  " + name + "  ";
        pushChunk(label, i);
    }
    const int t = static_cast<int>(tab_);
    if (!filter_[t].empty() || promptKind_ == PromptKind::Filter) {
        line += "   filter: " + filter_[t] + (promptKind_ == PromptKind::Filter ? "_" : "");
    }
    if (tab_ == Tab::Findings && !severity_.empty()) line += "   severity: " + severity_;
    if (recordingMacro_) line += "   [REC " + recordingName_ + ":" + std::to_string(recordingBuffer_.size()) + "]";
    return line;
}

std::vector<ScreenLine> ReviewApp::renderMenu(size_t width, int height) const {
    std::vector<ScreenLine> out;
    out.push_back({fitWidth(" Main Menu  (Up/Down + Enter, shortcut, or click; Esc closes)", width), Style::Accent});
    out.push_back({fitWidth(" " + std::string(width > 2 ? width - 2 : 0, '-'), width), Style::Dim});
    const auto& items = menuItems();
    for (size_t i = 0; i < items.size() && static_cast<int>(out.size()) < height; ++i) {
        const bool sel = static_cast<int>(i) == menuSelected_;
        const std::string line = (sel ? "> " : "  ") + fitWidth(items[i].section, kMenuSectionCol) + " [" +
                                 items[i].shortcut + "]  " + items[i].label;
        out.push_back({fitWidth(line, width), sel ? Style::Selected : Style::Normal});
    }
    while (static_cast<int>(out.size()) < height) out.push_back({std::string(width, ' '), Style::Normal});
    return out;
}

std::vector<ScreenLine> ReviewApp::renderSettings(size_t width, int height) const {
    std::vector<ScreenLine> out;
    out.push_back({fitWidth(" Customize Settings & Theme  (Left/Right/Enter/Click to change; Esc closes)", width),
                   Style::Accent});
    out.push_back({fitWidth(" Config file: " + configPath_, width), Style::Dim});
    const std::vector<std::pair<std::string, std::string>> rows = {
        {"Theme", "< " + config_.theme + " >"},
        {"Default tab", "< " + std::string(kTabNames[std::clamp(config_.defaultTab, 0, kTabs - 1)]) + " >"},
        {"Stale days", "< " + std::to_string(config_.staleDays) + " days >"},
        {"Details split", "< " + std::to_string(config_.detailSplitPercent) + "% >"},
        {"Auto-open details", config_.showDetails ? "[on]" : "[off]"},
        {"Show line numbers", config_.showLineNumbers ? "[on]" : "[off]"},
        {"Mouse support", config_.mouseEnabled ? "[on]" : "[off]"},
        {"Confirm actions", config_.confirmActions ? "[on]" : "[off]"},
        {"Action", "[ Save Configuration ]"},
        {"Action", "[ Load Configuration ]"},
        {"Action", "[ Reset to Defaults ]"},
    };
    for (size_t i = 0; i < rows.size() && static_cast<int>(out.size()) < height; ++i) {
        const bool sel = static_cast<int>(i) == settingsSelected_;
        const std::string line = (sel ? "> " : "  ") + fitWidth(rows[i].first, kSettingsLabelCol) + " " + rows[i].second;
        out.push_back({fitWidth(line, width), sel ? Style::Selected : Style::Normal});
    }
    while (static_cast<int>(out.size()) < height) out.push_back({std::string(width, ' '), Style::Normal});
    return out;
}

std::vector<ScreenLine> ReviewApp::renderMacroManager(size_t width, int height) const {
    std::vector<ScreenLine> out;
    out.push_back({fitWidth(" Macro Manager  (Enter/p: play, n: record new, d: delete, w: save config, Esc: close)",
                            width),
                   Style::Accent});
    out.push_back({fitWidth(" " + std::string(width > 2 ? width - 2 : 0, '-'), width), Style::Dim});
    const auto names = sortedMacroNames();
    if (names.empty()) {
        out.push_back({fitWidth("  (no macros saved; press n here or Q/F3 in main view to record one)", width),
                       Style::Dim});
    }
    for (size_t i = 0; i < names.size() && static_cast<int>(out.size()) < height; ++i) {
        const bool sel = static_cast<int>(i) == macroSelected_;
        const auto& seq = config_.macros.at(names[i]);
        const std::string line = (sel ? "> " : "  ") + fitWidth(names[i], kMacroNameCol) + " (" +
                                 std::to_string(seq.size()) + " keys)  " + formatMacroPreview(seq);
        out.push_back({fitWidth(line, width), sel ? Style::Selected : Style::Normal});
    }
    while (static_cast<int>(out.size()) < height) out.push_back({std::string(width, ' '), Style::Normal});
    return out;
}

std::vector<ScreenLine> ReviewApp::renderHelp(size_t width, int height) const {
    std::vector<ScreenLine> out;
    for (const auto& l : kHelpLines) out.push_back({fitWidth(" " + l, width), Style::Normal});
    while (static_cast<int>(out.size()) < height) out.push_back({std::string(width, ' '), Style::Normal});
    if (static_cast<int>(out.size()) > height) out.resize(static_cast<size_t>(height));
    return out;
}

std::vector<ScreenLine> ReviewApp::renderListBody(size_t width, int bodyHeight) const {
    std::vector<ScreenLine> out;
    const auto list = rows();
    const int detailHeight =
        details_ && !list.empty() ? std::max(2, bodyHeight * config_.detailSplitPercent / kPercentScale) : 0;
    listHeight_ = std::max(1, bodyHeight - detailHeight);
    const int t = static_cast<int>(tab_);
    int& top = top_[t];
    const int sel = selected_[t];
    if (sel < top) top = sel;
    if (sel >= top + listHeight_) top = sel - listHeight_ + 1;
    if (list.empty()) {
        const std::string emptyMsg =
            tab_ == Tab::Findings && report_.findings.empty() ? "  Nothing needs attention." : "  (nothing to show)";
        out.push_back({fitWidth(emptyMsg, width), Style::Dim});
    }
    for (int i = top; i < static_cast<int>(list.size()) && i < top + listHeight_; ++i) {
        const auto& r = list[static_cast<size_t>(i)];
        const std::string num = config_.showLineNumbers ? std::to_string(i + 1) + ". " : "";
        out.push_back({fitWidth((i == sel ? "> " : "  ") + num + r.text, width), i == sel ? Style::Selected : r.style});
    }
    while (static_cast<int>(out.size()) < listHeight_) out.push_back({std::string(width, ' '), Style::Normal});
    if (detailHeight > 0) {
        out.push_back({fitWidth(std::string(width, '-'), width), Style::Dim});
        std::vector<std::string> lines;
        for (const auto& d : list[static_cast<size_t>(sel)].details) {
            for (const auto& l : wrap(d, width - 2)) lines.push_back(l);
        }
        const int maxOffset = std::max(0, static_cast<int>(lines.size()) - (detailHeight - 1));
        detailTop_ = std::min(detailTop_, maxOffset);
        for (int i = 0; i < detailHeight - 1; ++i) {
            const int idx = detailTop_ + i;
            const std::string text = idx < static_cast<int>(lines.size()) ? " " + lines[static_cast<size_t>(idx)] : "";
            out.push_back({fitWidth(text, width), Style::Normal});
        }
    }
    while (static_cast<int>(out.size()) < bodyHeight) out.push_back({std::string(width, ' '), Style::Normal});
    return out;
}

void ReviewApp::appendStatusFooter(std::vector<ScreenLine>& out, size_t width) const {
    const auto list = rows();
    const int t = static_cast<int>(tab_);
    const std::string position =
        list.empty() ? "0/0" : std::to_string(selected_[t] + 1) + "/" + std::to_string(list.size());
    std::string statusLine = status_;
    Style statusStyle = Style::Status;
    if (!question_.empty()) {
        statusLine = question_;
        statusStyle = Style::Medium;
    } else if (promptKind_ != PromptKind::None && promptKind_ != PromptKind::Filter) {
        statusLine = promptLabel_ + ": " + promptInput_ + "_  (Enter confirm, Esc cancel)";
        statusStyle = Style::Accent;
    }
    out.push_back({fitWidth(" " + statusLine, width), statusStyle});
    out.push_back({fitWidth(" " + position + "  M menu  a/e edit  Q/@ macro  c settings  L/W config  Enter details"
                                "  / filter  ? help  q quit",
                            width),
                   Style::Dim});
}

std::vector<ScreenLine> ReviewApp::render(int width, int height) const {
    const size_t w = static_cast<size_t>(std::max(width, kMinWidth));
    const int h = std::max(height, kMinHeight);
    std::vector<ScreenLine> out;
    size_t high = 0;
    for (const auto& f : report_.findings) high += f.severity == "high";
    const std::string proj = report_.project.empty() ? std::string("all projects") : report_.project;
    out.push_back({fitWidth(" kb_review  " + proj + "  |  " + std::to_string(report_.findings.size()) + " findings (" +
                                std::to_string(high) + " high)  |  " + std::to_string(report_.activeEntries()) +
                                " active entries, " + std::to_string(report_.tasks.size()) + " tasks  |  " +
                                report_.generatedAt,
                            w),
                   Style::Title});
    out.push_back({fitWidth(buildTabLine(), w), Style::Tab});

    const int bodyHeight = h - kHeaderLines - kFooterLines;
    if (overlay_ == Overlay::Help) {
        auto body = renderHelp(w, h - kHeaderLines);
        out.insert(out.end(), body.begin(), body.end());
        return out;
    }
    std::vector<ScreenLine> body;
    if (overlay_ == Overlay::MainMenu) body = renderMenu(w, bodyHeight);
    else if (overlay_ == Overlay::Settings) body = renderSettings(w, bodyHeight);
    else if (overlay_ == Overlay::MacroManager) body = renderMacroManager(w, bodyHeight);
    else if (overlay_ == Overlay::Editor) body = editor_.render(w, bodyHeight);
    else body = renderListBody(w, bodyHeight);
    out.insert(out.end(), body.begin(), body.end());
    appendStatusFooter(out, w);
    return out;
}

}  // namespace quanta::kb
