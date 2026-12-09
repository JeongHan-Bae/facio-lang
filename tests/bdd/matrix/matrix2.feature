Feature: General Matrix2 multiplication on a compiled FacIO image
  The four entries of each matrix are U128 values modulo 2^128.

  Scenario: Directed matrices and destination aliasing
    Given the suite loads the compiler-generated Matrix2 JSON image
    When each matrix case runs after reset
      | id | alias | a00 | a01 | a10 | a11 | b00 | b01 | b10 | b11 | c00 | c01 | c10 | c11 |
      | zero | 0 | 0 | 0 | 0 | 0 | 5 | 6 | 7 | 8 | 0 | 0 | 0 | 0 |
      | identity | 0 | 1 | 0 | 0 | 1 | 5 | 6 | 7 | 8 | 5 | 6 | 7 | 8 |
      | diagonal | 0 | 2 | 0 | 0 | 3 | 4 | 0 | 0 | 5 | 8 | 0 | 0 | 15 |
      | asymmetric-ab | 0 | 1 | 2 | 2 | 3 | 4 | 5 | 5 | 6 | 14 | 17 | 23 | 28 |
      | asymmetric-ba | 0 | 4 | 5 | 5 | 6 | 1 | 2 | 2 | 3 | 14 | 23 | 17 | 28 |
      | alias-left | 1 | 1 | 2 | 2 | 3 | 4 | 5 | 5 | 6 | 14 | 17 | 23 | 28 |
      | alias-right | 2 | 1 | 2 | 2 | 3 | 4 | 5 | 5 | 6 | 14 | 17 | 23 | 28 |
      | square | 1 | 1 | 2 | 3 | 4 | 1 | 2 | 3 | 4 | 7 | 10 | 15 | 22 |
    Then each case publishes exactly one complete 16-word matrix and halts

  Scenario: Independent BigInt checks large and random matrices
    Given the suite loads the compiler-generated Matrix2 JSON image
    When Python supplies 12 independent BigInt matrices for the loaded Native image
    Then all sixteen output words equal the independent matrix product
