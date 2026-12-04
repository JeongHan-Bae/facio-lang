Feature: Counter examples compile to JSON and run on Native SUBLEQ
  Scenario: Minimal program publishes an empty frame and halts
    Given the suite loads the compiler-generated minimal JSON image
    When the Native runner executes the minimal image
    Then it publishes an empty frame and subsequently halts

  Scenario: Host binding consumes a complete input version
    Given the suite loads the compiler-generated host binding JSON image
    When direction 1 is submitted and the Native runner executes
    Then answer 42 is published and the program halts

  Scenario: Source diagnostic survives the compiler JSON boundary
    Given the suite loads the compiler-generated trap diagnostic JSON image
    When the Native runner executes the trap image
    Then division by zero traps at source span 28 through 33 without publication
