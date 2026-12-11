// Unit tests in an external test package, so they use only the public API.
package calculator_test

import (
	"errors"
	"math"
	"os"
	"path/filepath"
	"testing"

	"{{project}}/calculator"
)

func TestAdd(t *testing.T) {
	t.Parallel()
	// Table-driven: each case runs as a named subtest (go test -run TestAdd/negative).
	tests := []struct {
		name string
		a, b float64
		want float64
	}{
		{"small integers", 2, 3, 5},
		{"negative", -4, 9, 5},
		{"fractions", 0.5, 0.25, 0.75},
	}
	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			t.Parallel()
			c := calculator.New(nil)
			if got := c.Add(tc.a, tc.b); got != tc.want {
				t.Errorf("Add(%v, %v) = %v, want %v", tc.a, tc.b, got, tc.want)
			}
		})
	}
}

func TestDivide(t *testing.T) {
	t.Parallel()
	got, err := calculator.New(nil).Divide(1, 3)
	if err != nil {
		t.Fatalf("Divide(1, 3) returned error %v", err)
	}
	if math.Abs(got-0.3333) > 0.0001 {
		t.Errorf("Divide(1, 3) = %v, want about 0.3333", got)
	}
}

func TestDivideByZero(t *testing.T) {
	t.Parallel()
	_, err := calculator.New(nil).Divide(1, 0)
	if !errors.Is(err, calculator.ErrDivisionByZero) {
		t.Errorf("Divide(1, 0) error = %v, want ErrDivisionByZero", err)
	}
}

// fakeClock is a hand-written test double; Go favours small interfaces and fakes.
type fakeClock struct {
	calls int
}

func (f *fakeClock) Now() string {
	f.calls++
	return "2026-01-01T00:00:00Z"
}

func TestStampedTotalUsesTheInjectedClock(t *testing.T) {
	t.Parallel()
	clock := &fakeClock{}
	c := calculator.New(clock)
	c.Push(4)
	want := calculator.Stamped{Total: 4, At: "2026-01-01T00:00:00Z"}
	if got := c.StampedTotal(); got != want {
		t.Errorf("StampedTotal() = %+v, want %+v", got, want)
	}
	if clock.calls != 1 {
		t.Errorf("clock called %d times, want 1", clock.calls)
	}
}

func TestFilesAreWrittenToTheTestDirectory(t *testing.T) {
	t.Parallel()
	path := filepath.Join(t.TempDir(), "out.txt") // removed automatically after the test
	if err := os.WriteFile(path, []byte("result"), 0o600); err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if string(data) != "result" {
		t.Errorf("read %q, want %q", data, "result")
	}
}
