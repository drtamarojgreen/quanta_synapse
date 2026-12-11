// @Card: measure_hardcoded_values
// @Situation Default
// @Facts hardcoded_values.facts
// @Results hardcoded_values_score >= min_score
// @Results hardcoded_credentials <= max_credentials

// Measures values written into code instead of configuration or named
// constants, by category:
//   credentials    password/secret/key/token assignments, private key blocks
//   urls           http(s) URLs
//   ips            IPv4 addresses
//   paths          absolute user or system paths in string literals
//   ports          port numbers assigned, or appended to localhost or an IPv4 address
//   magic_numbers  numeric literals outside constant definitions, other than
//                  allowed_numbers; a value labelled by a quoted key in a data
//                  record ("priority": 9) is named, not magic; Python
//                  docstrings are documentation and C++ raw string literals
//                  (R"(...)") are embedded text such as CSS or scripts
// Comment lines are skipped; a finding whose text contains one of the allowed
// substrings is not counted. Each category has a weight; the score falls with
// the weighted findings per 1000 lines of code.

#include "sdd_health.h"

namespace {

struct Category {
    std::string name;
    std::regex pattern;
};

// Removes string literal contents so numbers inside strings are not counted.
std::string strip_strings(const std::string& line) {
    std::string out;
    char quote = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) { quote = 0; out += c; }
            continue;
        }
        if (c == '"' || c == '\'') quote = c;
        out += c;
    }
    return out;
}

