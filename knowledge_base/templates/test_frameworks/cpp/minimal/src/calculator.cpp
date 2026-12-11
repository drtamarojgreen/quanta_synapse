#include "calculator.h"

#include <numeric>

namespace {{project}} {

double Calculator::add(double a, double b) const { return a + b; }

double Calculator::divide(double a, double b) const {
    if (b == 0.0) throw DivisionByZero();
    return a / b;
}

void Calculator::push(double value) { history_.push_back(value); }

double Calculator::total() const { return std::accumulate(history_.begin(), history_.end(), 0.0); }

}  // namespace {{project}}
