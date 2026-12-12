Feature: Host input reaches a structured FacIO output
  Scenario: Direction 1 produces answer 42
    Given the suite loads the compiler-generated host binding JSON image
    When direction 1 is submitted and the Native runner executes
    Then answer 42 is published and the program halts
