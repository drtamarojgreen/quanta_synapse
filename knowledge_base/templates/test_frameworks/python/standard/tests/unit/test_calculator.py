"""Unit tests: one behaviour per test, named after the behaviour."""

import pytest

from {{project}} import Calculator, DivisionByZero


def test_add_returns_the_sum(calculator):
    assert calculator.add(2, 3) == 5


@pytest.mark.parametrize("a, b", [(1, 2), (-4, 9), (0.5, 0.25)])
def test_add_is_commutative(calculator, a, b):
    assert calculator.add(a, b) == calculator.add(b, a)


def test_divide_returns_the_quotient(calculator):
    assert calculator.divide(1, 3) == pytest.approx(0.3333, abs=1e-4)


def test_divide_by_zero_raises(calculator):
    with pytest.raises(DivisionByZero, match="division by zero"):
        calculator.divide(1, 0)


def test_stamped_total_uses_the_injected_clock(mocker):
    clock = mocker.Mock()
    clock.now.return_value = "2026-01-01T00:00:00Z"
    calc = Calculator(clock=clock)
    calc.push(4)
    assert calc.stamped_total() == {"total": 4, "at": "2026-01-01T00:00:00Z"}
    clock.now.assert_called_once_with()


def test_files_are_written_to_the_test_directory(tmp_path):
    (tmp_path / "out.txt").write_text("result")
    assert (tmp_path / "out.txt").read_text() == "result"
