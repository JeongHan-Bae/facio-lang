Feature: Compiled aggregate copy preserves one complete publication
  Scenario: A 256-cell FacIO aggregate survives instruction budget cuts
    Given the suite loads the compiler-generated aggregate JSON image
    When the aggregate program runs with a large instruction budget
    Then it publishes 256 cells all equal to 7
    When it runs with instruction budgets 1, 7, and 31
    Then budget cuts expose partial internal progress but no partial publication
    And all runs reach the same machine state and published frame
