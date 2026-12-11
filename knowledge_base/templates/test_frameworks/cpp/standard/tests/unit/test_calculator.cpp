// Unit tests: one behaviour per TEST_CASE, named after the behaviour.
#include "calculator.h"
#include "temp_dir.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <fstream>

using {{project}}::Calculator;
using Catch::Matchers::WithinAbs;

TEST_CASE("add returns the sum of two numbers", "[calculator]") {
    Calculator calc;
    REQUIRE(calc.add(2, 3) == 5);
}

TEST_CASE("add is commutative for many inputs", "[calculator]") {
    // Data-driven: GENERATE runs the test once per value pair.
    auto [a, b] = GENERATE(table<double, double>({{1, 2}, {-4, 9}, {0.5, 0.25}}));
    Calculator calc;
    REQUIRE(calc.add(a, b) == calc.add(b, a));
}

TEST_CASE("divide returns the quotient", "[calculator]") {
    Calculator calc;
    REQUIRE_THAT(calc.divide(1, 3), WithinAbs(0.3333, 0.0001));
}

TEST_CASE("divide by zero throws DivisionByZero", "[calculator]") {
    Calculator calc;
    REQUIRE_THROWS_AS(calc.divide(1, 0), {{project}}::DivisionByZero);
}

TEST_CASE("total sums the history", "[calculator]") {
    Calculator calc;
    SECTION("empty history is zero") { REQUIRE(calc.total() == 0); }
    SECTION("pushed values are summed") {
        calc.push(2);
        calc.push(5);
        REQUIRE(calc.total() == 7);
    }
}

TEST_CASE("tests that touch files use their own directory", "[isolation]") {
    TempDir dir;
    std::ofstream(dir.path() / "out.txt") << "result";
    REQUIRE(std::filesystem::exists(dir.path() / "out.txt"));
}
