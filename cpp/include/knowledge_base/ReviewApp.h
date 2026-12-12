#pragma once
// ReviewApp: full-featured TUI state, key/mouse handling, editing, main menu,
// macro recording/playback, live customization and configuration persistence
// for kb_review. Pure C++17 (no terminal I/O) so every feature is testable
// without a terminal.

#include "knowledge_base/Review.h"
#include "knowledge_base/ReviewConfig.h"
#include "knowledge_base/ReviewEditor.h"

#include <functional>
#include <string>
#include <vector>

namespace quanta::kb {

class ReviewApp {
public:
    enum class Tab { Findings = 0, Entries = 1, Tasks = 2, Health = 3 };
    enum class Overlay { None, Help, MainMenu, Settings, MacroManager, Editor };
    static constexpr int kTabs = 4;

    // kb may be null (read-only mode). reload() re-runs the review.
    ReviewApp(KnowledgeBase* kb, ReviewReport report, std::function<ReviewReport()> reload = {},
              ReviewConfig config = {}, std::string configPath = "");

    // Returns false when the application should exit.
    bool handleKey(int key);
    bool handleMouse(const MouseEvent& ev, int width, int height);
    std::vector<ScreenLine> render(int width, int height) const;

    // Programmatic config load/save (also triggered from Main Menu / Settings / keys).
    bool loadConfig(const std::string& path);
    bool saveConfig(const std::string& path);
    void applyConfig(const ReviewConfig& cfg);

    // Macro API.
    void startMacroRecording(const std::string& name);
    void stopMacroRecording();
    bool playMacro(const std::string& name, int repeat = 1);
    bool deleteMacro(const std::string& name);

    Tab tab() const { return tab_; }
    Overlay overlay() const { return overlay_; }
    const std::string& status() const { return status_; }
    const ReviewReport& report() const { return report_; }
    const ReviewConfig& config() const { return config_; }
    const std::string& configPath() const { return configPath_; }
    bool recordingMacro() const { return recordingMacro_; }
    const std::string& recordingName() const { return recordingName_; }

private:
    struct Row {
        std::string text;
        ScreenLine::Style style = ScreenLine::Style::Normal;
        std::vector<std::string> details;
        int index = -1;  // into findings / entries / tasks / sdd
    };
    struct MenuItem {
        std::string section;
        std::string shortcut;
        std::string label;
        std::string id;
    };
    struct TabHit {
        int startCol = 0;
        int endCol = 0;
        int target = -1;  // 0..3 for tabs, -2 for [Menu]
    };
    enum class PromptKind { None, Filter, MacroRecordName, MacroPlaySpec, ConfigLoadPath, ConfigSavePath };

    std::vector<Row> rows() const;
    std::vector<Row> findingRows() const;
    std::vector<Row> entryRows() const;
    std::vector<Row> taskRows() const;
    std::vector<Row> healthRows() const;
    static const std::vector<MenuItem>& menuItems();

    void move(int delta);
    void scrollDetails(int delta);
    void ask(const std::string& question, std::function<std::string()> action);
    void act(char key);
    void openEditorAction(char key);
    void refresh(const std::string& message);
    void startPrompt(PromptKind kind, const std::string& label, const std::string& initial = "");
    bool handlePromptKey(int key);
    bool submitPrompt();
    bool handleOverlayKey(int key);
    bool handleMenuKey(int key);
    bool executeMenuItem(const std::string& id);
    bool handleSettingsKey(int key);
    void adjustSetting(int index, int delta);
    bool handleMacroManagerKey(int key);
    bool handleNavKey(int key);
    bool handleNormalKey(int key);
    void applyEditorAction(ReviewEditor::Action action);
    bool handleOverlayMouse(const MouseEvent& ev, int width, int height);
    bool handleTabBarClick(int col);
    std::vector<std::string> sortedMacroNames() const;

    // Rendering helpers (implemented in ReviewViews.cpp).
    std::string buildTabLine(std::vector<TabHit>* hits = nullptr) const;
    std::vector<ScreenLine> renderListBody(size_t width, int bodyHeight) const;
    void appendStatusFooter(std::vector<ScreenLine>& out, size_t width) const;
    std::vector<ScreenLine> renderMenu(size_t width, int height) const;
    std::vector<ScreenLine> renderSettings(size_t width, int height) const;
    std::vector<ScreenLine> renderMacroManager(size_t width, int height) const;
    std::vector<ScreenLine> renderHelp(size_t width, int height) const;

    KnowledgeBase* kb_;
    ReviewReport report_;
    std::function<ReviewReport()> reload_;
    ReviewConfig config_;
    std::string configPath_;

    Tab tab_ = Tab::Findings;
    Overlay overlay_ = Overlay::None;
    ReviewEditor editor_;

    int selected_[kTabs] = {};
    mutable int top_[kTabs] = {};
    mutable int listHeight_ = 10;
    mutable int detailTop_ = 0;
    int menuSelected_ = 0;
    int settingsSelected_ = 0;
    int macroSelected_ = 0;

    bool details_ = false;
    std::string filter_[kTabs];
    std::string severity_;
    std::string status_;
    std::string question_;
    std::function<std::string()> pending_;

    PromptKind promptKind_ = PromptKind::None;
    std::string promptLabel_;
    std::string promptInput_;

    bool recordingMacro_ = false;
    bool playingMacro_ = false;
    std::string recordingName_;
    std::string lastMacroName_;
    std::vector<int> recordingBuffer_;
};

// Display helpers (UTF-8 aware: one column per code point).
size_t displayWidth(const std::string& s);
std::string fitWidth(const std::string& s, size_t width);
std::vector<std::string> wrap(const std::string& s, size_t width);
std::string sparkline(const std::vector<double>& values);

}  // namespace quanta::kb
