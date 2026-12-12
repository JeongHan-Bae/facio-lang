Feature: Aggregate assignment reaches normal file-end termination
  Scenario: Nested records, unpack and parallel assignment execute without host output
    Given the suite loads the compiler-generated aggregate motion JSON image
    When the Native runner executes aggregate motion
    Then it reaches file-end halt without publication or trap
