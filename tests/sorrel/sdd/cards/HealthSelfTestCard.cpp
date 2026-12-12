// @Card: measure_health_card_detection
// @Situation Default
// @Facts health_selftest.facts
// @Results detection_score >= min_score
// @Results false_positives <= max_false_positives

// Measures whether the health cards detect what they claim to. It writes
// fixture files with a known number of planted findings into a temporary
// directory, runs each compiled health card on them (overriding repo_root,
// roots, extensions and exclude, keeping the project's other facts) and
// compares the counts reported with the planted counts. A clean fixture must
// produce no findings.
//
// Planted text is assembled from pieces at run time so this source never
// contains the findings itself.

#include "sdd_health.h"

#include <array>
#include <cstdio>
#include <unistd.h>

namespace {

struct Expectation {
    std::string key;
    size_t planted;
};

struct Fixture {
    std::string card;     // compiled card, relative to the sdd directory
    std::string name;     // card name (argv[1])
    std::string facts;    // facts file the card normally uses
    std::string extensions;
    std::map<std::string, std::string> files;  // name -> content
    std::vector<Expectation> expected;
};

std::map<std::string, std::string> parse(const std::string& output) {
    std::map<std::string, std::string> values;
    std::istringstream in(output);
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find(" = ");
        if (!line.empty() && line[0] != '#' && eq != std::string::npos)
            values[health::trim(line.substr(0, eq))] = health::trim(line.substr(eq + 3));
    }
    return values;
}

std::string run(const std::string& command) {
    std::array<char, 4096> buf{};
    std::string out;
    FILE* pipe = popen((command + " 2>&1").c_str(), "r");
    if (!pipe) throw std::runtime_error("cannot run " + command);
    while (fgets(buf.data(), buf.size(), pipe)) out += buf.data();
    pclose(pipe);
    return out;
}

