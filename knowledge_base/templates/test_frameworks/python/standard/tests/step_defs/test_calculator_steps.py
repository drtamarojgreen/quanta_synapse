"""Step definitions for tests/features/calculator.feature (pytest-bdd).

scenarios() turns every scenario in the feature into a pytest test, so
`pytest` runs unit tests and scenarios together. A step without a definition
fails the scenario (StepDefinitionNotFoundError).
"""

import pytest
from pytest_bdd import given, parsers, scenarios, then, when

from {{project}} import Calculator, DivisionByZero

scenarios("calculator.feature")


@pytest.fixture
def outcome():
    """Shared state for the steps of one scenario."""
    return {}


@given("a calculator with an empty history", target_fixture="calc")
def calc():
    return Calculator()


@when(parsers.parse("I push {value:d}"))
def push(calc, value):
    calc.push(value)


@when(parsers.parse("I divide {a:d} by {b:d}"))
def divide(calc, outcome, a, b):
    try:
        outcome["result"] = calc.divide(a, b)
    except DivisionByZero as error:
        outcome["error"] = error


@then(parsers.parse("the total is {expected:d}"))
def total_is(calc, expected):
    assert calc.total() == expected


@then(parsers.parse("the result is {expected:d}"))
def result_is(outcome, expected):
    assert outcome.get("error") is None
    assert outcome["result"] == expected


@then("a division by zero error is raised")
def division_error(outcome):
    assert isinstance(outcome.get("error"), DivisionByZero)
