// Feature tests: godog runs features/*.feature inside `go test`, so one
// command runs unit and feature tests. Strict mode makes undefined or pending
// steps fail.
package features_test

import (
	"context"
	"errors"
	"fmt"
	"testing"

	"github.com/cucumber/godog"

	"{{project}}/calculator"
)

// scenarioState is reset before every scenario.
type scenarioState struct {
	calc   *calculator.Calculator
	result float64
	err    error
}

func (s *scenarioState) aCalculatorWithAnEmptyHistory() error {
	s.calc = calculator.New(nil)
	return nil
}

func (s *scenarioState) iPush(value int) error {
	s.calc.Push(float64(value))
	return nil
}

func (s *scenarioState) iDivideBy(a, b int) error {
	s.result, s.err = s.calc.Divide(float64(a), float64(b))
	return nil
}

func (s *scenarioState) theTotalIs(expected int) error {
	if got := s.calc.Total(); got != float64(expected) {
		return fmt.Errorf("total is %v, want %d", got, expected)
	}
	return nil
}

func (s *scenarioState) theResultIs(expected int) error {
	if s.err != nil {
		return fmt.Errorf("unexpected error: %w", s.err)
	}
	if s.result != float64(expected) {
		return fmt.Errorf("result is %v, want %d", s.result, expected)
	}
	return nil
}

func (s *scenarioState) aDivisionByZeroErrorIsRaised() error {
	if !errors.Is(s.err, calculator.ErrDivisionByZero) {
		return fmt.Errorf("error is %v, want ErrDivisionByZero", s.err)
	}
	return nil
}

func initializeScenario(sc *godog.ScenarioContext) {
	s := &scenarioState{}
	sc.Before(func(ctx context.Context, _ *godog.Scenario) (context.Context, error) {
		*s = scenarioState{}
		return ctx, nil
	})
	sc.Step(`^a calculator with an empty history$`, s.aCalculatorWithAnEmptyHistory)
	sc.Step(`^I push (-?\d+)$`, s.iPush)
	sc.Step(`^I divide (-?\d+) by (-?\d+)$`, s.iDivideBy)
	sc.Step(`^the total is (-?\d+)$`, s.theTotalIs)
	sc.Step(`^the result is (-?\d+)$`, s.theResultIs)
	sc.Step(`^a division by zero error is raised$`, s.aDivisionByZeroErrorIsRaised)
}

func TestFeatures(t *testing.T) {
	suite := godog.TestSuite{
		ScenarioInitializer: initializeScenario,
		Options: &godog.Options{
			Format:   "pretty",
			Paths:    []string{"."}, // this directory: features/*.feature
			Strict:   true,
			TestingT: t, // report each scenario as a subtest
		},
	}
	if suite.Run() != 0 {
		t.Fatal("feature tests failed")
	}
}
