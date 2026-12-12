#include "knowledge_base/ReviewApp.h"

#include <algorithm>
#include <map>
#include <stdexcept>

namespace quanta::kb {

namespace {

constexpr int kSplitStep = 5;
constexpr int kStaleStep = 15;
constexpr int kSettingsCount = 11;
constexpr int kHeaderLines = 2;
constexpr int kOverlayHeaderLines = 2;
constexpr int kFooterLines = 2;
constexpr int kMinHeight = 8;
constexpr int kMouseWheelStep = 3;
constexpr int kMenuTarget = -2;
constexpr int kSettingTheme = 0;
constexpr int kSettingDefaultTab = 1;
constexpr int kSettingStaleDays = 2;
constexpr int kSettingSplit = 3;
constexpr int kSettingAutoDetails = 4;
constexpr int kSettingLineNumbers = 5;
constexpr int kSettingMouse = 6;
constexpr int kSettingConfirm = 7;
constexpr int kSettingSave = 8;
constexpr int kSettingLoad = 9;
constexpr int kSettingReset = 10;

}  // namespace

const std::vector<ReviewApp::MenuItem>& ReviewApp::menuItems() {
    static const std::vector<MenuItem> items = {
        {"Navigation", "1", "Findings View", "tab_findings"},
        {"Navigation", "2", "Entries View", "tab_entries"},
        {"Navigation", "3", "Tasks View", "tab_tasks"},
        {"Navigation", "4", "Health & SDD View", "tab_health"},
        {"Navigation", "R", "Refresh Review", "refresh"},
        {"Editing", "a", "New Entry", "new_entry"},
        {"Editing", "e", "Edit Selected Entry / Task Lesson", "edit_selected"},
        {"Editing", "l", "Add Lesson to Task", "add_lesson"},
        {"Editing", "t", "Record New Task", "new_task"},
        {"Triage", "m", "Merge Duplicate Finding", "merge"},
        {"Triage", "p", "Promote Lesson / Entry", "promote"},
        {"Triage", "r", "Mark Entry / Stale Reviewed", "mark_reviewed"},
        {"Triage", "d", "Deprecate Selected Entry", "deprecate"},
        {"Macros", "Q", "Start / Stop Macro Recording", "macro_toggle"},
        {"Macros", "@", "Play Macro", "macro_play"},
        {"Macros", "x", "Manage Macros", "macro_manager"},
        {"Configuration", "c", "Customize Settings & Theme", "settings"},
        {"Configuration", "L", "Load Configuration", "config_load"},
        {"Configuration", "W", "Save Configuration", "config_save"},
        {"Configuration", "S", "Save Configuration As...", "config_save_as"},
        {"System", "?", "Keyboard & Mouse Help", "help"},
        {"System", "q", "Quit kb_review", "quit"},
    };
    return items;
}

bool ReviewApp::executeMenuItem(const std::string& id) {
    static const std::map<std::string, int> kDirectKey = {
        {"tab_findings", '1'}, {"tab_entries", '2'}, {"tab_tasks", '3'}, {"tab_health", '4'},
        {"refresh", 'R'},      {"new_entry", 'a'},   {"edit_selected", 'e'}, {"add_lesson", 'l'},
        {"new_task", 't'},     {"merge", 'm'},       {"promote", 'p'},   {"mark_reviewed", 'r'},
        {"deprecate", 'd'},    {"macro_toggle", 'Q'}, {"macro_play", '@'}, {"macro_manager", 'x'},
        {"settings", 'c'},     {"config_load", 'L'}, {"config_save", 'W'}, {"config_save_as", 'S'},
        {"help", '?'},         {"quit", 'q'},
    };
    overlay_ = Overlay::None;
    auto it = kDirectKey.find(id);
    if (it == kDirectKey.end()) return true;
    return handleKey(it->second);
}

bool ReviewApp::handleMenuKey(int key) {
    const auto& items = menuItems();
    const int n = static_cast<int>(items.size());
    if (key == keys::kEscape || key == 'M' || key == keys::kF10) {
        overlay_ = Overlay::None;
        return true;
    }
    if (key == keys::kUp || key == 'k') menuSelected_ = (menuSelected_ + n - 1) % n;
    else if (key == keys::kDown || key == 'j') menuSelected_ = (menuSelected_ + 1) % n;
    else if (key == keys::kHome || key == 'g') menuSelected_ = 0;
    else if (key == keys::kEnd || key == 'G') menuSelected_ = n - 1;
    else if (key == keys::kEnter) return executeMenuItem(items[static_cast<size_t>(menuSelected_)].id);
    else {
        for (const auto& item : items) {
            if (item.shortcut.size() == 1 && key == static_cast<unsigned char>(item.shortcut[0])) {
                return executeMenuItem(item.id);
            }
        }
    }
    return true;
}

void ReviewApp::adjustSetting(int index, int delta) {
    switch (index) {
        case kSettingTheme: config_.theme = cycleTheme(config_.theme, delta); break;
        case kSettingDefaultTab:
            config_.defaultTab = ((config_.defaultTab + delta) % kTabs + kTabs) % kTabs;
            tab_ = static_cast<Tab>(config_.defaultTab);
            break;
        case kSettingStaleDays:
            config_.staleDays = std::clamp(config_.staleDays + delta * kStaleStep, kMinStaleDays, kMaxStaleDays);
            break;
        case kSettingSplit:
            config_.detailSplitPercent =
                std::clamp(config_.detailSplitPercent + delta * kSplitStep, kMinSplitPercent, kMaxSplitPercent);
            break;
        case kSettingAutoDetails:
            config_.showDetails = !config_.showDetails;
            details_ = config_.showDetails;
            break;
        case kSettingLineNumbers: config_.showLineNumbers = !config_.showLineNumbers; break;
        case kSettingMouse: config_.mouseEnabled = !config_.mouseEnabled; break;
        case kSettingConfirm: config_.confirmActions = !config_.confirmActions; break;
        case kSettingSave: saveConfig(configPath_); break;
        case kSettingLoad: loadConfig(configPath_); break;
        case kSettingReset:
            applyConfig(ReviewConfig{});
            status_ = "Reset settings to defaults.";
            break;
        default: break;
    }
}

bool ReviewApp::handleSettingsKey(int key) {
    if (key == keys::kEscape || key == 'c' || key == keys::kF2) {
        overlay_ = Overlay::None;
    } else if (key == keys::kUp || key == 'k') {
        settingsSelected_ = (settingsSelected_ + kSettingsCount - 1) % kSettingsCount;
    } else if (key == keys::kDown || key == 'j') {
        settingsSelected_ = (settingsSelected_ + 1) % kSettingsCount;
    } else if (key == keys::kLeft) {
        adjustSetting(settingsSelected_, -1);
    } else if (key == keys::kRight || key == ' ' || key == keys::kEnter) {
        adjustSetting(settingsSelected_, 1);
    } else if (key == 'W' || key == keys::kCtrlS) {
        saveConfig(configPath_);
    } else if (key == 'L' || key == keys::kCtrlO) {
        loadConfig(configPath_);
    }
    return true;
}

bool ReviewApp::handleMacroManagerKey(int key) {
    const auto names = sortedMacroNames();
    const int n = static_cast<int>(names.size());
    if (key == keys::kEscape || key == 'x') {
        overlay_ = Overlay::None;
        return true;
    }
    if (key == 'n') {
        overlay_ = Overlay::None;
        startPrompt(PromptKind::MacroRecordName, "Record macro name (blank = default)");
        return true;
    }
    if (key == 'w' || key == 'W') {
        saveConfig(configPath_);
        return true;
    }
    if (n == 0) return true;
    macroSelected_ = std::clamp(macroSelected_, 0, n - 1);
    if (key == keys::kUp || key == 'k') macroSelected_ = (macroSelected_ + n - 1) % n;
    else if (key == keys::kDown || key == 'j') macroSelected_ = (macroSelected_ + 1) % n;
    else if (key == keys::kEnter || key == 'p') {
        overlay_ = Overlay::None;
        return playMacro(names[static_cast<size_t>(macroSelected_)], 1);
    } else if (key == 'd' || key == keys::kDelete) {
        deleteMacro(names[static_cast<size_t>(macroSelected_)]);
        macroSelected_ = std::max(0, std::min(macroSelected_, static_cast<int>(config_.macros.size()) - 1));
    }
    return true;
}

void ReviewApp::applyEditorAction(ReviewEditor::Action action) {
    if (action == ReviewEditor::Action::Cancel) {
        editor_.close();
        overlay_ = Overlay::None;
        status_ = "Edit cancelled.";
    } else if (action == ReviewEditor::Action::Save) {
        try {
            const std::string msg = editor_.commit(*kb_);
            overlay_ = Overlay::None;
            refresh(msg);
        } catch (const std::exception& e) {
            status_ = std::string("Save failed: ") + e.what();
        }
    }
}

bool ReviewApp::handleOverlayKey(int key) {
    if (overlay_ == Overlay::Help) {
        overlay_ = Overlay::None;
        return true;
    }
    if (overlay_ == Overlay::MainMenu) return handleMenuKey(key);
    if (overlay_ == Overlay::Settings) return handleSettingsKey(key);
    if (overlay_ == Overlay::MacroManager) return handleMacroManagerKey(key);
    if (overlay_ == Overlay::Editor) applyEditorAction(editor_.handleKey(key));
    return true;
}

bool ReviewApp::handleOverlayMouse(const MouseEvent& ev, int width, int height) {
    if (overlay_ == Overlay::Help) {
        overlay_ = Overlay::None;
        return true;
    }
    if (overlay_ == Overlay::Editor) {
        applyEditorAction(editor_.handleMouse(ev, kHeaderLines, width));
        return true;
    }
    const int rowIdx = ev.row - (kHeaderLines + kOverlayHeaderLines);
    const bool wheelUp = ev.button == MouseEvent::Button::WheelUp;
    const bool wheelDown = ev.button == MouseEvent::Button::WheelDown;
    const bool left = ev.button == MouseEvent::Button::Left;
    if (overlay_ == Overlay::MainMenu) {
        if (wheelUp || wheelDown) return handleMenuKey(wheelUp ? keys::kUp : keys::kDown);
        const auto& items = menuItems();
        if (left && rowIdx >= 0 && rowIdx < static_cast<int>(items.size())) {
            menuSelected_ = rowIdx;
            return executeMenuItem(items[static_cast<size_t>(rowIdx)].id);
        }
    } else if (overlay_ == Overlay::Settings) {
        if (wheelUp || wheelDown) return handleSettingsKey(wheelUp ? keys::kUp : keys::kDown);
        if (left && rowIdx >= 0 && rowIdx < kSettingsCount) {
            settingsSelected_ = rowIdx;
            adjustSetting(rowIdx, 1);
        }
    } else if (overlay_ == Overlay::MacroManager && left && height > 0) {
        const auto names = sortedMacroNames();
        if (rowIdx >= 0 && rowIdx < static_cast<int>(names.size())) {
            if (macroSelected_ == rowIdx) {
                overlay_ = Overlay::None;
                return playMacro(names[static_cast<size_t>(rowIdx)], 1);
            }
            macroSelected_ = rowIdx;
        }
    }
    return true;
}

bool ReviewApp::handleTabBarClick(int col) {
    std::vector<TabHit> hits;
    buildTabLine(&hits);
    for (const auto& hit : hits) {
        if (col < hit.startCol || col >= hit.endCol) continue;
        if (hit.target == kMenuTarget) {
            overlay_ = overlay_ == Overlay::MainMenu ? Overlay::None : Overlay::MainMenu;
            menuSelected_ = 0;
        } else if (hit.target >= 0 && hit.target < kTabs) {
            overlay_ = Overlay::None;
            tab_ = static_cast<Tab>(hit.target);
            detailTop_ = 0;
        }
        return true;
    }
    return false;
}

bool ReviewApp::handleMouse(const MouseEvent& ev, int width, int height) {
    if (!config_.mouseEnabled || !ev.pressed) return true;
    if (ev.button == MouseEvent::Button::Right) {
        overlay_ = overlay_ == Overlay::MainMenu ? Overlay::None : Overlay::MainMenu;
        menuSelected_ = 0;
        return true;
    }
    if (!question_.empty() && ev.row == std::max(height, kMinHeight) - kFooterLines) {
        return handleKey(ev.col < width / 2 ? 'y' : 'n');
    }
    if (ev.row == 1 && ev.button == MouseEvent::Button::Left && handleTabBarClick(ev.col)) return true;
    if (overlay_ != Overlay::None) return handleOverlayMouse(ev, width, height);
    const int bodyEnd = kHeaderLines + listHeight_;
    if (ev.button == MouseEvent::Button::WheelUp || ev.button == MouseEvent::Button::WheelDown) {
        const int step = ev.button == MouseEvent::Button::WheelUp ? -kMouseWheelStep : kMouseWheelStep;
        if (details_ && ev.row >= bodyEnd) scrollDetails(step);
        else move(step);
        return true;
    }
    if (ev.button == MouseEvent::Button::Left && ev.row >= kHeaderLines && ev.row < bodyEnd) {
        const int t = static_cast<int>(tab_);
        const int clicked = top_[t] + (ev.row - kHeaderLines);
        if (clicked >= 0 && clicked < static_cast<int>(rows().size())) {
            if (selected_[t] == clicked) details_ = !details_;
            else selected_[t] = clicked;
            detailTop_ = 0;
        }
    }
    return true;
}

}  // namespace quanta::kb
