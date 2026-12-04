Feature: Grammar examples also produce executable SUBLEQ images
  Scenario: Nested records and parallel assignment complete without host output
    Given the suite loads the compiler-generated math review JSON image
    When the Native runner executes math review
    Then it reaches file-end halt without publication or trap

  Scenario: Frame sketch publishes its initial and advanced values
    Given the suite loads the compiler-generated Breakout sketch JSON image
    When the Native runner executes until the first present
    Then the frame has position 81920, 92160 and frame id 0
    When the Native runner executes until the second present
    Then the frame has position 82112, 91904 and frame id 1
    When the Native runner resumes through wait_input
    Then it halts without another publication