std::string first_marker(const std::string& facts_file) {
    setenv("SDD_FACTS_FILE", facts_file.c_str(), 1);
    health::Facts facts("");
    auto markers = facts.list("markers");
    if (markers.empty()) throw std::runtime_error(facts_file + " lists no markers");
    return markers[0];
}

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_health_card_detection", "health_selftest.facts",
                            [](const health::Facts& f, health::Report& r) {
        const std::string facts_dir = f.get("facts_dir", "facts");
        const std::string marker = first_marker(facts_dir + "/placeholders.facts");
        unsetenv("SDD_FACTS_FILE");
        const std::string q = "\"", eq = " = ";

        std::vector<Fixture> fixtures = {
            {"cards/PlaceholdersCard", "measure_placeholders", "placeholders.facts", ".py",
             {{"marked.py", "x = 1  # " + marker + " one\ny = 2\n# " + marker + ": two\n"},
              {"clean.py", "def f():\n    return 1\n"}},
             {{"placeholder_count", 2}}},
            {"cards/HardcodedValuesCard", "measure_hardcoded_values", "hardcoded_values.facts", ".py .cpp",
             {{"values.py", std::string("pass") + "word" + eq + q + "hunter" + "2abc" + q + "\n" +
                            "URL" + "_lower" + "case = None\nurl" + eq + q + "http" + "://docs" + ".internal-host.net/x" + q + "\n" +
                            "host" + eq + q + "10." + "1.2.3" + q + "\n" +
                            "addr" + eq + q + "10." + "4.5.6:" + "9000" + q + "\n" +
                            "path" + eq + q + "/ho" + "me/alice/data" + q + "\n" +
                            "server(port" + eq + "80" + "80)\n" +
                            "timeout" + eq + "37" + "5 * scale\n"},
              {"clean.py", "LIMIT = 375\ndef f(a):\n    \"\"\"Adds 1, e.g. f(41) == 42.\"\"\"\n    return a + 1\n\n"
                           "rows.append({\"priority\": 9})\n\"\"\"Usage:\n    tool --set 42\n\"\"\"\n"},
              {"page.cpp", std::string("const char* kCss = R") + "\"CSS(\nbody { margin: 375px; z-index: 375; }\n.a { width: 42%; }\n)CSS\";\n"}},
             {{"hardcoded_credentials", 1}, {"hardcoded_urls", 1}, {"hardcoded_ips", 2}, {"hardcoded_paths", 1},
              {"hardcoded_ports", 2}, {"hardcoded_magic_numbers", 2}}},
            {"cards/SourceLengthCard", "measure_source_length", "source_length.facts", ".py", {}, {}},
            {"cards/WeakAssertionsCard", "measure_assertion_strength", "weak_assertions.facts", ".py",
             {{"test_planted.py",
               "def test_weak():\n    result = make()\n    assert result\n    assert result is not None\n"
               "    assert len(result) > 0\n    assert True\n    assert result == 3\n\n"
               "def test_nothing():\n    make()\n"},
              {"test_clean.py", "def test_value():\n    assert make() == 3\n    assert make() == 3 and make() is not None\n\n"
                                "def testing_helper():\n    return make()\n"}},
             {{"weak_assertions", 4}, {"tests_without_assertions", 1}}},
            {"cards/ErrorHandlingCard", "measure_error_handling", "error_handling.facts", ".py .cpp",
             {{"handlers.py", std::string("try:\n    f()\nexc") + "ept ValueError:\n    pass\n" +
                              "try:\n    f()\nexc" + "ept:\n    log()\n"},
              {"handlers.cpp", std::string("void g() {\n    try { f(); } cat") + "ch (...) {}\n}\n"},
              {"clean.py", std::string("try:\n    f()\nexc") + "ept OSError:\n    pass  # optional cache\n"}},
             {{"silent_handlers", 2}, {"broad_handlers", 1}}},
            {"cards/ModularityCard", "measure_modularity", "modularity.facts", ".py", {}, {}},
            {"cards/MaintainabilityCard", "measure_maintainability", "maintainability.facts", ".py", {}, {}},
            {"cards/LegibilityCard", "measure_legibility", "legibility.facts", ".py .cpp", {}, {}},
        };
        // Source length: one file of max_lines + 7 lines gives exactly 7 excess lines.
        auto read_num = [&](const std::string& file, const std::string& key, double fallback = 0) {
            setenv("SDD_FACTS_FILE", (facts_dir + "/" + file).c_str(), 1);
            const double v = fallback > 0 ? health::Facts("").number(key, fallback) : health::Facts("").number(key);
            unsetenv("SDD_FACTS_FILE");
            return static_cast<size_t>(v);
        };
        const size_t max_lines = read_num("source_length.facts", "max_lines");
        std::string long_file;
        for (size_t i = 0; i < max_lines + 7; ++i) long_file += "a = b\n";
        fixtures[2].files = {{"long.py", long_file}, {"short.py", "a = b\n"}};
        fixtures[2].expected = {{"excess_lines", 7}, {"files_over_max_lines", 1}};

        // Modularity: one function exceeding max_function_lines by 5, one exceeding max_parameters by 2.
        const size_t max_fn_lines = read_num("modularity.facts", "max_function_lines");
        const size_t max_params = read_num("modularity.facts", "max_parameters");
        std::string long_fn = "def oversized():\n";
        for (size_t i = 0; i < max_fn_lines + 4; ++i) long_fn += "    x = " + std::to_string(i) + "\n";
        std::string params;
        for (size_t i = 0; i < max_params + 2; ++i) params += (i ? ", " : "") + std::string("p") + std::to_string(i);
        long_fn += "\ndef wide(" + params + "):\n    return p0\n";
        fixtures[5].files = {{"mod.py", long_fn},
                             {"clean.py", "class C:\n    def ok(self, a, b):\n        return a + b\n"}};
        fixtures[5].expected = {{"functions_over_max_lines", 1}, {"excess_function_lines", 5},
                                {"functions_over_max_params", 1}};

        // Maintainability: one function exceeding max_complexity by 3 and one repeated duplicate block.
        const size_t max_cx = read_num("maintainability.facts", "max_complexity");
        const size_t dup_win = read_num("maintainability.facts", "duplicate_window_lines", 6);
        std::string cx_fn = "def branchy(v):\n";
        for (size_t i = 0; i < max_cx + 2; ++i) cx_fn += "    if v == " + std::to_string(i) + ":\n        v += 1\n";
        cx_fn += "    return v\n";
        std::string dup_block;
        for (size_t i = 0; i < dup_win; ++i)
            dup_block += "    total_value_" + std::to_string(i) + " = compute_step(arg, " + std::to_string(i) + ")\n";
        fixtures[6].files = {{"maint.py", cx_fn + "\ndef first(arg):\n" + dup_block +
                                          "\ndef second(arg):\n" + dup_block},
                             {"clean.py", "def simple(x):\n    return x + 1\n"}};
        fixtures[6].expected = {{"complex_functions", 1}, {"excess_complexity", 3},
                                {"duplicate_blocks", 1}, {"duplicate_lines", dup_win}};

        // Legibility: one over-long line, one deeply nested line, two packed-statement lines, plus clean idioms.
        const size_t max_len = read_num("legibility.facts", "max_line_length");
        const size_t max_nest = read_num("legibility.facts", "max_nesting_depth");
        const size_t indent_step = read_num("legibility.facts", "indent_step", 4);
        std::string deep_fn = "def nested(x):\n";
        for (size_t d = 0; d <= max_nest; ++d)
            deep_fn += std::string((d + 1) * indent_step, ' ') + "if x > " + std::to_string(d) + ":\n";
        deep_fn += std::string((max_nest + 2) * indent_step, ' ') + "return x\n";
        std::string leg_py = "wide_value = '" + std::string(max_len + 10, 'a') + "'\n" + deep_fn +
                             "def packed():\n    a = 1; b = 2\n    return a + b\n";
        std::string clean_py = "url = 'https://example.invalid/" + std::string(max_len + 10, 'x') + "'\n"
                               "def aligned(a, b):\n    return (\n" +
                               std::string((max_nest + 3) * indent_step, ' ') + "a + b\n    )\n";
        std::string leg_cpp = "int f(int x) {\n    int a = 1; int b = 2;\n    switch (x) {\n"
                              "        case 1: a = 3; break;\n        default: a = 4; break;\n    }\n"
                              "    return [](int v) { return v + 1; }(a + b);\n}\n";
        fixtures[7].files = {{"leg.py", leg_py}, {"clean.py", clean_py}, {"leg.cpp", leg_cpp}};
        fixtures[7].expected = {{"long_lines", 1}, {"deep_nesting_lines", 1}, {"packed_statement_lines", 2}};

        const char* tmpdir = std::getenv("TMPDIR");
        std::string tmpl = std::string(tmpdir && *tmpdir ? tmpdir : "/tmp") + "/sdd_selftest_XXXXXX";
        if (!mkdtemp(tmpl.data())) throw std::runtime_error("cannot create a temporary directory in " + tmpl);
        const std::string tmp = tmpl;
        size_t planted = 0, detected = 0, false_positives = 0;
        try {
            for (const auto& fx : fixtures) {
                if (!health::fs::exists(fx.card))
                    throw std::runtime_error(fx.card + " is not compiled (run make)");
                const std::string dir = tmp + "/" + fx.name;
                health::fs::create_directories(dir);
                for (const auto& [name, content] : fx.files) std::ofstream(dir + "/" + name) << content;
                const std::string cmd = "SDD_FACTS_FILE=" + facts_dir + "/" + fx.facts + " SDD_SITUATION=Default "
                                        "SDD_FACT_repo_root=" + dir + " SDD_FACT_roots=. SDD_FACT_exclude= "
                                        "SDD_FACT_name_pattern=. SDD_FACT_extensions='" + fx.extensions + "' " +
                                        fx.card + " " + fx.name;
                const auto values = parse(run(cmd));
                for (const auto& e : fx.expected) {
                    auto it = values.find(e.key);
                    const size_t got = it == values.end() ? 0 : std::stoul(it->second);
                    planted += e.planted;
                    detected += std::min(got, e.planted);
                    false_positives += got > e.planted ? got - e.planted : 0;
                    if (got != e.planted)
                        r.finding(fx.name + ": " + e.key + " = " + (it == values.end() ? "missing" : it->second) +
                                  ", planted " + std::to_string(e.planted));
                }
            }
        } catch (...) {
            health::fs::remove_all(tmp);
            throw;
        }
        health::fs::remove_all(tmp);
        r.count("planted_findings", planted);
        r.count("detected_findings", detected);
        r.count("false_positives", false_positives);
        r.value("detection_score", planted ? 100.0 * detected / planted : 0.0);
    });
}