// Cuts a trailing comment (after removing strings, so quoted # and // stay).
std::string strip_comment(const std::string& code, const std::string& ext) {
    size_t cut = code.find("//");
    if (ext == ".py" || ext == ".sh" || ext == ".rb" || ext == ".pl" || ext == "Makefile") cut = code.find(" #");
    if (ext == ".sql" || ext == ".tissql") cut = code.find("--");
    return cut == std::string::npos ? code : code.substr(0, cut);
}

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_hardcoded_values", "hardcoded_values.facts",
                            [](const health::Facts& f, health::Report& r) {
        const auto icase = std::regex::ECMAScript | std::regex::icase;
        const std::vector<Category> categories = {
            {"credentials", std::regex("(password|passwd|secret|api_?key|access_?key|private_?key|auth_?token|token)"
                                       "[A-Za-z0-9_]*[\"']?\\s*[:=]\\s*[\"'][^\"'\\s$%{<][^\"'\\s]{3,}[\"']|-----BEGIN [A-Z ]*PRIVATE KEY", icase)},
            {"urls", std::regex("https?://[A-Za-z0-9-]+(\\.[A-Za-z0-9-]+)*", icase)},
            {"ips", std::regex("(^|[^0-9.])([0-9]{1,3}\\.){3}[0-9]{1,3}($|[^0-9.])")},
            {"paths", std::regex("[\"'](/(home|root|Users|tmp|var|etc|opt|usr|srv|mnt)/|[A-Za-z]:\\\\)")},
            {"ports", std::regex("(\\bport[A-Za-z_]*\\s*[:=]\\s*[0-9]{2,5}\\b|(localhost|([0-9]{1,3}\\.){3}[0-9]{1,3}):[0-9]{2,5}\\b)", icase)},
        };
        const std::regex keyed_re("[\"']\\s*:\\s*$");
        const std::regex number_re("(^|[^A-Za-z0-9_.])(-?(0[xX][0-9A-Fa-f]+|[0-9]+(\\.[0-9]+)?))(?![A-Za-z0-9_.])");
        const std::regex constant_re(f.get("constant_pattern",
            "^\\s*([A-Z][A-Z0-9_]*\\s*(:[^=]*)?=|#\\s*define\\b|(static\\s+)?(inline\\s+)?(const|constexpr|final|enum)\\b)"));
        const auto allowed = f.list("allowed", '|');
        const auto allowed_numbers_list = f.list("allowed_numbers");
        const std::set<std::string> allowed_numbers(allowed_numbers_list.begin(), allowed_numbers_list.end());
        std::map<std::string, double> weight;
        std::map<std::string, size_t> counts;
        for (const auto& c : categories) weight[c.name] = f.number("weight_" + c.name);
        weight["magic_numbers"] = f.number("weight_magic_numbers");

        auto is_allowed = [&](const std::string& text) {
            for (const auto& a : allowed)
                if (text.find(a) != std::string::npos) return true;
            return false;
        };
        const auto files = health::scan(f);
        if (files.empty()) throw std::runtime_error("no files matched roots and extensions");
        double weighted = 0;
        const std::regex raw_open("R\"([^ ()\\\\]{0,16})\\(");
        for (const auto& file : files) {
            bool in_docstring = false;
            std::string raw_close;  // ")delim\"" while inside a C++ raw string literal
            const bool cpp_file = (file.ext == ".cpp" || file.ext == ".cc" || file.ext == ".h" ||
                                               file.ext == ".hpp" || file.ext == ".cxx");
            for (size_t i = 0; i < file.lines.size(); ++i) {
                const std::string& line = file.lines[i];
                const std::string t = health::trim(line);
                // Python docstrings: lines inside or opening/closing a triple-quoted string.
                bool docstring_line = in_docstring;
                if (file.ext == ".py") {
                    size_t quotes = 0;
                    for (const char* tq : {"\"\"\"", "\'\'\'"})
                        for (size_t p = line.find(tq); p != std::string::npos; p = line.find(tq, p + 3)) ++quotes;
                    docstring_line = docstring_line || quotes > 0;
                    if (quotes % 2 == 1) in_docstring = !in_docstring;
                }
                if (cpp_file) {
                    if (!raw_close.empty()) {
                        docstring_line = true;
                        if (line.find(raw_close) != std::string::npos) raw_close.clear();
                    } else {
                        std::smatch rm;
                        if (std::regex_search(line, rm, raw_open)) {
                            const std::string close = ")" + rm[1].str() + "\"";
                            if (line.find(close, static_cast<size_t>(rm.position(0) + rm.length(0))) == std::string::npos) {
                                raw_close = close;  // the literal continues on the next lines
                                docstring_line = true;
                            }
                        }
                    }
                }
                if (t.empty() || health::is_comment(file, t)) continue;
                const std::string where = file.rel + ":" + std::to_string(i + 1) + ": ";
                for (const auto& c : categories) {
                    std::smatch m;
                    if (!std::regex_search(line, m, c.pattern) || is_allowed(m.str(0)) || is_allowed(line)) continue;
                    ++counts[c.name];
                    weighted += weight[c.name];
                    r.finding(where + c.name + ": " + health::excerpt(line));
                }
                if (weight["magic_numbers"] <= 0 || docstring_line || std::regex_search(line, constant_re)) continue;
                const std::string code = strip_comment(strip_strings(line), file.ext);
                for (auto it = std::sregex_iterator(code.begin(), code.end(), number_re); it != std::sregex_iterator(); ++it) {
                    const std::string n = (*it)[2].str();
                    if (allowed_numbers.count(n)) continue;
                    const std::string before = code.substr(0, it->position(2));
                    if (std::regex_search(before, keyed_re)) continue;  // "key": value in a data record
                    ++counts["magic_numbers"];
                    weighted += weight["magic_numbers"];
                    r.finding(where + "magic number " + n + ": " + health::excerpt(line));
                }
            }
        }
        const size_t lines = health::code_lines(files);
        r.count("hardcoded_files_scanned", files.size());
        r.count("hardcoded_lines_of_code", lines);
        for (const auto& c : categories) r.count("hardcoded_" + c.name, counts[c.name]);
        r.count("hardcoded_magic_numbers", counts["magic_numbers"]);
        r.value("hardcoded_weighted_density_per_kloc", lines ? weighted * 1000.0 / lines : 0.0);
        r.value("hardcoded_values_score", health::density_score(weighted, lines, f.number("full_score_density"),
                                                                 f.number("zero_score_density")));
    });
}
