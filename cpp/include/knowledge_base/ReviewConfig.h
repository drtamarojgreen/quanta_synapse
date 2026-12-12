#pragma once
// ReviewConfig: TUI key/mouse types, themes, persistent configuration and
// macro serialization for kb_review. Pure C++17 (no terminal I/O).

#include "knowledge_base/Json.h"
#include "knowledge_base/Review.h"

#include <map>
#include <string>
#include <vector>

namespace quanta::kb {

namespace keys {  // special keys outside the byte range of ordinary characters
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
constexpr int kLeft = kUp + 11;
constexpr int kRight = kUp + 12;
constexpr int kDelete = kUp + 13;
constexpr int kF2 = kUp + 14;
constexpr int kF3 = kUp + 15;
constexpr int kF4 = kUp + 16;
constexpr int kF10 = kUp + 17;
constexpr int kCtrlO = 15;
constexpr int kCtrlS = 19;
}  // namespace keys

struct MouseEvent {
    enum class Button { Left, Middle, Right, WheelUp, WheelDown };
    int col = 0;  // 0-based column
    int row = 0;  // 0-based row
    Button button = Button::Left;
    bool pressed = true;
};

struct ScreenLine {
    std::string text;
    enum class Style { Normal, Title, Tab, Selected, Dim, High, Medium, Low, Status, Accent } style = Style::Normal;
};

constexpr int kMinSplitPercent = 25;
constexpr int kMaxSplitPercent = 75;
constexpr int kDefaultSplitPercent = 50;
constexpr int kMinStaleDays = 1;
constexpr int kMaxStaleDays = 3650;
constexpr size_t kDefaultMacroPreviewTokens = 8;

struct ReviewConfig {
    std::string theme = "default";
    int staleDays = kDefaultStaleDays;
    int defaultTab = 0;
    int detailSplitPercent = kDefaultSplitPercent;
    bool showDetails = false;
    bool showLineNumbers = false;
    bool mouseEnabled = true;
    bool confirmActions = true;
    std::map<std::string, std::vector<int>> macros;
};

const std::vector<std::string>& availableThemes();
bool isValidTheme(const std::string& theme);
std::string cycleTheme(const std::string& current, int delta = 1);
const char* themeAnsiCode(const std::string& theme, ScreenLine::Style style);

std::string defaultConfigPath();
std::string keyToName(int key);
int nameToKey(const std::string& name);
std::string formatMacroPreview(const std::vector<int>& sequence, size_t maxTokens = kDefaultMacroPreviewTokens);

Json configToJson(const ReviewConfig& cfg);
ReviewConfig configFromJson(const Json& json);
ReviewConfig loadReviewConfig(const std::string& path);
void saveReviewConfig(const std::string& path, const ReviewConfig& cfg);

}  // namespace quanta::kb
