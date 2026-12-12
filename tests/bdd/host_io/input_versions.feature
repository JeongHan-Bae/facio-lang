Feature: Host input versions latch only at language events
  Scenario: One compiled FacIO image publishes the feature sequence
    Given the suite loads the compiler-generated input-versions JSON image
    And the host submits direction 1 before execution
    When the runner reaches the first present
    Then answer is 1 and latched input version is 1
    When the host submits direction 2 and the runner reaches yield
    Then latched input version is 2
    When the runner reaches the second present
    Then answer is 2 and latched input version is 2
    When the host submits direction 3 and the runner reaches wait_input
    Then latched input version is 3
    When the host submits direction 4 and the runner reaches the third present
    Then answer is 4 and latched input version is 4
    When the runner resumes after that present
    Then it halts without another publication
