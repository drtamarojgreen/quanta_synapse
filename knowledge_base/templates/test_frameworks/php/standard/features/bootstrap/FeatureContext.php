<?php

use Behat\Behat\Context\Context;
use PHPUnit\Framework\Assert;
use {{Project}}\Calculator;
use {{Project}}\DivisionByZero;

/**
 * Step definitions for features/calculator.feature. Behat creates a new
 * context object for every scenario, so properties never leak between them.
 * Run with --strict so undefined or pending steps fail the run.
 */
final class FeatureContext implements Context
{
    private Calculator $calculator;
    private ?float $result = null;
    private ?\Throwable $error = null;

    /**
     * @Given a calculator with an empty history
     */
    public function aCalculatorWithAnEmptyHistory(): void
    {
        $this->calculator = new Calculator();
    }

    /**
     * @When I push :value
     */
    public function iPush($value): void
    {
        $this->calculator->push((int) $value);
    }

    /**
     * @When I divide :a by :b
     */
    public function iDivideBy($a, $b): void
    {
        try {
            $this->result = $this->calculator->divide((int) $a, (int) $b);
        } catch (DivisionByZero $e) {
            $this->error = $e;
        }
    }

    /**
     * @Then the total is :expected
     */
    public function theTotalIs($expected): void
    {
        Assert::assertEquals((int) $expected, $this->calculator->total());
    }

    /**
     * @Then the result is :expected
     */
    public function theResultIs($expected): void
    {
        Assert::assertNull($this->error);
        Assert::assertEquals((int) $expected, $this->result);
    }

    /**
     * @Then a division by zero error is raised
     */
    public function aDivisionByZeroErrorIsRaised(): void
    {
        Assert::assertInstanceOf(DivisionByZero::class, $this->error);
    }
}
