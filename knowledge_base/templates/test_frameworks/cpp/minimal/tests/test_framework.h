#pragma once
// Dependency-free test framework for projects that may only use g++ and make
// (for example under SDD tool restrictions). Header-only, C++17.
//
//   TEST_CASE(Name) { ... }                 registers a test
//   CHECK(cond)      record a failure and continue
//   REQUIRE(cond)    stop the test on failure
//   CHECK_EQ(expected, actual), REQUIRE_EQ(expected, actual)
//   REQUIRE_THROWS_AS(expr, ExceptionType)
//   SCENARIO(Name) with GIVEN("..."), WHEN("..."), THEN("...") steps (printed
//   when the scenario fails); registered as scenario_Name
//
// main() is provided by TEST_FRAMEWORK_MAIN in exactly one .cpp file. The
// runner exits with status 1 if any test failed, and accepts substrings of
// test names as arguments to run a subset.

#include <cstdlib>
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace testfw {

struct TestCase {
    std::string name;
    std::function<void()> body;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> body) { registry().push_back({name, std::move(body)}); }
};

struct RequireFailure {};  // thrown by REQUIRE to stop the current test

struct State {
    int failures_in_test = 0;
    std::vector<std::string> steps;  // GIVEN/WHEN/THEN trail of the current scenario
};

inline State& state() {
    static State s;
    return s;
}

inline void report(const char* file, int line, const std::string& message) {
    state().failures_in_test++;
    std::cerr << "    " << file << ":" << line << ": " << message << "\n";
    for (const auto& step : state().steps) std::cerr << "      " << step << "\n";
}

template <typename A, typename B>
std::string describe_mismatch(const A& expected, const B& actual) {
    std::ostringstream out;
    out << "expected " << expected << ", got " << actual;
    return out.str();
}

inline int run(int argc, char** argv) {
    int passed = 0, failed = 0;
    for (const auto& test : registry()) {
        bool selected = argc <= 1;
        for (int i = 1; i < argc; ++i) selected |= test.name.find(argv[i]) != std::string::npos;
        if (!selected) continue;
        state() = State{};
        try {
            test.body();
        } catch (const RequireFailure&) {
            // already reported
        } catch (const std::exception& e) {
            report(__FILE__, __LINE__, std::string("unexpected exception: ") + e.what());
        } catch (...) {
            report(__FILE__, __LINE__, "unexpected non-standard exception");
        }
        if (state().failures_in_test == 0) {
            ++passed;
            std::cout << "PASS " << test.name << "\n";
        } else {
            ++failed;
            std::cout << "FAIL " << test.name << "\n";
        }
    }
    std::cout << "\n" << passed << " passed, " << failed << " failed\n";
    return failed == 0 && passed > 0 ? 0 : 1;  // running zero tests is a failure too
}

}  // namespace testfw

#define TESTFW_CAT2(a, b) a##b
#define TESTFW_CAT(a, b) TESTFW_CAT2(a, b)

#define TEST_CASE(name)                                                        \
    static void TESTFW_CAT(test_fn_, name)();                                  \
    static ::testfw::Registrar TESTFW_CAT(test_reg_, name)(#name, TESTFW_CAT(test_fn_, name)); \
    static void TESTFW_CAT(test_fn_, name)()

#define SCENARIO(name) TEST_CASE(scenario_##name)  // name prefixed: `make test ARGS=scenario`
#define TESTFW_STEP(kind, text) ::testfw::state().steps.push_back(std::string(kind) + " " + (text))
#define GIVEN(text) TESTFW_STEP("Given", text);
#define WHEN(text) TESTFW_STEP("When", text);
#define THEN(text) TESTFW_STEP("Then", text);

#define CHECK(cond)                                                            \
    do { if (!(cond)) ::testfw::report(__FILE__, __LINE__, "CHECK(" #cond ") failed"); } while (0)
#define REQUIRE(cond)                                                          \
    do { if (!(cond)) { ::testfw::report(__FILE__, __LINE__, "REQUIRE(" #cond ") failed"); \
                        throw ::testfw::RequireFailure{}; } } while (0)
#define CHECK_EQ(expected, actual)                                             \
    do { auto&& e_ = (expected); auto&& a_ = (actual);                         \
         if (!(e_ == a_)) ::testfw::report(__FILE__, __LINE__, ::testfw::describe_mismatch(e_, a_)); } while (0)
#define REQUIRE_EQ(expected, actual)                                           \
    do { auto&& e_ = (expected); auto&& a_ = (actual);                         \
         if (!(e_ == a_)) { ::testfw::report(__FILE__, __LINE__, ::testfw::describe_mismatch(e_, a_)); \
                            throw ::testfw::RequireFailure{}; } } while (0)
#define REQUIRE_THROWS_AS(expr, type)                                          \
    do { bool thrown_ = false;                                                 \
         try { (void)(expr); } catch (const type&) { thrown_ = true; } catch (...) {} \
         if (!thrown_) { ::testfw::report(__FILE__, __LINE__, #expr " did not throw " #type); \
                         throw ::testfw::RequireFailure{}; } } while (0)

#define TEST_FRAMEWORK_MAIN                                                    \
    int main(int argc, char** argv) { return ::testfw::run(argc, argv); }
