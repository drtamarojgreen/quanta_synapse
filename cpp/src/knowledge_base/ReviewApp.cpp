#include "knowledge_base/ReviewApp.h"

#include <algorithm>
#include <stdexcept>

namespace quanta::kb {

namespace {

constexpr unsigned char kUtf8TopBits = 0xC0;
constexpr unsigned char kUtf8Continuation = 0x80;
constexpr int kFirstPrintable = 32;
constexpr int kByteLimit = 256;
constexpr int kJump = 1000000;
constexpr int kMaxMacroSteps = 2000;
constexpr int kSplitStep = 5;

bool isCont(unsigned char c) { return (c & kUtf8TopBits) == kUtf8Continuation; }

std::string joined(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : sep) + s;
    return out;
}

std::string trimCopy(const std::string& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

}  // namespace

ReviewApp::ReviewApp(KnowledgeBase* kb, ReviewReport report, std::function<ReviewReport()> reload,
                     ReviewConfig config, std::string configPath)
    : kb_(kb),
      report_(std::move(report)),
      reload_(std::move(reload)),
      config_(std::move(config)),
      configPath_(configPath.empty() ? defaultConfigPath() : std::move(configPath)) {
    applyConfig(config_);
}

void ReviewApp::applyConfig(const ReviewConfig& cfg) {
    config_ = cfg;
    if (!isValidTheme(config_.theme)) config_.theme = "default";
    config_.defaultTab = std::clamp(config_.defaultTab, 0, kTabs - 1);
    config_.detailSplitPercent = std::clamp(config_.detailSplitPercent, kMinSplitPercent, kMaxSplitPercent);
    config_.staleDays = std::clamp(config_.staleDays, kMinStaleDays, kMaxStaleDays);
    tab_ = static_cast<Tab>(config_.defaultTab);
    details_ = config_.showDetails;
}

bool ReviewApp::loadConfig(const std::string& path) {
    try {
        ReviewConfig loaded = loadReviewConfig(path);
        configPath_ = path;
        const bool staleChanged = loaded.staleDays != config_.staleDays;
        applyConfig(loaded);
        if (staleChanged && reload_) {
            refresh("Loaded configuration from " + path + ".");
        } else {
            status_ = "Loaded configuration from " + path + ".";
        }
        return true;
    } catch (const std::exception& e) {
        status_ = std::string("Load failed: ") + e.what();
        return false;
    }
}

bool ReviewApp::saveConfig(const std::string& path) {
    try {
        saveReviewConfig(path, config_);
        configPath_ = path;
        status_ = "Saved configuration to " + path + ".";
        return true;
    } catch (const std::exception& e) {
        status_ = std::string("Save failed: ") + e.what();
        return false;
    }
}

void ReviewApp::startMacroRecording(const std::string& name) {
    const std::string clean = trimCopy(name).empty() ? "default" : trimCopy(name);
    recordingMacro_ = true;
    recordingName_ = clean;
    recordingBuffer_.clear();
    status_ = "Recording macro '" + clean + "' (press Q or F3 to stop).";
}

void ReviewApp::stopMacroRecording() {
    if (!recordingMacro_) return;
    recordingMacro_ = false;
    if (recordingBuffer_.empty()) {
        status_ = "Macro '" + recordingName_ + "' was empty; not saved.";
    } else {
        config_.macros[recordingName_] = recordingBuffer_;
        lastMacroName_ = recordingName_;
        status_ = "Saved macro '" + recordingName_ + "' (" + std::to_string(recordingBuffer_.size()) + " keys).";
    }
    recordingBuffer_.clear();
    recordingName_.clear();
}

bool ReviewApp::playMacro(const std::string& name, int repeat) {
    if (playingMacro_) {
        status_ = "Macro recursion is blocked.";
        return true;
    }
    auto it = config_.macros.find(name);
    if (it == config_.macros.end() || it->second.empty()) {
        status_ = "Macro '" + name + "' not found.";
        return true;
    }
    const std::vector<int> sequence = it->second;
    const int times = std::max(1, repeat);
    playingMacro_ = true;
    lastMacroName_ = name;
    int steps = 0;
    bool keepRunning = true;
    for (int r = 0; r < times && keepRunning && steps < kMaxMacroSteps; ++r) {
        for (int k : sequence) {
            if (++steps > kMaxMacroSteps) break;
            if (!handleKey(k)) {
                keepRunning = false;
                break;
            }
        }
    }
    playingMacro_ = false;
    if (keepRunning) {
        status_ = "Played macro '" + name + "'" + (times > 1 ? " x" + std::to_string(times) : "") + ".";
    }
    return keepRunning;
}

bool ReviewApp::deleteMacro(const std::string& name) {
    if (config_.macros.erase(name) == 0) {
        status_ = "Macro '" + name + "' not found.";
        return false;
    }
    if (lastMacroName_ == name) lastMacroName_.clear();
    status_ = "Deleted macro '" + name + "'.";
    return true;
}

std::vector<std::string> ReviewApp::sortedMacroNames() const {
    std::vector<std::string> names;
    for (const auto& [k, _] : config_.macros) names.push_back(k);
    return names;
}

void ReviewApp::move(int delta) {
    const int t = static_cast<int>(tab_);
    const int n = static_cast<int>(rows().size());
    const int prev = selected_[t];
    selected_[t] = n == 0 ? 0 : std::clamp(selected_[t] + delta, 0, n - 1);
    if (selected_[t] != prev) detailTop_ = 0;
}

void ReviewApp::scrollDetails(int delta) { detailTop_ = std::max(0, detailTop_ + delta); }

void ReviewApp::ask(const std::string& question, std::function<std::string()> action) {
    if (!kb_) {
        status_ = "Read-only: no knowledge base connection.";
        return;
    }
    if (!config_.confirmActions) {
        try {
            refresh(action());
        } catch (const std::exception& e) {
            status_ = std::string("Failed: ") + e.what();
        }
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
        move(0);
        tab_ = saved;
    }
    status_ = message;
}

void ReviewApp::openEditorAction(char key) {
    if (!kb_) {
        status_ = "Read-only: no knowledge base connection.";
        return;
    }
    const auto list = rows();
    const int t = static_cast<int>(tab_);
    const bool hasSel = !list.empty() && list[static_cast<size_t>(selected_[t])].index >= 0;
    const int idx = hasSel ? list[static_cast<size_t>(selected_[t])].index : -1;

    if (key == 'a') {
        if (tab_ == Tab::Tasks) editor_.openNewTask(report_.project);
        else editor_.openNewEntry(report_.project.empty() ? schema::kGlobalScope : report_.project);
        overlay_ = Overlay::Editor;
        return;
    }
    if (key == 't') {
        editor_.openNewTask(report_.project);
        overlay_ = Overlay::Editor;
        return;
    }
    if (key == 'e' && tab_ == Tab::Entries && hasSel) {
        editor_.openEditEntry(report_.entries[static_cast<size_t>(idx)]);
        overlay_ = Overlay::Editor;
        return;
    }
    if ((key == 'e' || key == 'l') && tab_ == Tab::Tasks && hasSel) {
        const auto& task = report_.tasks[static_cast<size_t>(idx)];
        editor_.openAddLesson(task.id, task.title);
        overlay_ = Overlay::Editor;
        return;
    }
    if ((key == 'e' || key == 'l') && tab_ == Tab::Findings && hasSel) {
        const auto& f = report_.findings[static_cast<size_t>(idx)];
        if (f.category == "unlearned_failures" && !f.items.empty()) {
            editor_.openAddLesson(f.items[0], f.title);
            overlay_ = Overlay::Editor;
            return;
        }
    }
    status_ = std::string("'") + key + "' needs an editable entry or task selected.";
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

void ReviewApp::startPrompt(PromptKind kind, const std::string& label, const std::string& initial) {
    promptKind_ = kind;
    promptLabel_ = label;
    promptInput_ = initial;
}

bool ReviewApp::submitPrompt() {
    const PromptKind kind = promptKind_;
    const std::string input = trimCopy(promptInput_);
    promptKind_ = PromptKind::None;
    promptLabel_.clear();
    promptInput_.clear();
    if (kind == PromptKind::Filter) return true;
    if (kind == PromptKind::MacroRecordName) {
        startMacroRecording(input.empty() ? "default" : input);
        return true;
    }
    if (kind == PromptKind::MacroPlaySpec) {
        if (input.empty()) {
            status_ = "No macro specified.";
            return true;
        }
        std::string name = input;
        int repeat = 1;
        const size_t star = input.find('*');
        if (star != std::string::npos) {
            name = trimCopy(input.substr(0, star));
            try {
                repeat = std::stoi(trimCopy(input.substr(star + 1)));
            } catch (const std::exception&) {
                status_ = "Invalid macro repeat count.";
                return true;
            }
        }
        return playMacro(name, repeat);
    }
    if (kind == PromptKind::ConfigLoadPath) {
        if (!input.empty()) loadConfig(input);
        return true;
    }
    if (kind == PromptKind::ConfigSavePath) {
        if (!input.empty()) saveConfig(input);
        return true;
    }
    return true;
}

bool ReviewApp::handlePromptKey(int key) {
    const int t = static_cast<int>(tab_);
    if (key == keys::kEnter) return submitPrompt();
    if (key == keys::kEscape) {
        if (promptKind_ == PromptKind::Filter) filter_[t].clear();
        promptKind_ = PromptKind::None;
        promptLabel_.clear();
        promptInput_.clear();
        selected_[t] = 0;
        top_[t] = 0;
        return true;
    }
    std::string& target = promptKind_ == PromptKind::Filter ? filter_[t] : promptInput_;
    if (key == keys::kBackspace) {
        while (!target.empty() && isCont(static_cast<unsigned char>(target.back()))) target.pop_back();
        if (!target.empty()) target.pop_back();
    } else if (key >= kFirstPrintable && key < kByteLimit) {
        target += static_cast<char>(key);
    }
    if (promptKind_ == PromptKind::Filter) {
        selected_[t] = 0;
        top_[t] = 0;
    }
    return true;
}

bool ReviewApp::handleNavKey(int key) {
    const int t = static_cast<int>(tab_);
    if (key >= '1' && key <= '4') {
        tab_ = static_cast<Tab>(key - '1');
        detailTop_ = 0;
        return true;
    }
    if (key == keys::kTab || key == keys::kBackTab) {
        const int step = key == keys::kTab ? 1 : kTabs - 1;
        tab_ = static_cast<Tab>((t + step) % kTabs);
        detailTop_ = 0;
        return true;
    }
    if (key == keys::kUp || key == 'k') {
        move(-1);
        return true;
    }
    if (key == keys::kDown || key == 'j') {
        move(1);
        return true;
    }
    if (key == keys::kPageUp || key == keys::kPageDown) {
        const int page = std::max(1, listHeight_ - 1);
        move(key == keys::kPageUp ? -page : page);
        return true;
    }
    if (key == keys::kHome || key == 'g') {
        move(-kJump);
        return true;
    }
    if (key == keys::kEnd || key == 'G') {
        move(kJump);
        return true;
    }
    if (key == '{' || key == '}') {
        scrollDetails(key == '{' ? -1 : 1);
        return true;
    }
    return false;
}

bool ReviewApp::handleNormalKey(int key) {
    const int t = static_cast<int>(tab_);
    status_.clear();
    if (key == 'q') return false;
    if (handleNavKey(key)) return true;
    if (key == keys::kEnter) {
        details_ = !details_;
        detailTop_ = 0;
    } else if (key == keys::kEscape) {
        details_ = false;
        filter_[t].clear();
    } else if (key == '/') {
        startPrompt(PromptKind::Filter, "filter");
    } else if (key == '?' || key == 'h') {
        overlay_ = Overlay::Help;
    } else if (key == 'M' || key == keys::kF10) {
        overlay_ = Overlay::MainMenu;
        menuSelected_ = 0;
    } else if (key == 'c' || key == keys::kF2) {
        overlay_ = Overlay::Settings;
        settingsSelected_ = 0;
    } else if (key == 'x') {
        overlay_ = Overlay::MacroManager;
        macroSelected_ = 0;
    } else if (key == 'W' || key == keys::kCtrlS) {
        saveConfig(configPath_);
    } else if (key == 'S') {
        startPrompt(PromptKind::ConfigSavePath, "Save config path", configPath_);
    } else if (key == 'L' || key == keys::kCtrlO) {
        startPrompt(PromptKind::ConfigLoadPath, "Load config path", configPath_);
    } else if (key == '[' || key == ']') {
        const int delta = key == '[' ? -kSplitStep : kSplitStep;
        config_.detailSplitPercent = std::clamp(config_.detailSplitPercent + delta, kMinSplitPercent, kMaxSplitPercent);
        status_ = "Details split: " + std::to_string(config_.detailSplitPercent) + "%";
    } else if (key == 's' && tab_ == Tab::Findings) {
        severity_ = severity_.empty() ? "high" : severity_ == "high" ? "medium" : severity_ == "medium" ? "low" : "";
        selected_[t] = 0;
        status_ = "Severity: " + (severity_.empty() ? std::string("all") : severity_);
    } else if (key == 'a' || key == 'e' || key == 'l' || key == 't') {
        openEditorAction(static_cast<char>(key));
    } else if (key == 'm' || key == 'p' || key == 'r' || key == 'd') {
        act(static_cast<char>(key));
    } else if (key == 'R') {
        refresh("Review updated.");
    }
    return true;
}

bool ReviewApp::handleKey(int key) {
    if (!playingMacro_ && promptKind_ == PromptKind::None && overlay_ == Overlay::None && question_.empty()) {
        if (key == 'Q' || key == keys::kF3) {
            if (recordingMacro_) stopMacroRecording();
            else startPrompt(PromptKind::MacroRecordName, "Record macro name (blank = default)");
            return true;
        }
        if (key == '@' || key == keys::kF4) {
            const std::string def = !lastMacroName_.empty()
                                        ? lastMacroName_
                                        : (config_.macros.empty() ? std::string() : config_.macros.begin()->first);
            startPrompt(PromptKind::MacroPlaySpec, "Play macro (name or name*count)", def);
            return true;
        }
    }
    if (recordingMacro_ && !playingMacro_) {
        if (key == 'Q' || key == keys::kF3) {
            stopMacroRecording();
            return true;
        }
        recordingBuffer_.push_back(key);
    }
    if (!question_.empty()) {
        if (key == 'y' || key == 'Y') {
            try {
                refresh(pending_());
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
    if (promptKind_ != PromptKind::None) return handlePromptKey(key);
    if (overlay_ != Overlay::None) return handleOverlayKey(key);
    return handleNormalKey(key);
}

}  // namespace quanta::kb
