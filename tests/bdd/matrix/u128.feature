Feature: FacIO four-word arithmetic runs as a compiled SUBLEQ image
  Each vector uses the same JSON image produced by facioc from examples/matrix/u128.facio.
  Words are signed int32 bit patterns, least significant first.

  Scenario: Add, subtract and multiply modulo 2^128
    Given the suite loads the compiler-generated U128 JSON image
    When each feature vector is submitted after a VM reset
      | id | op | a0 | a1 | a2 | a3 | b0 | b1 | b2 | b3 | w0 | w1 | w2 | w3 |
      | add-zero | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
      | add-carry | 0 | -1 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 1 | 0 | 0 |
      | add-wrap | 0 | -1 | -1 | -1 | -1 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
      | sub-borrow | 1 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | -1 | -1 | -1 | -1 |
      | sub-sign | 1 | -2147483648 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 2147483647 | 0 | 0 | 0 |
      | mul-small | 2 | 2 | 0 | 0 | 0 | 3 | 0 | 0 | 0 | 6 | 0 | 0 | 0 |
      | mul-word | 2 | -1 | 0 | 0 | 0 | 2 | 0 | 0 | 0 | -2 | 1 | 0 | 0 |
      | mul-truncate | 2 | 0 | 0 | 1 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 0 |
    Then every vector publishes its four expected words exactly once
    And every vector reaches halt after that publication

  Scenario: Independent BigInt checks the same compiled U128 image
    Given the suite loads the compiler-generated U128 JSON image
    When the Python BigInt oracle runs 39 boundary and seeded vectors on Native SUBLEQ
    Then every arithmetic result equals the independent modulo 2^128 result
