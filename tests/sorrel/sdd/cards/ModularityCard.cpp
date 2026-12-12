// @Card: measure_modularity
// @Situation Default
// @Facts modularity.facts
// @Results modularity_score >= min_score
// @Results longest_function_lines <= hard_max_function_lines

// Measures how modular the codebase is by scoring function length and
// parameter count across source files. Every line of a function beyond
// max_function_lines is an excess line, and every parameter beyond
// max_parameters adds param_penalty_lines of effective excess. The score is
// the share of function lines that are not excess (100 when every function
// stays within both limits).

#include "sdd_health.h"

namespace {

constexpr double kFullScore = 100.0;
constexpr double kDefaultParamPenalty = 15.0;

struct FindingItem {
    size_t severity;
    std::string text;
};

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_modularity", "modularity.facts",
                            [](const health::Facts& f, health::Report& r) {
        const size_t max_fn_lines = static_cast<size_t>(f.number("max_function_lines"));
        const size_t max_params = static_cast<size_t>(f.number("max_parameters"));
        const double param_penalty = f.number("param_penalty_lines", kDefaultParamPenalty);
        if (max_fn_lines == 0) throw std::runtime_error("max_function_lines must be positive");

        const auto files = health::scan(f);
        if (files.empty()) throw std::runtime_error("no files matched roots and extensions");

        size_t functions = 0, total_fn_lines = 0, longest_fn = 0, max_params_seen = 0;
        size_t over_lines = 0, over_params = 0, excess_lines = 0, excess_params = 0;
        std::vector<FindingItem> items;

        for (const auto& file : files) {
            for (const auto& fn : health::extract_functions(file)) {
                ++functions;
                total_fn_lines += fn.body_lines;
                longest_fn = std::max(longest_fn, fn.body_lines);
                max_params_seen = std::max(max_params_seen, fn.params);
                const std::string where = file.rel + ":" + std::to_string(fn.start_line) + ": " + fn.name + "()";
                if (fn.body_lines > max_fn_lines) {
                    const size_t extra = fn.body_lines - max_fn_lines;
                    ++over_lines;
                    excess_lines += extra;
                    items.push_back({extra, where + " is " + std::to_string(fn.body_lines) +
                                                " lines (max " + std::to_string(max_fn_lines) + ")"});
                }
                if (fn.params > max_params) {
                    const size_t extra = fn.params - max_params;
                    ++over_params;
                    excess_params += extra;
                    items.push_back({extra * static_cast<size_t>(param_penalty),
                                     where + " takes " + std::to_string(fn.params) +
                                         " parameters (max " + std::to_string(max_params) + ")"});
                }
            }
        }

        std::sort(items.begin(), items.end(),
                  [](const FindingItem& a, const FindingItem& b) { return a.severity > b.severity; });
        for (const auto& item : items) r.finding(item.text);

        const double effective_excess = static_cast<double>(excess_lines) +
                                        static_cast<double>(excess_params) * param_penalty;
        const double score = total_fn_lines
                                 ? std::max(0.0, kFullScore * (1.0 - effective_excess /
                                                                         static_cast<double>(total_fn_lines)))
                                 : kFullScore;

        r.count("modularity_files_scanned", files.size());
        r.count("functions_scanned", functions);
        r.count("functions_over_max_lines", over_lines);
        r.count("longest_function_lines", longest_fn);
        r.value("mean_function_lines", functions ? static_cast<double>(total_fn_lines) / functions : 0.0);
        r.count("excess_function_lines", excess_lines);
        r.count("functions_over_max_params", over_params);
        r.count("max_function_params", max_params_seen);
        r.value("modularity_score", score);
    });
}
