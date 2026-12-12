Feature: Breakout sketch publishes structured frames
  Scenario: Initial and advanced frames precede wait and halt
    Given the suite loads the compiler-generated Breakout sketch JSON image
    When the Native runner executes until the first present
    Then the frame has position 81920, 92160 and frame id 0
    When the Native runner executes until the second present
    Then the frame has position 82112, 91904 and frame id 1
    When the Native runner resumes through wait_input
    Then it halts without another publication
