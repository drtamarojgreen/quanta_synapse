"""Example production code. Replace it with your own; keep the tests as a model."""


class DivisionByZero(ArithmeticError):
    pass


class Calculator:
    def __init__(self, clock=None):
        self._history = []
        self._clock = clock  # injected dependency, replaced by a test double in tests

    def add(self, a, b):
        return a + b

    def divide(self, a, b):
        if b == 0:
            raise DivisionByZero("division by zero")
        return a / b

    def push(self, value):
        self._history.append(value)

    def total(self):
        return sum(self._history)

    def stamped_total(self):
        """Total with the time it was computed, using the injected clock."""
        return {"total": self.total(), "at": self._clock.now()}
