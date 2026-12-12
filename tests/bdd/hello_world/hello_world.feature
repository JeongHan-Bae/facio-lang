Feature: Hello World publishes a fixed output
  Scenario: One complete output frame precedes HALT
    Given the suite loads the compiler-generated Hello World JSON image
    When the Native runner executes the Hello World image
    Then reply 42 is published and the program halts
