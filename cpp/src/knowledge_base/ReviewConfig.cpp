#include "knowledge_base/ReviewConfig.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace quanta::kb {

namespace {

namespace fs = std::filesystem;

constexpr int kFirstPrintable = 32;
constexpr int kMaxAscii = 126;
constexpr int kMaxTabIndex = 3;
constexpr size_t kConfigVersion = 1;

const std::vector<std::pair<int, const char*>>& keyTable() {
    static const std::vector<std::pair<int, const char*>> table = {
        {keys::kUp, "Up"},           {keys::kDown, "Down"},         {keys::kLeft, "Left"},
        {keys::kRight, "Right"},     {keys::kPageUp, "PageUp"},     {keys::kPageDown, "PageDown"},
        {keys::kHome, "Home"},       {keys::kEnd, "End"},           {keys::kEnter, "Enter"},
        {keys::kEscape, "Escape"},   {keys::kBackspace, "Backspace"}, {keys::kDelete, "Delete"},
        {keys::kTab, "Tab"},         {keys::kBackTab, "BackTab"},   {keys::kF2, "F2"},
        {keys::kF3, "F3"},           {keys::kF4, "F4"},             {keys::kF10, "F10"},
        {keys::kCtrlS, "Ctrl+S"},    {keys::kCtrlO, "Ctrl+O"},
    };
    return table;
}

const char* defaultAnsi(ScreenLine::Style s) {
    switch (s) {
        case ScreenLine::Style::Title: return "\x1b[1;7m";
        case ScreenLine::Style::Tab: return "\x1b[1m";
        case ScreenLine::Style::Selected: return "\x1b[7m";
        case ScreenLine::Style::Dim: return "\x1b[2m";
        case ScreenLine::Style::High: return "\x1b[31m";
        case ScreenLine::Style::Medium: return "\x1b[33m";
        case ScreenLine::Style::Low: return "\x1b[32m";
        case ScreenLine::Style::Status: return "\x1b[36m";
        case ScreenLine::Style::Accent: return "\x1b[1;36m";
        default: return "";
    }
}

const char* solarizedAnsi(ScreenLine::Style s) {
    switch (s) {
        case ScreenLine::Style::Title: return "\x1b[1;44;97m";
        case ScreenLine::Style::Tab: return "\x1b[1;34m";
        case ScreenLine::Style::Selected: return "\x1b[46;30m";
        case ScreenLine::Style::Dim: return "\x1b[90m";
        case ScreenLine::Style::High: return "\x1b[91m";
        case ScreenLine::Style::Medium: return "\x1b[93m";
        case ScreenLine::Style::Low: return "\x1b[92m";
        case ScreenLine::Style::Status: return "\x1b[36m";
        case ScreenLine::Style::Accent: return "\x1b[1;35m";
        default: return "";
    }
}

const char* highContrastAnsi(ScreenLine::Style s) {
    switch (s) {
        case ScreenLine::Style::Title: return "\x1b[1;47;30m";
        case ScreenLine::Style::Tab: return "\x1b[1;97m";
        case ScreenLine::Style::Selected: return "\x1b[1;43;30m";
        case ScreenLine::Style::Dim: return "\x1b[37m";
        case ScreenLine::Style::High: return "\x1b[1;91m";
        case ScreenLine::Style::Medium: return "\x1b[1;93m";
        case ScreenLine::Style::Low: return "\x1b[1;92m";
        case ScreenLine::Style::Status: return "\x1b[1;96m";
        case ScreenLine::Style::Accent: return "\x1b[1;95m";
        default: return "\x1b[97m";
    }
}

const char* monochromeAnsi(ScreenLine::Style s) {
    switch (s) {
        case ScreenLine::Style::Title: return "\x1b[1;7m";
        case ScreenLine::Style::Tab: return "\x1b[1m";
        case ScreenLine::Style::Selected: return "\x1b[7m";
        case ScreenLine::Style::Dim: return "\x1b[2m";
        case ScreenLine::Style::High: return "\x1b[1;4m";
        case ScreenLine::Style::Medium: return "\x1b[1m";
        case ScreenLine::Style::Accent: return "\x1b[1;4m";
        default: return "";
    }
}

bool getBoolField(const Json& obj, const std::string& key, bool fallback) {
    if (!obj.contains(key) || !obj[key].isBool()) return fallback;
    return obj[key].asBool();
}

int getIntField(const Json& obj, const std::string& key, int fallback, int low, int high) {
    if (!obj.contains(key) || !obj[key].isNumber()) return fallback;
    return std::clamp(static_cast<int>(obj[key].asNumber()), low, high);
}

}  // namespace

const std::vector<std::string>& availableThemes() {
    static const std::vector<std::string> themes = {"default", "solarized", "high-contrast", "monochrome"};
    return themes;
}

bool isValidTheme(const std::string& theme) {
    const auto& list = availableThemes();
    return std::find(list.begin(), list.end(), theme) != list.end();
}

std::string cycleTheme(const std::string& current, int delta) {
    const auto& list = availableThemes();
    auto it = std::find(list.begin(), list.end(), current);
    const int size = static_cast<int>(list.size());
    const int idx = it == list.end() ? 0 : static_cast<int>(it - list.begin());
    const int next = ((idx + delta) % size + size) % size;
    return list[static_cast<size_t>(next)];
}

