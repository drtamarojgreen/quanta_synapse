"""BDD-style scenarios with unittest only.

Each scenario is a test method built from given_/when_/then_ steps. The steps
taken are recorded and shown when a scenario fails, like a Gherkin report.
"""

import unittest

from {{project}} import Calculator, DivisionByZero


class Scenario(unittest.TestCase):
    """Base class: step helpers record a readable trail for failure messages."""

    def setUp(self):
        self.steps = []

    def step(self, text):
        self.steps.append(text)

    def fail_with_steps(self, message):
        self.fail(message + "\n  " + "\n  ".join(self.steps))


class CalculatorScenarios(Scenario):
    # --- steps -----------------------------------------------------------
    def given_a_calculator_with_an_empty_history(self):
        self.step("Given a calculator with an empty history")
        self.calc = Calculator()

    def when_i_push(self, value):
        self.step(f"When I push {value}")
        self.calc.push(value)

    def when_i_divide(self, a, b):
        self.step(f"When I divide {a} by {b}")
        self.error = None
        try:
            self.result = self.calc.divide(a, b)
        except DivisionByZero as error:
            self.error = error

    def then_the_total_is(self, expected):
        self.step(f"Then the total is {expected}")
        if self.calc.total() != expected:
            self.fail_with_steps(f"total was {self.calc.total()}, expected {expected}")

    def then_a_division_by_zero_error_is_raised(self):
        self.step("Then a division by zero error is raised")
        if not isinstance(self.error, DivisionByZero):
            self.fail_with_steps("no DivisionByZero error was raised")

    # --- scenarios -------------------------------------------------------
    def test_adding_numbers_to_a_running_total(self):
        self.given_a_calculator_with_an_empty_history()
        self.when_i_push(2)
        self.when_i_push(5)
        self.then_the_total_is(7)

    def test_dividing_by_zero_is_rejected(self):
        self.given_a_calculator_with_an_empty_history()
        self.when_i_divide(1, 0)
        self.then_a_division_by_zero_error_is_raised()
