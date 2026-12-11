// @Card: measure_assertion_strength
// @Situation Default
// @Facts weak_assertions.facts
// @Results assertion_strength_score >= min_score
// @Results assertions_found >= min_assertions

// Measures how much the tests actually check. An assertion is weak when it
// only proves that something exists or is truthy, or cannot fail:
//   tautologies      assert True, EXPECT_TRUE(true), assertTrue(True)
//   truthiness       assert result, EXPECT_TRUE(ptr), expect(x).toBeTruthy()
//   existence        is not None, toBeDefined(), assertNotNull, not_to be_nil
//   non-emptiness    len(x) > 0, toBeGreaterThan(0), assertNotEmpty
// A Python test function (def test_... or testX...) that neither asserts, raises,
// fails nor calls a checking helper (then_, verify_, check_, expect_ or the
// fact assertion_helpers) counts as one weak assertion. The score is the share of strong assertions; patterns from
// the fact extra_weak_patterns (| separated regexes) are also weak.

#include "sdd_health.h"

namespace {

const std::regex& assertion_re() {
    static const std::regex re(
        "(^\\s*assert\\b|\\bself\\.assert[A-Za-z]*\\s*\\(|\\b(EXPECT|ASSERT|CHECK|REQUIRE)(_[A-Z_]+)?\\s*\\(|"
        "\\bassert\\s*\\(|\\bexpect\\s*\\(|\\bassert\\.[A-Za-z]+\\s*\\(|\\b(assert|refute)_[a-z_]+\\b|"
        "\\$this->assert[A-Za-z]*\\s*\\(|\\b(assert|require)\\.[A-Z][A-Za-z]*\\s*\\(|\\bt\\.(Error|Errorf|Fatal|Fatalf)\\s*\\(|"
        "\\bpytest\\.raises\\b|\\bassertRaises\\b|\\bassertThrows\\b|\\bEXPECT_THROW\\b|\\bASSERT_THROW\\b)");
    return re;
}

const std::vector<std::regex>& weak_patterns() {
    static const std::string atom = "!?\\s*[A-Za-z_][A-Za-z0-9_.\\[\\]\"'>-]*";  // a name, attribute or subscript
    static const std::vector<std::regex> res = {
        // tautologies
        std::regex("^\\s*assert\\s*\\(?\\s*(True|1|true)\\s*\\)?\\s*(,.*)?;?$"),
        std::regex("\\b(EXPECT|ASSERT|CHECK|REQUIRE)(_TRUE|_FALSE)?\\s*\\(\\s*(true|false|1|0)\\s*\\)"),
        std::regex("assert(True|False)\\s*\\(\\s*(True|False|true|false)\\s*[,)]"),
        // truthiness of a bare value
        std::regex("^\\s*assert\\s+(not\\s+)?[A-Za-z_][A-Za-z0-9_.\\[\\]\"']*\\s*(,.*)?$"),
        std::regex("\\bassert(True|False)\\s*\\(\\s*" + atom + "\\s*[,)]"),
        std::regex("\\b(EXPECT|ASSERT)_(TRUE|FALSE)\\s*\\(\\s*" + atom + "\\s*\\)"),
        std::regex("\\b(assert|CHECK|REQUIRE)\\s*\\(\\s*" + atom + "\\s*\\)"),
        std::regex("\\.(toBeTruthy|toBeFalsy|toBeDefined)\\s*\\(\\s*\\)|\\.to\\.(be\\.ok|exist)\\b|\\bassert\\.ok\\s*\\("),
        std::regex("\\bto\\s+be_(truthy|falsey)\\b|\\bassert\\s+[A-Za-z_][A-Za-z0-9_.]*\\s*$"),
        std::regex("\\b(assert|require)\\.(True|False)\\s*\\(\\s*t\\s*,\\s*" + atom + "\\s*\\)"),
        // existence
        std::regex("^\\s*assert\\s+((?!\\band\\b|\\bor\\b|==|!=|<|>).)+\\s+is\\s+not\\s+None\\s*(,.*)?$|^\\s*assert\\s+isinstance\\s*\\("),
        std::regex("\\bassertIsNotNone\\s*\\(|\\bassertNotNull\\s*\\(|\\b(assert|require)\\.NotNil\\s*\\(|\\bassert_not_nil\\b|"
                   "\\brefute_nil\\b|\\bnot_to\\s+be_nil\\b|\\.not\\.(toBeNull|toBeUndefined)\\s*\\(\\s*\\)|"
                   "\\b(EXPECT|ASSERT)_NE\\s*\\([^,]+,\\s*(nullptr|NULL)\\s*\\)"),
        // non-emptiness
        std::regex("^\\s*assert\\s+len\\s*\\(.+\\)\\s*(>\\s*0|>=\\s*1|!=\\s*0)\\s*(,.*)?$"),
        std::regex("\\.toBeGreaterThan\\s*\\(\\s*0\\s*\\)|\\bassertNotEmpty\\s*\\(|\\b(assert|require)\\.NotEmpty\\s*\\(|"
                   "\\bassertGreater\\s*\\(\\s*len\\s*\\(.+\\)\\s*,\\s*0\\s*\\)"),
    };
    return res;
}

size_t indent_of(const std::string& line) { return line.find_first_not_of(" \t"); }

}  // namespace

