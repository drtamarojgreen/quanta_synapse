Feature: Calculator
  Users keep a running total and divide numbers.

  Scenario: Adding numbers to a running total
    Given a calculator with an empty history
    When I push 2
    And I push 5
    Then the total is 7

  Scenario Outline: Dividing numbers
    Given a calculator with an empty history
    When I divide <a> by <b>
    Then the result is <result>

    Examples:
      | a  | b | result |
      | 10 | 2 | 5      |
      | 9  | 3 | 3      |

  Scenario: Dividing by zero is rejected
    Given a calculator with an empty history
    When I divide 1 by 0
    Then a division by zero error is raised
