"""Unit tests with unittest: one behaviour per test method."""

import os
import tempfile
import unittest
from unittest import mock

from {{project}} import Calculator, DivisionByZero


class CalculatorTest(unittest.TestCase):
    def setUp(self):
        self.calc = Calculator()  # fresh state for every test

    def test_add_returns_the_sum(self):
        self.assertEqual(self.calc.add(2, 3), 5)

    def test_add_is_commutative(self):
        for a, b in [(1, 2), (-4, 9), (0.5, 0.25)]:
            with self.subTest(a=a, b=b):
                self.assertEqual(self.calc.add(a, b), self.calc.add(b, a))

    def test_divide_returns_the_quotient(self):
        self.assertAlmostEqual(self.calc.divide(1, 3), 0.3333, places=4)

    def test_divide_by_zero_raises(self):
        with self.assertRaisesRegex(DivisionByZero, "division by zero"):
            self.calc.divide(1, 0)

    def test_stamped_total_uses_the_injected_clock(self):
        clock = mock.Mock()
        clock.now.return_value = "2026-01-01T00:00:00Z"
        calc = Calculator(clock=clock)
        calc.push(4)
        self.assertEqual(calc.stamped_total(), {"total": 4, "at": "2026-01-01T00:00:00Z"})
        clock.now.assert_called_once_with()


class FileIsolationTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.dir = self._tmp.name

    def test_files_are_written_to_the_test_directory(self):
        path = os.path.join(self.dir, "out.txt")
        with open(path, "w", encoding="utf-8") as f:
            f.write("result")
        with open(path, encoding="utf-8") as f:
            self.assertEqual(f.read(), "result")
