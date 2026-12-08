# FacIO Breakout Showcase: game contract and evidence

The browser example is **FacIO Breakout Showcase**. [`breakout.facio`](breakout.facio) contains the
game rules, and `facioc` compiles it to a real SUBLEQ Program Image. The React host provides input, scheduling and
Canvas drawing. The [FacIO language specification](../../docs/language-spec.md#7-structured-io-and-publication) defines
source-level I/O and publication; this document defines the game's state and physics.

## Program and host boundary

The program publishes one 74-Cell `Frame` record containing `GameConfig`, `Ball`, `Paddle`, frame ID, status, score,
remaining brick count and 50 brick-alive flags. All geometric coordinates use `SCALE=256`; status is `PLAYING=0`,
`WIN=1` or `LOSE=2`. The only host input is `direction`. Initialization publishes Frame 0. Ordinary Tick inputs `-1`,
`0`, `1` move the paddle, perform four X-then-Y ball substeps, update terminal status and publish a complete frame.
Ready-preview inputs `-2` and `2` move only the paddle and publish another Frame 0: ball position, velocity and frame ID
stay fixed. The Web Host sends previews only while Ready. Resuming after a terminal publication executes HALT.

The source carries the coordinate scale through `FixedVec2<Scale>`, `Ball<Scale>`, `Paddle<Scale>`,
`GameConfig<Scale>` and `Frame<Scale>`; the published instance is `Frame<SCALE>`. The records keep the same Cell layout.
`move_paddle<Scale>` computes a new bounded coordinate from value inputs and writes it through an `into` destination.
Both sweeps call `register_brick_hit` for shared brick removal, row counts, scoring and velocity reversal, while their
axis-specific collision geometry remains in separate loops.

A circular ball meets a rectangular brick using the strict-penetration integer slice `h=floor(sqrt(r²-d²-1))`. A
compile-time `consteval function` builds all 1,536 entries of the radius-1,536 lookup table. Runtime lookup follows
`0 ≤ d < 1536` checks. The X sweep computes at most one slice per nonempty candidate row; the Y sweep filters row,
column, live flag and distance first. `row_remaining[5]` begins at ten per row, decrements only on a live-to-cleared
transition and lets empty rows be skipped.

The chosen brick is the earliest strict penetration along the directed move, with lower brick ID winning ties. The ball
stops at the last safe integer center, clears that brick, gains ten points, decrements remaining count and reverses the
affected velocity component. The paddle reflects a descending ball crossing its top with horizontal contact; the contact
region selects one of the upward velocities. For velocity components not divisible by four, the program carries substep
remainders so a collision-free Tick still moves by exactly the original velocity. A velocity change resets the relevant
remainder. When win and loss predicates coincide, WIN has priority.

## Native and mathematical checks

The real compiled image runs in `subleq-breakout-native` tiny-tests and 17 Gherkin scenarios from [
`breakout.feature`](../../tests/bdd/breakout/breakout.feature). The checked behavior includes:

- The complete initial 74-Cell frame, 50 live bricks, first right-input Tick, wall and paddle boundaries, discrete
  paddle rebound regions and a non-divisible `(+5,-5)` velocity.
- The default trajectory's safe stop at Tick 50 and first hit on lower-row brick 47 at Tick 51, with score and
  live-count consistency after every checked frame.
- A test-only export of `row_remaining` showing each row count equals its live flags and the total remaining count from
  initial frame through Tick 51. The shipping Frame remains 74 Cells.
- All 1,536 static `sqrt_table` values compared with an independent Int64 integer-square-root oracle, plus seven
  boundaries and Reset. The game source builds its own table through the same compile-time algorithm.
- A local adjacent-brick counterexample at `P=(82.75,160.25)`, `v=(-4,-3)`: the next Tick clears brick 41 while leaving
  40. The test initializes this state from a real image after its first publication; it does not claim reachability from
  the default start.
- A final-brick WIN frame with score 500, a ball-below-screen LOSE frame, and HALT on the next resume in both cases.

[`breakout_physics.cpp`](../../tests/reference/breakout_physics.cpp) is an independent integer oracle. It samples each axis
path by fixed-point unit and checks squared distance from a circle center to the nearest point of a rectangle. It does
not call the game's lookup table or machine Lowering. It also models walls, paddle, substep remainders, bricks, score
and terminal state. The Gherkin default-game scenario compares all 74 Cells of every published frame through LOSE and
the following HALT. Local tiny-tests probe wall, paddle, corner, adjacent-brick, tie-break, consecutive-hit and WIN/LOSE
cases. Local states are machine snapshots based on the compiled image; they are not default-start reachability proofs.

The same compiled image and `0 → 1 → 0 → -1` inputs have identical frame, complete guest memory, PC, cycles and input
versions at four publications under large, single-instruction, seven-instruction and fixed-seed random budgets. Reset
restores initial code/data, versions and frame state and permits an identical replay.

```sh
cmake --preset native -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build build-native --target subleq-breakout-native -j4
ctest --test-dir build-native -R '^breakout-native$|^breakout-bdd$' --output-on-failure
```

## WASM, React and browser checks

`.github/workflows/test-scripts/build-sample.sh` compiles the shipping `.facio` source to the ignored
`showcase/public/breakout.subleq.json`. The host schedules at up to 60 Hz and runs at most sixteen slices of 50,000
guest instructions per callback, a default total of 800,000. A custom VM instruction limit can reduce an individual
slice. When a callback budget expires, the host keeps the pending Tick or Ready preview and its latched input and
resumes next callback. Left/right arrow keys, mouse buttons on blank game space, and the two directional keycaps submit
complete `direction` versions; a press shorter than one game interval is latched for the next publication. Space or its
keycap starts or pauses scheduling; Enter or its keycap resets the VM to its initial image and returns to Ready with
active direction controls. Interactive targets take precedence over blank-area mouse input, so the GitHub link does not
move the paddle. Canvas draws only the published Frame and does no collision, velocity, score or win/loss computation.

Playwright tests Vite and nested `dist/index.html`: Canvas rendering, keyboard and mouse control, pause, Reset, natural
first hit and brick/score change, and stable LOSE publication without user input. Its WIN case compiles a temporary test
variant of the same game source with a last-brick initial state, loads it through normal WASM and verifies a 500-point
final frame, persistence and Reset. This local state does **not** prove that the default game can be won by a normal
input sequence.

Direct Node tests compare Native and WASM **complete memory, PC, cycles, versions, status and frames** at initial
publication, a seven-instruction cut, first Tick, first hit, default LOSE frame and subsequent HALT, two consecutive
hits and Reset. A separate Node case verifies Ready-preview publication before start and after Reset. Browser test
servers use dedicated local ports 15173 and 15174 and reject reuse of unrelated services.

Image-size, Guest-work and browser-timing measurements are recorded in the [benchmark ledger](../../tests/perf/README.md).

The **default-start winning replay remains open**. Final-brick tests prove the terminal transition, not that a sequence
of normal `direction ∈ {-1,0,1}` inputs clears all 50 bricks from the shipping initial state. The
799,999/800,000/800,001 host-budget boundary and a final independent Consteval clause audit are separate follow-up work.
