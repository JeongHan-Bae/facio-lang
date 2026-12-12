Feature: Language trap retains the source interval
  Scenario: Division by zero publishes no frame
    Given the suite loads the compiler-generated trap diagnostic JSON image
    When the Native runner executes the trap image
    Then division by zero traps at source span 28 through 33 without publication
