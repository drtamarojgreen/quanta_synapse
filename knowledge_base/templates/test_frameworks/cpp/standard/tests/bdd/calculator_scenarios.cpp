// BDD-style scenarios with Catch2's SCENARIO / GIVEN / WHEN / THEN macros.
// Each nested block is a step; Catch2 prints them as a readable scenario when
// a step fails, and reruns the GIVEN for every WHEN branch.
#include "calculator.h"

#include <catch2/catch_test_macros.hpp>

using {{project}}::Calculator;

SCENARIO("Adding numbers to a running total", "[bdd][calculator]") {
    GIVEN("a calculator with an empty history") {
        Calculator calc;

        WHEN("I push 2 and 5") {
            calc.push(2);
            calc.push(5);

            THEN("the total is 7") {
                REQUIRE(calc.total() == 7);
            }
        }

        WHEN("I push nothing") {
            THEN("the total is 0") {
                REQUIRE(calc.total() == 0);
            }
        }
    }
}

SCENARIO("Dividing by zero is rejected", "[bdd][calculator]") {
    GIVEN("a calculator") {
        Calculator calc;
        WHEN("I divide 1 by 0") {
            THEN("a DivisionByZero error is raised") {
                REQUIRE_THROWS_AS(calc.divide(1, 0), {{project}}::DivisionByZero);
            }
        }
    }
}
