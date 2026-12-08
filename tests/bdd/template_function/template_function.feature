Feature: Constrained compile-time function templates become concrete static values
  Scenario: Compile two selected candidates and publish their results
    Given the suite loads the compiler-generated function template image
    When the Native runner reaches its first publication
    Then the frame contains the selected values 7 and 6
    When the Native runner resumes
    Then it halts after exactly one publication

  Scenario: Aggregate record and array template values become concrete storage
    Given the suite loads the compiler-generated aggregate template image
    When the Native runner reaches its first publication
    Then the frame contains aggregate sums 7 and 7
    When the Native runner resumes
    Then it halts after exactly one publication
