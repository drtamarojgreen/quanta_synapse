// @Card: measure_legibility
// @Situation Default
// @Facts legibility.facts
// @Results legibility_score >= min_score

// Measures how legible and scannable the codebase is across three properties:
//   long_lines          lines exceeding max_line_length columns (excluding URLs
//                       and multi-line docstrings / raw strings)
//   deep_nesting        code lines nested deeper than max_nesting_depth levels
//                       inside functions (indent steps for Python, brace depth
//                       for brace languages)
//   packed_statements   code lines packing multiple statements separated by ';'
//                       on a single line (outside for(...) headers and strings)
// Each category has a weight; legibility_score falls with weighted findings per
// 1000 lines of code between full_score_density and zero_score_density.

#include "sdd_health.h"

namespace {

constexpr unsigned char kUtf8Mask = 0xC0;
constexpr unsigned char kUtf8Cont = 0x80;
constexpr size_t kDefaultTabWidth = 4;
constexpr size_t kDefaultIndentStep = 4;

size_t line_columns(const std::string& line, size_t tab_width) {
    size_t cols = 0;
    for (unsigned char c : line) {
        if (c == '\r') continue;
        if (c == '\t') cols += tab_width;
        else if ((c & kUtf8Mask) != kUtf8Cont) ++cols;
    }
    return cols;
}

bool has_url(const std::string& line) {
    return line.find("http://") != std::string::npos || line.find("https://") != std::string::npos;
}

bool is_packed_statements(const std::string& code, const std::string& ext) {
    if (ext == ".sh" || ext == ".bash") return false;
    static const std::regex for_hdr("\\bfor\\s*\\(");
    if (std::regex_search(code, for_hdr)) return false;
    static const std::regex simple_case("^\\s*(case\\b[^:]*|default)\\s*:[^;]*;\\s*(break|continue|return\\b[^;]*)\\s*;\\s*$");
    if (std::regex_match(code, simple_case)) return false;
    const bool optional_semi = (ext == ".py" || ext == ".rb" || ext == ".go" || ext == ".swift" || ext == ".kt");
    std::map<int, size_t> semis_at_depth;
    int parens = 0, braces = 0;
    for (size_t i = 0; i < code.size(); ++i) {
        char c = code[i];
        if (c == '(') ++parens;
        else if (c == ')' && parens > 0) --parens;
        else if (c == '{') ++braces;
        else if (c == '}' && braces > 0) --braces;
        else if (c == ';' && parens == 0) {
            if (optional_semi && !health::trim(code.substr(i + 1)).empty()) return true;
            if (++semis_at_depth[braces] >= 2) return true;
        }
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_legibility", "legibility.facts",
                            [](const health::Facts& f, health::Report& r) {
        const size_t max_len = static_cast<size_t>(f.number("max_line_length"));
        const size_t max_depth = static_cast<size_t>(f.number("max_nesting_depth"));
        const size_t tab_width = static_cast<size_t>(f.number("tab_width", kDefaultTabWidth));
        const size_t indent_step = static_cast<size_t>(f.number("indent_step", kDefaultIndentStep));
        const double w_long = f.number("weight_long_lines");
        const double w_nest = f.number("weight_deep_nesting");
        const double w_packed = f.number("weight_packed_statements");
        if (max_len == 0 || indent_step == 0) {
            throw std::runtime_error("max_line_length and indent_step must be positive");
        }

        const auto files = health::scan(f);
        if (files.empty()) throw std::runtime_error("no files matched roots and extensions");

        size_t long_lines = 0, max_len_seen = 0, deep_lines = 0, max_depth_seen = 0, packed_lines = 0;
        for (const auto& file : files) {
            // 1. Line length & packed statements across the file.
            health::BlockTracker tracker(file.ext);
            for (size_t i = 0; i < file.lines.size(); ++i) {
                const std::string& line = file.lines[i];
                const bool in_literal = tracker.consume(line);
                if (in_literal) continue;
                const std::string t = health::trim(line);
                if (t.empty()) continue;
                const std::string where = file.rel + ":" + std::to_string(i + 1) + ": ";
                const size_t cols = line_columns(line, tab_width);
                if (!has_url(line)) {
                    max_len_seen = std::max(max_len_seen, cols);
                    if (cols > max_len) {
                        ++long_lines;
                        r.finding(where + "long line (" + std::to_string(cols) + " > " +
                                  std::to_string(max_len) + "): " + health::excerpt(line));
                    }
                }
                if (health::is_comment(file, t)) continue;
                const std::string code = health::strip_comment(health::strip_strings(line), file.ext);
                if (w_packed > 0 && is_packed_statements(code, file.ext)) {
                    ++packed_lines;
                    r.finding(where + "packed statements: " + health::excerpt(line));
                }
            }

            // 2. Nesting depth measured inside each function (fair across namespaces/classes).
            for (const auto& fn : health::extract_functions(file)) {
                const size_t start_idx = fn.start_line > 0 ? fn.start_line - 1 : 0;
                const size_t end_idx = std::min(fn.end_line, file.lines.size());
                health::BlockTracker inner(file.ext);
                if (health::is_indent_lang(file.ext)) {
                    const size_t base_indent = health::indent_width_of(file.lines[start_idx], tab_width);
                    int bracket_depth = 0;
                    for (size_t i = start_idx; i < end_idx; ++i) {
                        const bool in_lit = inner.consume(file.lines[i]);
                        const std::string t = health::trim(file.lines[i]);
                        const std::string code = (in_lit || t.empty() || health::is_comment(file, t))
                                                     ? ""
                                                     : health::strip_comment(health::strip_strings(file.lines[i]), file.ext);
                        if (i > start_idx && !in_lit && !t.empty() && !health::is_comment(file, t) && bracket_depth == 0) {
                            const size_t ind = health::indent_width_of(file.lines[i], tab_width);
                            if (ind > base_indent) {
                                const size_t depth = (ind - base_indent) / indent_step;
                                const size_t block_depth = depth > 0 ? depth - 1 : 0;  // body itself is depth 0
                                max_depth_seen = std::max(max_depth_seen, block_depth);
                                if (block_depth > max_depth) {
                                    ++deep_lines;
                                    r.finding(file.rel + ":" + std::to_string(i + 1) + ": nesting depth " +
                                              std::to_string(block_depth) + " in " + fn.name + "(): " +
                                              health::excerpt(file.lines[i]));
                                }
                            }
                        }
                        for (char c : code) {
                            if (c == '(' || c == '[' || c == '{') ++bracket_depth;
                            else if ((c == ')' || c == ']' || c == '}') && bracket_depth > 0) --bracket_depth;
                        }
                    }
                } else {
                    int brace_depth = 0;
                    bool entered = false;
                    for (size_t i = start_idx; i < end_idx; ++i) {
                        if (inner.consume(file.lines[i])) continue;
                        const std::string t = health::trim(file.lines[i]);
                        if (t.empty() || health::is_comment(file, t)) continue;
                        const std::string code = health::strip_comment(health::strip_strings(file.lines[i]), file.ext);
                        int leading_closes = 0;
                        for (char c : t) {
                            if (c == '}') ++leading_closes;
                            else break;
                        }
                        if (entered) {
                            const int eff = std::max(0, brace_depth - leading_closes - 1);
                            const size_t d = static_cast<size_t>(eff);
                            max_depth_seen = std::max(max_depth_seen, d);
                            if (d > max_depth) {
                                ++deep_lines;
                                r.finding(file.rel + ":" + std::to_string(i + 1) + ": nesting depth " +
                                          std::to_string(d) + " in " + fn.name + "(): " +
                                          health::excerpt(file.lines[i]));
                            }
                        }
                        for (char c : code) {
                            if (c == '{') { ++brace_depth; entered = true; }
                            else if (c == '}' && brace_depth > 0) --brace_depth;
                        }
                    }
                }
            }
        }

        const size_t lines = health::code_lines(files);
        const double weighted = static_cast<double>(long_lines) * w_long +
                                static_cast<double>(deep_lines) * w_nest +
                                static_cast<double>(packed_lines) * w_packed;

        r.count("legibility_files_scanned", files.size());
        r.count("legibility_lines_of_code", lines);
        r.count("long_lines", long_lines);
        r.count("max_line_length_seen", max_len_seen);
        r.count("deep_nesting_lines", deep_lines);
        r.count("max_nesting_depth_seen", max_depth_seen);
        r.count("packed_statement_lines", packed_lines);
        r.value("legibility_weighted_density_per_kloc", lines ? weighted * 1000.0 / lines : 0.0);
        r.value("legibility_score", health::density_score(weighted, lines, f.number("full_score_density"),
                                                          f.number("zero_score_density")));
    });
}
