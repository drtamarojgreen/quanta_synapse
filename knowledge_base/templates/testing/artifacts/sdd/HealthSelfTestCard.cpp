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
        };
        // Source length: one file of max_lines + 7 lines gives exactly 7 excess lines.
        setenv("SDD_FACTS_FILE", (facts_dir + "/source_length.facts").c_str(), 1);
        const size_t max_lines = static_cast<size_t>(health::Facts("").number("max_lines"));
        unsetenv("SDD_FACTS_FILE");
        std::string long_file;
        for (size_t i = 0; i < max_lines + 7; ++i) long_file += "a = b\n";
        fixtures[2].files = {{"long.py", long_file}, {"short.py", "a = b\n"}};
        fixtures[2].expected = {{"excess_lines", 7}, {"files_over_max_lines", 1}};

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
