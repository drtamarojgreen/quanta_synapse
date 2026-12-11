# frozen_string_literal: true

# Step definitions for features/calculator.feature. Instance variables are
# scenario-local: Cucumber creates a fresh World object for every scenario.

Given("a calculator with an empty history") do
  @calculator = {{Project}}::Calculator.new
end

When("I push {int}") do |value|
  @calculator.push(value)
end

When("I divide {int} by {int}") do |a, b|
  @result = @calculator.divide(a, b)
rescue {{Project}}::DivisionByZero => e
  @error = e
end

Then("the total is {int}") do |expected|
  expect(@calculator.total).to eq(expected)
end

Then("the result is {int}") do |expected|
  expect(@error).to be_nil
  expect(@result).to eq(expected)
end

Then("a division by zero error is raised") do
  expect(@error).to be_a({{Project}}::DivisionByZero)
end
