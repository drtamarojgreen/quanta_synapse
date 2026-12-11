// @Card: measure_source_length
// @Situation Default
// @Facts source_length.facts
// @Results source_length_score >= min_score
// @Results longest_file_lines <= hard_max_lines

// Measures how much code lives in over-long source files. Every line beyond
// max_lines in a file is an excess line; the score is the share of lines that
// are not excess (100 when no file is longer than max_lines). hard_max_lines
// is the length no single file may exceed.

#include "sdd_health.h"

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_source_length", "source_length.facts",
                            [](const health::Facts& f, health::Report& r) {
        const double max_lines = f.number("max_lines");
        if (max_lines <= 0) throw std::runtime_error("max_lines must be positive");
        const auto files = health::scan(f);
        if (files.empty()) throw std::runtime_error("no files matched roots and extensions");
        std::vector<std::pair<size_t, std::string>> lengths;
        size_t total = 0, excess = 0, over = 0, longest = 0;
        for (const auto& file : files) {
            const size_t n = file.lines.size();
            total += n;
            longest = std::max(longest, n);
            lengths.emplace_back(n, file.rel);
            if (n > max_lines) {
                ++over;
                excess += n - static_cast<size_t>(max_lines);
            }
        }
        std::sort(lengths.rbegin(), lengths.rend());
        for (const auto& [n, rel] : lengths)
            if (n > max_lines) r.finding(rel + ": " + std::to_string(n) + " lines");
        r.count("source_files_scanned", files.size());
        r.count("source_total_lines", total);
        r.count("files_over_max_lines", over);
        r.count("longest_file_lines", longest);
        r.value("mean_file_lines", static_cast<double>(total) / files.size());
        r.count("excess_lines", excess);
        r.value("source_length_score", total ? 100.0 * (1.0 - static_cast<double>(excess) / total) : 100.0);
    });
}
