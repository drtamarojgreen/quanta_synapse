// @Card: measure_project_structure
// @Situation Default
// @Facts project_structure.facts
// @Is python3_available == true
// @Results structure_consistency_score >= min_score
// @Results dependency_violations <= max_dependency_violations
// @Results dependency_check_detection_rate >= min_detection_rate

// quanta_synapse requirements from sdd_restrictions.md sections 1 and 3:
//   dependencies   the Python package imports only the standard library and
//                  the C++ interface only standard, POSIX and project headers
//                  (support/static_checks.py; each violation is one import)
//   consistency    generated templates are current (their generators' --check),
//                  every installable template passes the loader's validation,
//                  and this suite's shared tooling equals the knowledge base
//                  artifacts it is installed from
// structure_consistency_score is the share of generators, templates and
// tooling files that are consistent. The dependency checks are self-tested:
// support/selftest_static_checks.sh plants one violation per check.

#include "sdd_health.h"

#include <array>
#include <cstdio>
#include <sys/wait.h>

namespace {

struct Output {
    int status;
    std::vector<std::string> lines;
};

Output run(const std::string& command) {
    std::array<char, 4096> buf{};
    Output out{-1, {}};
    FILE* pipe = popen((command + " 2>&1").c_str(), "r");
    if (!pipe) throw std::runtime_error("cannot run " + command);
    std::string text;
    while (fgets(buf.data(), buf.size(), pipe)) text += buf.data();
    const int status = pclose(pipe);
    out.status = (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line))
        if (!health::trim(line).empty()) out.lines.push_back(line);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_project_structure", "project_structure.facts",
                            [](const health::Facts& f, health::Report& r) {
        const std::string repo = health::fs::absolute(f.get("repo_root", "../../..")).lexically_normal().string();

        size_t violations = 0;
        for (const auto& check : f.list("dependency_checks")) {
            Output o = run("python3 support/static_checks.py " + check + " " + repo);
            if (o.status == 0) continue;
            violations += o.lines.size();
            for (const auto& l : o.lines) r.finding(check + ": " + l);
        }
        Output self = run("support/selftest_static_checks.sh");
        size_t detected = 0, planted = 0;
        for (const auto& l : self.lines) {
            if (l.rfind("check ", 0) != 0) continue;
            ++planted;
            if (l.find(" detected:") != std::string::npos) ++detected;
            else r.finding("self-test: " + l);
        }

        size_t items = 0, inconsistent = 0, stale = 0, invalid = 0, out_of_sync = 0;
        for (const auto& gen : f.list("generators")) {
            ++items;
            if (run("python3 " + repo + "/" + gen + " --check").status != 0) {
                ++stale;
                r.finding("stale generated output: " + gen + " --check fails");
            }
        }
        Output templates = run("find " + repo + "/" + f.get("templates_dir") + " -name '*.tissql' | sort");
        for (const auto& t : templates.lines) {
            ++items;
            if (run("cd " + repo + "/python && python3 -m quanta_synapse.knowledge_base load-sql '" + t +
                    "' --dry-run").status != 0) {
                ++invalid;
                r.finding("invalid template: " + t);
            }
        }
        const std::string artifacts = repo + "/" + f.get("tooling_source");
        for (const auto& pair : f.list("tooling_files")) {
            const size_t colon = pair.find(':');
            if (colon == std::string::npos) throw std::runtime_error("tooling_files entry without ':' " + pair);
            ++items;
            const std::string src = artifacts + "/" + pair.substr(0, colon), dst = pair.substr(colon + 1);
            if (run("cmp -s '" + src + "' '" + dst + "'").status != 0) {
                ++out_of_sync;
                r.finding("tooling differs from the knowledge base artifact: " + dst + " (sdd-init . --update)");
            }
        }
        inconsistent = stale + invalid + out_of_sync;
        if (templates.lines.empty()) throw std::runtime_error("no templates found in " + f.get("templates_dir"));

        r.count("dependency_violations", violations);
        r.count("dependency_checks_planted", planted);
        r.count("dependency_checks_detected", detected);
        // A rate, not a _score: it checks the checker and is not part of the codebase's health.
        r.value("dependency_check_detection_rate", planted ? 100.0 * detected / planted : 0.0);
        r.count("generators_stale", stale);
        r.count("templates_checked", templates.lines.size());
        r.count("templates_invalid", invalid);
        r.count("tooling_files_out_of_sync", out_of_sync);
        r.value("structure_consistency_score", items ? 100.0 * (items - inconsistent) / items : 0.0);
    });
}
