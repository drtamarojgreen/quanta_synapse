// Unit tests and a BDD-style scenario with the dependency-free framework.
#include "test_framework.h"
#include "calculator.h"

using {{project}}::Calculator;

TEST_CASE(add_returns_the_sum) {
    Calculator calc;
    CHECK_EQ(5.0, calc.add(2, 3));
}

TEST_CASE(divide_by_zero_throws) {
    Calculator calc;
    REQUIRE_THROWS_AS(calc.divide(1, 0), {{project}}::DivisionByZero);
}

TEST_CASE(total_of_empty_history_is_zero) {
    Calculator calc;
    CHECK_EQ(0.0, calc.total());
}

SCENARIO(adding_numbers_to_a_running_total) {
    GIVEN("a calculator with an empty history")
    Calculator calc;
    WHEN("I push 2 and 5")
    calc.push(2);
    calc.push(5);
    THEN("the total is 7")
    REQUIRE_EQ(7.0, calc.total());
}

TEST_FRAMEWORK_MAIN
