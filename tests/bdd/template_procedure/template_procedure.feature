Feature: R2 procedure templates become concrete executable images
  Scenario: Two value specializations publish independent outputs
    Given the suite loads a facioc-generated procedure template image
    When the Native SUBLEQ runner reaches its first publication
    Then the frame contains first 14 and second 21
    When the Native SUBLEQ runner resumes
    Then it halts without a language trap or another frame

  Scenario: Unused candidates still report independent source errors
    Given an unused template procedure reads a missing name
    When the compiler analyzes that candidate
    Then it reports unknown_name at the missing name

  Scenario: Changing-key recursion is rejected before instantiation
    Given a template procedure calls itself with a changed value key
    When the compiler analyzes that candidate
    Then it reports a closed cyclic compile-time dependency

  Scenario: A selected outer record reports an inner candidate failure
    Given an outer template is accepted but its nested record has no candidate
    When the compiler analyzes that candidate
    Then it reports template_no_match at the inner record use
