Feature: Four-word addition used by Fibonacci-128
  The companion add128.facio image exercises the same addition procedures without the Fibonacci loop.

  Scenario: Directed carry cases and operand exchange
    Given the companion "add128.facio" has been compiled once for its own suite
    And its shared addition procedures equal those in "fib128.facio"
    When each of these addition cases is supplied after reset
      | id | a0 | a1 | a2 | a3 | b0 | b1 | b2 | b3 | w0 | w1 | w2 | w3 |
      | zero | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
      | sign_change_without_carry | 2147483647 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | -2147483648 | 0 | 0 | 0 |
      | one_word_carry | -1 | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 1 | 0 | 0 |
      | two_negative_words | -2147483648 | 0 | 0 | 0 | -2147483648 | 0 | 0 | 0 | 0 | 1 | 0 | 0 |
      | carry_in_only | -1 | -1 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 0 | 1 | 0 |
      | carry_chain_three | -1 | -1 | -1 | 0 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 1 |
      | carry_chain_four | -1 | -1 | -1 | -1 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
      | incoming_and_base_carry | -1 | -1 | 0 | 0 | 1 | -1 | 0 | 0 | 0 | -1 | 1 | 0 |
      | carry_must_clear | -1 | 0 | -1 | 0 | 1 | 0 | 1 | 0 | 0 | 1 | 0 | 1 |
      | maximum_plus_maximum | -1 | -1 | -1 | -1 | -1 | -1 | -1 | -1 | -2 | -1 | -1 | -1 |
    Then its four outputs equal expected_i32
    And swapping the two operands gives the same result
