# frozen_string_literal: true

module {{Project}}
  # Raised when dividing by zero.
  class DivisionByZero < StandardError
    def initialize(msg = "division by zero")
      super
    end
  end

  # Example production code. Replace it with your own; keep the specs as a model.
  class Calculator
    def initialize(clock: nil)
      @history = []
      @clock = clock # injected dependency, replaced by a double in specs
    end

    def add(a, b)
      a + b
    end

    def divide(a, b)
      raise DivisionByZero if b.zero?

      a.fdiv(b)
    end

    def push(value)
      @history << value
    end

    def total
      @history.sum
    end

    def stamped_total
      { total: total, at: @clock.now }
    end
  end
end