const char* themeAnsiCode(const std::string& theme, ScreenLine::Style style) {
    if (theme == "solarized") return solarizedAnsi(style);
    if (theme == "high-contrast") return highContrastAnsi(style);
    if (theme == "monochrome") return monochromeAnsi(style);
    return defaultAnsi(style);
}

std::string defaultConfigPath() {
    if (const char* explicitPath = std::getenv("QS_KB_REVIEW_CONFIG"); explicitPath && *explicitPath) {
        return explicitPath;
    }
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return (fs::path(xdg) / "quanta_synapse" / "kb_review.json").string();
    }
    const char* home = std::getenv("HOME");
    if (!home || !*home) home = std::getenv("USERPROFILE");
    if (home && *home) {
        return (fs::path(home) / ".config" / "quanta_synapse" / "kb_review.json").string();
    }
    return "kb_review.json";
}

std::string keyToName(int key) {
    for (const auto& [code, name] : keyTable()) {
        if (code == key) return name;
    }
    if (key >= kFirstPrintable && key <= kMaxAscii) return std::string(1, static_cast<char>(key));
    return "Key:" + std::to_string(key);
}

int nameToKey(const std::string& name) {
    for (const auto& [code, label] : keyTable()) {
        if (name == label) return code;
    }
    if (name.size() == 1) return static_cast<unsigned char>(name[0]);
    if (name.rfind("Key:", 0) == 0) {
        try {
            return std::stoi(name.substr(4));
        } catch (const std::exception&) {
            return -1;  // malformed key code: ignored by caller
        }
    }
    return -1;
}

std::string formatMacroPreview(const std::vector<int>& sequence, size_t maxTokens) {
    std::string out;
    for (size_t i = 0; i < sequence.size() && i < maxTokens; ++i) {
        if (!out.empty()) out += ' ';
        const std::string name = keyToName(sequence[i]);
        out += name.size() == 1 ? "'" + name + "'" : "<" + name + ">";
    }
    if (sequence.size() > maxTokens) out += " ...";
    return out.empty() ? "(empty)" : out;
}

Json configToJson(const ReviewConfig& cfg) {
    Json out = Json::Object{};
    out["version"] = static_cast<double>(kConfigVersion);
    out["theme"] = isValidTheme(cfg.theme) ? cfg.theme : std::string("default");
    out["stale_days"] = static_cast<double>(cfg.staleDays);
    out["default_tab"] = static_cast<double>(cfg.defaultTab);
    out["detail_split_percent"] = static_cast<double>(cfg.detailSplitPercent);
    out["show_details"] = cfg.showDetails;
    out["show_line_numbers"] = cfg.showLineNumbers;
    out["mouse_enabled"] = cfg.mouseEnabled;
    out["confirm_actions"] = cfg.confirmActions;
    Json::Object macros;
    for (const auto& [name, seq] : cfg.macros) {
        Json::Array arr;
        for (int k : seq) arr.push_back(keyToName(k));
        macros[name] = arr;
    }
    out["macros"] = macros;
    return out;
}

ReviewConfig configFromJson(const Json& json) {
    if (!json.isObject()) throw std::runtime_error("Configuration file must contain a JSON object");
    ReviewConfig cfg;
    const std::string theme = json.getString("theme", cfg.theme);
    if (isValidTheme(theme)) cfg.theme = theme;
    cfg.staleDays = getIntField(json, "stale_days", cfg.staleDays, kMinStaleDays, kMaxStaleDays);
    cfg.defaultTab = getIntField(json, "default_tab", cfg.defaultTab, 0, kMaxTabIndex);
    cfg.detailSplitPercent = getIntField(json, "detail_split_percent", cfg.detailSplitPercent,
                                         kMinSplitPercent, kMaxSplitPercent);
    cfg.showDetails = getBoolField(json, "show_details", cfg.showDetails);
    cfg.showLineNumbers = getBoolField(json, "show_line_numbers", cfg.showLineNumbers);
    cfg.mouseEnabled = getBoolField(json, "mouse_enabled", cfg.mouseEnabled);
    cfg.confirmActions = getBoolField(json, "confirm_actions", cfg.confirmActions);
    if (json.contains("macros") && json["macros"].isObject()) {
        for (const auto& [name, val] : json["macros"].asObject()) {
            if (name.empty() || !val.isArray()) continue;
            std::vector<int> seq;
            for (const auto& item : val.asArray()) {
                if (!item.isString()) continue;
                int k = nameToKey(item.asString());
                if (k >= 0) seq.push_back(k);
            }
            if (!seq.empty()) cfg.macros[name] = std::move(seq);
        }
    }
    return cfg;
}

ReviewConfig loadReviewConfig(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open configuration file: " + path);
    std::ostringstream buf;
    buf << in.rdbuf();
    return configFromJson(Json::parse(buf.str()));
}

void saveReviewConfig(const std::string& path, const ReviewConfig& cfg) {
    const fs::path target(path);
    if (target.has_parent_path()) fs::create_directories(target.parent_path());
    std::ofstream out(target);
    if (!out) throw std::runtime_error("Cannot write configuration file: " + path);
    out << configToJson(cfg).dump() << "\n";
}

}  // namespace quanta::kb
