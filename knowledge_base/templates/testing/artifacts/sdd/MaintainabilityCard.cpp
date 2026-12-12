// @Card: measure_maintainability
// @Situation Default
// @Facts maintainability.facts
// @Results maintainability_score >= min_score

// Measures how maintainable the codebase is across two dimensions:
//   complexity     cyclomatic branching points per function beyond max_complexity;
//                  complexity_health = max(0, 1 - excess_complexity / total_complexity)
//   duplication    repeated normalized blocks of duplicate_window_lines code lines;
//                  duplication_health = max(0, 1 - duplicate_lines * duplication_penalty / code_lines)
// maintainability_score is the weighted mean of both (0-100), weighted by
// weight_complexity and weight_duplication.

#include "sdd_health.h"

namespace {

constexpr size_t kDefaultWindow = 6;
constexpr size_t kMinNormalizedChars = 12;
constexpr double kFullScore = 100.0;
constexpr double kDefaultWeightComplexity = 1.0;
constexpr double kDefaultWeightDuplication = 1.0;
constexpr double kDefaultDupPenalty = 5.0;

std::string normalize_code(const std::string& line, const std::string& ext) {
    const std::string code = health::strip_comment(health::strip_strings(line), ext);
    std::string out;
    bool space = false;
    for (unsigned char c : code) {
        if (std::isspace(c)) {
            space = true;
        } else {
            if (space && !out.empty()) out += ' ';
            out += static_cast<char>(c);
            space = false;
        }
    }
    return out;
}

bool is_boilerplate_line(const std::string& norm) {
    if (norm.size() < kMinNormalizedChars) return true;
    if (norm.rfind("#include", 0) == 0 || norm.rfind("import ", 0) == 0 || norm.rfind("from ", 0) == 0 ||
        norm.rfind("using ", 0) == 0 || norm.rfind("package ", 0) == 0 || norm.rfind("namespace ", 0) == 0) {
        return true;
    }
    return false;
}

size_t count_branches(const std::string& code, const std::string& ext) {
    static const std::regex kw_re("\\b(if|elif|for|while|case|catch|except|rescue)\\b");
    static const std::regex py_logic_re("\\b(and|or)\\b");
    size_t n = 0;
    for (auto it = std::sregex_iterator(code.begin(), code.end(), kw_re); it != std::sregex_iterator(); ++it) ++n;
    if (ext == ".py" || ext == ".rb") {
        for (auto it = std::sregex_iterator(code.begin(), code.end(), py_logic_re);
             it != std::sregex_iterator(); ++it) ++n;
        return n;
    }
    for (size_t i = 0; i < code.size(); ++i) {
        if (i + 1 < code.size() && ((code[i] == '&' && code[i + 1] == '&') || (code[i] == '|' && code[i + 1] == '|'))) {
            ++n;
            ++i;
        } else if (code[i] == '?') {
            const bool nullish = i + 1 < code.size() && (code[i + 1] == '.' || code[i + 1] == '?');
            if (!nullish) ++n;
        }
    }
    return n;
}

struct NormLine {
    size_t file_index;
    size_t line_no;
    std::string text;
};

struct FindingItem {
    size_t severity;
    std::string text;
};

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_maintainability", "maintainability.facts",
                            [](const health::Facts& f, health::Report& r) {
        const size_t max_complexity = static_cast<size_t>(f.number("max_complexity"));
        const size_t window = static_cast<size_t>(f.number("duplicate_window_lines", kDefaultWindow));
        const double weight_cx = f.number("weight_complexity", kDefaultWeightComplexity);
        const double weight_dup = f.number("weight_duplication", kDefaultWeightDuplication);
        const double dup_penalty = f.number("duplication_penalty", kDefaultDupPenalty);
        if (max_complexity == 0 || window < 2 || weight_cx + weight_dup <= 0) {
            throw std::runtime_error("invalid maintainability parameters in facts");
        }

        const auto files = health::scan(f);
        if (files.empty()) throw std::runtime_error("no files matched roots and extensions");

        size_t functions = 0, complex_fns = 0, max_cx = 0, total_cx = 0, excess_cx = 0;
        std::vector<FindingItem> findings;

        for (const auto& file : files) {
            for (const auto& fn : health::extract_functions(file)) {
                ++functions;
                size_t cx = 1;
                health::BlockTracker tracker(file.ext);
                const size_t start_idx = fn.start_line > 0 ? fn.start_line - 1 : 0;
                const size_t end_idx = std::min(fn.end_line, file.lines.size());
                for (size_t i = start_idx; i < end_idx; ++i) {
                    if (tracker.consume(file.lines[i])) continue;
                    const std::string t = health::trim(file.lines[i]);
                    if (t.empty() || health::is_comment(file, t)) continue;
                    const std::string code = health::strip_comment(health::strip_strings(file.lines[i]), file.ext);
                    cx += count_branches(code, file.ext);
                }
                total_cx += cx;
                max_cx = std::max(max_cx, cx);
                if (cx > max_complexity) {
                    const size_t extra = cx - max_complexity;
                    ++complex_fns;
                    excess_cx += extra;
                    findings.push_back({extra * 10, file.rel + ":" + std::to_string(fn.start_line) + ": " +
                                                        fn.name + "() complexity " + std::to_string(cx) +
                                                        " (max " + std::to_string(max_complexity) + ")"});
                }
            }
        }

        // Collect normalized code lines per file for duplicate block detection.
        std::vector<std::vector<NormLine>> per_file(files.size());
        for (size_t fi = 0; fi < files.size(); ++fi) {
            health::BlockTracker tracker(files[fi].ext);
            for (size_t li = 0; li < files[fi].lines.size(); ++li) {
                if (tracker.consume(files[fi].lines[li])) continue;
                const std::string t = health::trim(files[fi].lines[li]);
                if (t.empty() || health::is_comment(files[fi], t)) continue;
                const std::string norm = normalize_code(files[fi].lines[li], files[fi].ext);
                if (is_boilerplate_line(norm)) continue;
                per_file[fi].push_back({fi, li + 1, norm});
            }
        }

        std::map<std::string, std::pair<size_t, size_t>> seen;
        std::set<std::pair<size_t, size_t>> dup_line_set;
        size_t duplicate_blocks = 0;
        for (size_t fi = 0; fi < files.size(); ++fi) {
            const auto& nl = per_file[fi];
            if (nl.size() < window) continue;
            bool in_dup = false;
            for (size_t i = 0; i + window <= nl.size(); ++i) {
                std::string block;
                for (size_t k = 0; k < window; ++k) block += nl[i + k].text + "\n";
                auto it = seen.find(block);
                if (it == seen.end()) {
                    seen.emplace(std::move(block), std::make_pair(fi, nl[i].line_no));
                    in_dup = false;
                    continue;
                }
                for (size_t k = 0; k < window; ++k) dup_line_set.insert({fi, nl[i + k].line_no});
                if (!in_dup) {
                    ++duplicate_blocks;
                    findings.push_back({window, files[fi].rel + ":" + std::to_string(nl[i].line_no) +
                                                    ": duplicate block (" + std::to_string(window) +
                                                    "+ lines, also at " + files[it->second.first].rel + ":" +
                                                    std::to_string(it->second.second) + ")"});
                    in_dup = true;
                }
            }
        }

        std::sort(findings.begin(), findings.end(),
                  [](const FindingItem& a, const FindingItem& b) { return a.severity > b.severity; });
        for (const auto& item : findings) r.finding(item.text);

        const size_t lines = health::code_lines(files);
        const size_t dup_lines = dup_line_set.size();
        const double cx_health = total_cx ? std::max(0.0, 1.0 - static_cast<double>(excess_cx) /
                                                                    static_cast<double>(total_cx))
                                          : 1.0;
        const double dup_health = lines ? std::max(0.0, 1.0 - static_cast<double>(dup_lines) * dup_penalty /
                                                                  static_cast<double>(lines))
                                        : 1.0;
        const double score = kFullScore * (weight_cx * cx_health + weight_dup * dup_health) /
                             (weight_cx + weight_dup);

        r.count("maintainability_files_scanned", files.size());
        r.count("maintainability_lines_of_code", lines);
        r.count("maintainability_functions", functions);
        r.count("complex_functions", complex_fns);
        r.count("max_complexity", max_cx);
        r.value("mean_complexity", functions ? static_cast<double>(total_cx) / functions : 0.0);
        r.count("excess_complexity", excess_cx);
        r.count("duplicate_blocks", duplicate_blocks);
        r.count("duplicate_lines", dup_lines);
        r.value("maintainability_score", score);
    });
}
