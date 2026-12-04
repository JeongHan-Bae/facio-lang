Feature: Consteval square-root table becomes a real SUBLEQ image
  Scenario: Compile, publish, verify, and reset the 1536-cell table
    Given the suite loads the compiler-generated square-root table JSON image
    When the Native runner executes that image
    Then one publication contains 1536 cells matching the independent integer square-root rule
    And these reviewed entries equal the feature values
      | index | value |
      | 0 | 1535 |
      | 256 | 1514 |
      | 512 | 1448 |
      | 768 | 1330 |
      | 1024 | 1144 |
      | 1280 | 849 |
      | 1535 | 55 |
    And reset restores the original JSON image cells
