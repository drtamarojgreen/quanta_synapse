// Step definitions for features/calculator.feature.
import assert from "node:assert/strict";
import { Given, Then, When } from "@cucumber/cucumber";

import { Calculator, DivisionByZero } from "../../src/calculator";
import type { CalculatorWorld } from "../support/world";

Given("a calculator with an empty history", function (this: CalculatorWorld) {
  this.calculator = new Calculator();
});

When("I push {int}", function (this: CalculatorWorld, value: number) {
  this.calculator.push(value);
});

When("I divide {int} by {int}", function (this: CalculatorWorld, a: number, b: number) {
  try {
    this.result = this.calculator.divide(a, b);
  } catch (error) {
    this.error = error;
  }
});

Then("the total is {int}", function (this: CalculatorWorld, expected: number) {
  assert.equal(this.calculator.total(), expected);
});

Then("the result is {int}", function (this: CalculatorWorld, expected: number) {
  assert.equal(this.error, undefined);
  assert.equal(this.result, expected);
});

Then("a division by zero error is raised", function (this: CalculatorWorld) {
  assert.ok(this.error instanceof DivisionByZero, `expected DivisionByZero, got ${String(this.error)}`);
});
