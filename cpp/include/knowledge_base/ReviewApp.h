#pragma once
// ReviewApp: the screen state, key handling and rendering of the interactive
// kb_review application. It does no terminal I/O: tools/kb_review.cpp feeds
// it keys and draws the lines render() returns, so it can be tested without a
// terminal.
//
// Keys
//   1-4, Tab, Shift-Tab   Findings / Entries / Tasks / Health
//   Up/Down, j/k          move;  PgUp/PgDn, Home/End (g/G) scroll
//   Enter                 show or hide details of the selected row
//   /                     filter the list (Enter applies, Esc clears)
//   s                     findings: cycle the severity filter
//   m                     merge a duplicate_entries finding
//   p                     promote a recurring lesson's suggestion / the selected entry to a guideline
//   r                     mark reviewed: a stale_entries finding's entries / the selected entry
//   d                     deprecate the selected entry
//   R                     run the review again
//   ?                     help;  q quit
// Actions that change the knowledge base ask for confirmation (y/n).

#include "knowledge_base/Review.h"

#include <functional>
#include <string>
#include <vector>

namespace quanta::kb {

namespace keys {  // special keys, outside the byte range of ordinary characters
constexpr int kUp = 1000;
constexpr int kDown = kUp + 1;
constexpr int kPageUp = kUp + 2;
constexpr int kPageDown = kUp + 3;
constexpr int kHome = kUp + 4;
constexpr int kEnd = kUp + 5;
constexpr int kEnter = kUp + 6;
constexpr int kEscape = kUp + 7;
constexpr int kBackspace = kUp + 8;
constexpr int kTab = kUp + 9;
constexpr int kBackTab = kUp + 10;
}

struct ScreenLine {
    std::string text;
    enum class Style { Normal, Title, Tab, Selected, Dim, High, Medium, Low, Status } style = Style::Normal;
};

class ReviewApp {
public:
    enum class Tab { Findings = 0, Entries = 1, Tasks = 2, Health = 3 };
    static constexpr int kTabs = 4;

    // kb may be null (no actions possible). reload() re-runs the review.
    ReviewApp(KnowledgeBase* kb, ReviewReport report, std::function<ReviewReport()> reload = {});

    // Returns false when the application should exit.
    bool handleKey(int key);
    std::vector<ScreenLine> render(int width, int height) const;

    Tab tab() const { return tab_; }
    const std::string& status() const { return status_; }
    const ReviewReport& report() const { return report_; }

private:
    struct Row {
        std::string text;
        ScreenLine::Style style = ScreenLine::Style::Normal;
        std::vector<std::string> details;
        int index = -1;  // into findings / entries / tasks
    };
    std::vector<Row> rows() const;
    void move(int delta);
    void ask(const std::string& question, std::function<std::string()> action);
    void act(char key);
    void refresh(const std::string& message);

    KnowledgeBase* kb_;
    ReviewReport report_;
    std::function<ReviewReport()> reload_;
    Tab tab_ = Tab::Findings;
    int selected_[kTabs] = {};
    mutable int top_[kTabs] = {};  // scroll position follows the selection when drawing
    mutable int listHeight_ = 10;
    bool details_ = false;
    bool help_ = false;
    bool searching_ = false;
    std::string filter_[kTabs];
    std::string severity_;  // findings filter: "", high, medium, low
    std::string status_;
    std::string question_;
    std::function<std::string()> pending_;
};

// Display helpers (UTF-8 aware: one column per code point).
size_t displayWidth(const std::string& s);
std::string fitWidth(const std::string& s, size_t width);          // truncate with "…" or pad
std::vector<std::string> wrap(const std::string& s, size_t width);  // word wrap, keeps newlines
std::string sparkline(const std::vector<double>& values);           // health 0-100 as ▁..█

}  // namespace quanta::kb
