// @Card: measure_placeholders
// @Situation Default
// @Facts placeholders.facts
// @Results placeholder_score >= min_score

// Measures markers of unfinished work left in code: the marker words (whole
// words, case-sensitive) and phrases (case-insensitive) listed in the facts.
// A line counts once. The score falls with the number of marked lines per 1000
// lines of code, from 100 at full_score_density to 0 at zero_score_density.

#include "sdd_health.h"

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_placeholders", "placeholders.facts",
                            [](const health::Facts& f, health::Report& r) {
        const auto markers = f.list("markers");
        const auto phrases = f.list("phrases", '|');
        if (markers.empty() && phrases.empty()) throw std::runtime_error("facts list no markers or phrases");
        std::string alternatives;
        for (const auto& m : markers) alternatives += (alternatives.empty() ? "" : "|") + m;
        const std::regex marker_re(alternatives.empty() ? "$^" : "(^|[^A-Za-z0-9_])(" + alternatives + ")($|[^A-Za-z0-9_])");
        std::vector<std::string> lower_phrases;
        for (auto p : phrases) {
            std::transform(p.begin(), p.end(), p.begin(), ::tolower);
            lower_phrases.push_back(p);
        }

        const auto files = health::scan(f);
        if (files.empty()) throw std::runtime_error("no files matched roots and extensions");
        size_t count = 0;
        std::set<std::string> marked_files;
        for (const auto& file : files) {
            for (size_t i = 0; i < file.lines.size(); ++i) {
                const std::string& line = file.lines[i];
                bool hit = std::regex_search(line, marker_re);
                if (!hit && !lower_phrases.empty()) {
                    std::string lower = line;
                    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                    for (const auto& p : lower_phrases) hit = hit || lower.find(p) != std::string::npos;
                }
                if (!hit) continue;
                ++count;
                marked_files.insert(file.rel);
                r.finding(file.rel + ":" + std::to_string(i + 1) + ": " + health::excerpt(line));
            }
        }
        const size_t lines = health::code_lines(files);
        r.count("placeholder_files_scanned", files.size());
        r.count("placeholder_lines_of_code", lines);
        r.count("placeholder_count", count);
        r.count("placeholder_files", marked_files.size());
        r.value("placeholder_density_per_kloc", lines ? count * 1000.0 / lines : 0.0);
        r.value("placeholder_score", health::density_score(count, lines, f.number("full_score_density"),
                                                            f.number("zero_score_density")));
    });
}
