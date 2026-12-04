Feature: Breakout behavior from one compiled Subleq game
  The game publishes one complete Frame after every tick.
  All coordinates below are signed Int32 fixed units at 256 units per pixel.

  Background:
    Given the suite has one compiler-generated Breakout Program Image

  Scenario: Unattended default game matches independent physics until terminal halt
    When neutral input advances the default game against the independent physics oracle
    Then every published Frame agrees with the oracle through LOSE
    And the terminal Frame is followed by HALT

  Scenario Outline: Direction moves the paddle while the ball advances
    Given the default initial Frame has been published
    When one tick runs with direction <direction>
    Then the paddle x is <paddle_x> and the ball is at x 82688, y 91136
    And the published frame id is 1

    Examples:
      | direction | paddle_x |
      | -1        | 68352    |
      | 0         | 69632    |
      | 1         | 70912    |

  Scenario Outline: Paddle movement is clamped to the board
    Given the initial Frame is resumed with paddle x <start>
    When one tick runs with direction <direction>
    Then the paddle x is <expected>

    Examples:
      | start  | direction | expected |
      | 0      | -1        | 0        |
      | 139264 | 1         | 139264   |

  Scenario Outline: Screen walls reflect the ball at its radius
    Given the initial Frame is resumed with ball x <x>, y <y>, vx <vx>, vy <vy>
    When one tick runs with direction 0
    Then the ball is at x <next_x>, y <next_y> with vx <next_vx>, vy <next_vy>

    Examples:
      | x      | y     | vx    | vy    | next_x | next_y | next_vx | next_vy |
      | 1636   | 76800 | -1024 | 0     | 2304   | 76800  | 1024    | 0       |
      | 162204 | 76800 | 1024  | 0     | 161536 | 76800  | -1024   | 0       |
      | 51200  | 1636  | 0     | -1024 | 51200  | 2304   | 0       | 1024    |

  Scenario Outline: Paddle contact chooses an upward speed zone
    Given the initial Frame is resumed with ball x <x>, y 113408, vx 0, vy 1024
    When one tick runs with direction 0
    Then the ball rebounds above the paddle with vx <next_vx>, vy <next_vy>

    Examples:
      | x     | next_vx | next_vy |
      | 81920 | 256     | -1280   |
      | 72192 | -1024   | -768    |
      | 91648 | 1024    | -768    |

  Scenario: The natural path reaches the first bottom-row brick
    Given the default initial Frame has been published
    When 51 ticks run with neutral direction
    Then brick 47 is gone, score is 10, and 49 bricks remain
    And all brick counts and scores remained consistent

  Scenario: Circle sweep selects brick 41 before neighboring brick 40
    Given the initial Frame is resumed with ball x 21184, y 41024, vx -1024, vy -768
    When one tick runs with direction 0
    Then brick 40 remains and brick 41 is gone
    And score is 10 with 49 bricks remaining

  Scenario: A destroyed brick cannot award another score
    Given the initial Frame is resumed with ball x 21184, y 41024, vx -1024, vy -768
    And only brick 0 remains alive
    When one tick runs with direction 0
    Then score is 490 and remaining bricks is 1

  Scenario: The last brick publishes WIN before HALT
    Given the initial Frame is resumed with ball x 21184, y 41024, vx -1024, vy -768
    And only brick 41 remains alive
    When one tick runs with direction 0
    Then WIN is published with score 500 and no bricks remaining
    And resuming the terminal Frame reaches HALT without another publication

  Scenario: A ball fully below the board publishes LOSE before HALT
    Given the initial Frame is resumed with ball x 2560, y 124672, vx 0, vy 1024
    When one tick runs with direction 0
    Then LOSE is published with all 50 bricks intact
    And resuming the terminal Frame reaches HALT without another publication