int main(int argc, char** argv) {
    return health::run_card(argc, argv, "measure_assertion_strength", "weak_assertions.facts",
                            [](const health::Facts& f, health::Report& r) {
        std::vector<std::regex> weak = weak_patterns();
        for (const auto& p : f.list("extra_weak_patterns", '|')) weak.emplace_back(p);
        const std::regex python_test("^(\\s*)(async\\s+)?def\\s+test(_|[A-Z])[A-Za-z0-9_]*\\s*\\(");
        // Python test bodies count as checking when they assert, raise, fail, or call a
        // checking helper (then_..., verify_..., check_..., expect_... or the fact assertion_helpers).
        std::string helpers = "\\bassert|\\braise\\b|\\bpytest\\.(raises|fail)\\b|\\bfail[A-Za-z_]*\\s*\\(|"
                              "\\b(then|verify|check|expect)_[A-Za-z0-9_]*\\s*\\(";
        for (const auto& h : f.list("assertion_helpers", '|')) helpers += "|" + h;
        const std::regex python_check(helpers);

        const auto files = health::scan(f);
        size_t assertions = 0, weak_count = 0, empty_tests = 0, tests = 0;
        for (const auto& file : files) {
            for (size_t i = 0; i < file.lines.size(); ++i) {
                const std::string& line = file.lines[i];
                const std::string t = health::trim(line);
                if (t.empty() || health::is_comment(file, t)) continue;
                if (t.rfind("#define", 0) == 0 || t.rfind("# define", 0) == 0) continue;  // defines a check macro
                const std::string where = file.rel + ":" + std::to_string(i + 1) + ": ";
                std::smatch m;
                if (file.ext == ".py" && std::regex_search(line, m, python_test)) {
                    ++tests;
                    const size_t indent = m[1].length();
                    bool checks = false;
                    for (size_t j = i + 1; j < file.lines.size(); ++j) {
                        const std::string body = file.lines[j];
                        if (health::trim(body).empty()) continue;
                        if (indent_of(body) <= indent) break;
                        checks = checks || std::regex_search(body, python_check);
                    }
                    if (!checks) {
                        ++empty_tests;
                        r.finding(where + "test without assertions: " + health::excerpt(line));
                    }
                    continue;
                }
                if (!std::regex_search(line, assertion_re())) continue;
                ++assertions;
                for (const auto& w : weak) {
                    if (!std::regex_search(line, w)) continue;
                    ++weak_count;
                    r.finding(where + "weak: " + health::excerpt(line));
                    break;
                }
            }
        }
        const size_t units = assertions + empty_tests;
        r.count("test_files_scanned", files.size());
        r.count("python_test_functions", tests);
        r.count("assertions_found", assertions);
        r.count("weak_assertions", weak_count);
        r.count("tests_without_assertions", empty_tests);
        if (units == 0) r.note("no assertions found: the scan roots, extensions or name_pattern may be wrong");
        r.value("assertion_strength_score", units ? 100.0 * (units - weak_count - empty_tests) / units : 0.0);
    });
}
