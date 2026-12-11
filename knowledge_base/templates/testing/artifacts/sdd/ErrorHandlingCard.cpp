// @Card: measure_error_handling
// @Situation Default
// @Facts error_handling.facts
// @Results error_handling_score >= min_score

// Measures how robustly errors are handled. Every exception handler is
// counted; it is silent when its body only passes, continues or is empty and
// no comment explains why, and broad when it catches everything (bare
// "except:", "except BaseException", "catch (...)", "rescue Exception").
// Go "if err != nil {}" with an empty body and promise .catch(() => {}) are
// silent too. The score is the share of handlers that are neither silent nor
// broad (broad counts half); with no handlers it is 100.

#include "sdd_health.h"

namespace {

size_t indent_of(const std::string& line) { return line.find_first_not_of(" \t"); }

bool has_comment(const std::string& line) {
    return line.find('#') != std::string::npos || line.find("//") != std::string::npos ||
           line.find("/*") != std::string::npos;
}

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_error_handling", "error_handling.facts",
                            [](const health::Facts& f, health::Report& r) {
        const std::regex py_handler("^(\\s*)except\\b([^:]*):\\s*(.*)$");
        const std::regex py_broad("^\\s*except\\s*(BaseException\\b[^:]*)?:");
        const std::regex c_handler("\\bcatch\\s*\\(([^)]*)\\)\\s*\\{(.*)$");
        const std::regex rb_handler("^\\s*rescue\\b(.*)$");
        const std::regex go_handler("\\bif\\s+err\\s*!=\\s*nil\\s*\\{(.*)$");
        const std::regex js_silent("\\.catch\\s*\\(\\s*(\\(\\s*\\w*\\s*\\)|\\w+)\\s*=>\\s*(\\{\\s*\\}|null|undefined)\\s*\\)");
        const std::regex silent_stmt("^(pass|\\.\\.\\.|continue|return|return None|nil)?$");

        const auto files = health::scan(f);
        if (files.empty()) throw std::runtime_error("no files matched roots and extensions");
        size_t handlers = 0, silent = 0, broad = 0;
        for (const auto& file : files) {
            const auto& L = file.lines;
            for (size_t i = 0; i < L.size(); ++i) {
                const std::string t = health::trim(L[i]);
                if (t.empty() || health::is_comment(file, t)) continue;
                const std::string where = file.rel + ":" + std::to_string(i + 1) + ": ";
                std::smatch m;
                bool is_handler = false, is_silent = false, is_broad = false;
                if (file.ext == ".py" && std::regex_search(L[i], m, py_handler)) {
                    is_handler = true;
                    is_broad = std::regex_search(L[i], py_broad);
                    const size_t indent = m[1].length();
                    std::string inline_body = health::trim(m[3].str());
                    bool explained = has_comment(inline_body), only_silent = true;
                    if (!inline_body.empty() && inline_body[0] != '#') {
                        only_silent = std::regex_match(inline_body, silent_stmt);
                    } else {
                        for (size_t j = i + 1; j < L.size(); ++j) {
                            const std::string b = health::trim(L[j]);
                            if (b.empty()) continue;
                            if (indent_of(L[j]) <= indent) break;
                            if (b[0] == '#' || has_comment(b)) { explained = true; continue; }
                            only_silent = only_silent && std::regex_match(b, silent_stmt);
                        }
                    }
                    is_silent = only_silent && !explained;
                } else if (std::regex_search(L[i], m, c_handler) || std::regex_search(L[i], m, go_handler)) {
                    is_handler = true;
                    const bool go = m.size() == 2;
                    is_broad = !go && health::trim(m[1].str()) == "...";
                    std::string rest = health::trim(m[m.size() - 1].str());
                    bool explained = has_comment(rest), empty = true;
                    if (rest.rfind("}", 0) != 0) {
                        if (!rest.empty() && !explained) empty = false;
                        for (size_t j = i + 1; empty && j < L.size(); ++j) {
                            const std::string b = health::trim(L[j]);
                            if (b.empty()) continue;
                            if (b[0] == '}') break;
                            if (b.rfind("//", 0) == 0 || b.rfind("/*", 0) == 0 || b[0] == '*') { explained = true; continue; }
                            empty = false;
                        }
                    }
                    is_silent = empty && !explained;
                } else if (file.ext == ".rb" && std::regex_search(L[i], m, rb_handler)) {
                    is_handler = true;
                    const std::string what = health::trim(m[1].str());
                    is_broad = what.empty() || what.rfind("Exception", 0) == 0 || what.rfind("=>", 0) == 0;
                    std::string next;
                    for (size_t j = i + 1; j < L.size() && next.empty(); ++j) next = health::trim(L[j]);
                    is_silent = !has_comment(L[i]) && (what == "nil" || next == "end" || next.rfind("rescue", 0) == 0);
                } else if (std::regex_search(L[i], js_silent)) {
                    is_handler = is_silent = true;
                }
                if (!is_handler) continue;
                ++handlers;
                if (is_silent) {
                    ++silent;
                    r.finding(where + "silent handler: " + health::excerpt(L[i]));
                } else if (is_broad) {
                    ++broad;
                    r.finding(where + "broad handler: " + health::excerpt(L[i]));
                }
            }
        }
        r.count("error_files_scanned", files.size());
        r.count("error_handlers", handlers);
        r.count("silent_handlers", silent);
        r.count("broad_handlers", broad);
        r.value("error_handling_score", handlers ? 100.0 * (handlers - silent - 0.5 * broad) / handlers : 100.0);
    });
}
