Feature: Fibonacci from typed FibPower and highest-bit fast doubling
  The four published words are signed Int32, least-significant first.

  Scenario Outline: Fixed Fibonacci and custom-seed results on one compiled image
    Given the suite loads the compiler-generated FibPower JSON image
    And the VM is reset before this input
    When n <n> and custom mode <custom> with initial values <f0> and <f1> run
    Then the four words are <w0>, <w1>, <w2>, <w3>
    And the VM halts after exactly one publication

    Examples:
      | n | custom | f0 | f1 | w0 | w1 | w2 | w3 |
      | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
      | 1 | 0 | 0 | 0 | 1 | 0 | 0 | 0 |
      | 2 | 0 | 0 | 0 | 1 | 0 | 0 | 0 |
      | 5 | 0 | 0 | 0 | 5 | 0 | 0 | 0 |
      | 31 | 0 | 0 | 0 | 1346269 | 0 | 0 | 0 |
      | 32 | 0 | 0 | 0 | 2178309 | 0 | 0 | 0 |
      | 33 | 0 | 0 | 0 | 3524578 | 0 | 0 | 0 |
      | 63 | 0 | 0 | 0 | -944741150 | 1526 | 0 | 0 |
      | 64 | 0 | 0 | 0 | 1640636603 | 2470 | 0 | 0 |
      | 65 | 0 | 0 | 0 | 695895453 | 3997 | 0 | 0 |
      | 127 | 0 | 0 | 0 | -1681088483 | 1954599331 | 8433844 | 0 |
      | 128 | 0 | 0 | 0 | -1361106235 | -68004537 | 13646246 | 0 |
      | 129 | 0 | 0 | 0 | 1252772578 | 1886594795 | 22080091 | 0 |
      | 186 | 0 | 0 | 0 | 858943736 | -928571077 | -98473329 | -94123815 |
      | 187 | 0 | 0 | 0 | 447430277 | -121744237 | 1105350427 | -1792827057 |
      | 0 | 1 | 3 | 7 | 3 | 0 | 0 | 0 |
      | 1 | 1 | 3 | 7 | 7 | 0 | 0 | 0 |
      | 5 | 1 | 3 | 7 | 44 | 0 | 0 | 0 |

  Scenario: Negative exponent traps without publication
    Given the suite loads the compiler-generated FibPower JSON image
    And the VM is reset before this input
    When n -1 and custom mode 0 with initial values 0 and 0 run
    Then the source's explicit trap occurs before any publication

  Scenario: Specialized multiply and square equal general Matrix2
    Given the suite loads the compiler-generated FibPower JSON image
    When these legal powers run through the specialized and general paths
      | id | mode | m | n | an | ac | ap | bn | bc | bp | cn | cc | cp |
      | identity-left | 1 | 0 | 1 | 1 | 0 | 1 | 1 | 1 | 0 | 1 | 1 | 0 |
      | identity-right | 1 | 1 | 0 | 1 | 1 | 0 | 1 | 0 | 1 | 1 | 1 | 0 |
      | two-plus-three | 1 | 2 | 3 | 2 | 1 | 1 | 3 | 2 | 1 | 8 | 5 | 3 |
      | three-plus-two | 1 | 3 | 2 | 3 | 2 | 1 | 2 | 1 | 1 | 8 | 5 | 3 |
      | square-one | 2 | 1 | 1 | 1 | 1 | 0 | 1 | 1 | 0 | 2 | 1 | 1 |
      | square-five | 2 | 5 | 5 | 8 | 5 | 3 | 8 | 5 | 3 | 89 | 55 | 34 |
    Then every specialized pair equals the feature and general matrix product

  Scenario: Independent iterative BigInt covers full U128 custom seeds
    Given the suite loads the compiler-generated FibPower JSON image
    When Python supplies 15 independent iterative BigInt expectations for the loaded Native image
    Then both the complete FibPower pair and Fibonacci output agree modulo 2^128

  Scenario: Fast doubling of n 3 resumes without changing publication
    Given the suite loads the compiler-generated FibPower JSON image
    When mode 0 n 3 left 0 right 0 runs with large and single-instruction budgets
    Then both runs have identical output, memory, PC, cycles, and event order
    And no budget return publishes a partial frame

  Scenario: Production square feeds production multiply across a one-instruction budget
    Given the suite loads the compiler-generated FibPower JSON image
    When mode 1 n 0 left 2 right 1 runs with large and single-instruction budgets
    Then both runs have identical output, memory, PC, cycles, and event order
    And no budget return publishes a partial frame

  Scenario: Q to powers 93 and 94 multiply across all four words
    Given the suite loads the compiler-generated FibPower JSON image
    When these complete Q powers run through specialized and general Matrix2
      | exponent | next0 | next1 | next2 | next3 | current0 | current1 | current2 | current3 | previous0 | previous1 | previous2 | previous3 |
      | 93 | -2079590721 | 301173456 | 1 | 0 | 572466946 | -1454396094 | 0 | 0 | 1642909629 | 1755569550 | 0 | 0 |
      | 94 | -1507123775 | -1153222638 | 1 | 0 | -2079590721 | 301173456 | 1 | 0 | 572466946 | -1454396094 | 0 | 0 |
      | 187 | 1306374013 | -1050315314 | 1006877099 | -1886950871 | 447430277 | -121744237 | 1105350427 | -1792827057 | 858943736 | -928571077 | -98473329 | -94123815 |
    Then the specialized pair reconstructs the complete general matrix product
