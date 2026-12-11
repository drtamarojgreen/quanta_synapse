// Package calculator is example production code. Replace it with your own;
// keep the tests as a model.
package calculator

import "errors"

// ErrDivisionByZero is returned by Divide when the divisor is zero.
var ErrDivisionByZero = errors.New("division by zero")

// Clock is an injected time source, replaced by a fake in tests.
type Clock interface {
	Now() string
}

// Calculator keeps a running history of pushed values.
type Calculator struct {
	history []float64
	clock   Clock
}

// New returns a calculator; clock may be nil if StampedTotal is not used.
func New(clock Clock) *Calculator {
	return &Calculator{clock: clock}
}

// Add returns a + b.
func (c *Calculator) Add(a, b float64) float64 { return a + b }

// Divide returns a / b, or ErrDivisionByZero.
func (c *Calculator) Divide(a, b float64) (float64, error) {
	if b == 0 {
		return 0, ErrDivisionByZero
	}
	return a / b, nil
}

// Push appends a value to the history.
func (c *Calculator) Push(v float64) { c.history = append(c.history, v) }

// Total returns the sum of the history.
func (c *Calculator) Total() float64 {
	var total float64
	for _, v := range c.history {
		total += v
	}
	return total
}

// Stamped is a total with the time it was computed.
type Stamped struct {
	Total float64
	At    string
}

// StampedTotal returns the total with the injected clock's time.
func (c *Calculator) StampedTotal() Stamped {
	return Stamped{Total: c.Total(), At: c.clock.Now()}
}
