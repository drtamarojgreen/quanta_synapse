#pragma once
// Example production code. Replace it with your own; keep the tests as a model.

#include <stdexcept>
#include <vector>

namespace {{project}} {

class DivisionByZero : public std::domain_error {
public:
    DivisionByZero() : std::domain_error("division by zero") {}
};

class Calculator {
public:
    double add(double a, double b) const;
    double divide(double a, double b) const;  // throws DivisionByZero
    void push(double value);                   // keeps a running history
    double total() const;

private:
    std::vector<double> history_;
};

}  // namespace {{project}}
