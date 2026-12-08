# Playwright test rules

- Use Playwright only for Breakout page behavior. Run VM and input scheduling logic with Node's native test runner.
- Do not sleep in a Playwright test. `waitForTimeout`, passive `setTimeout` waits, and a fixed number of animation frames
  are forbidden as synchronization. A timeout may only bound failure of an event-driven wait.
- Do not use a fixed snapshot or expected state as a substitute for an event boundary. Capture the relevant starting
  state, trigger one action, and wait for the resulting observable transition or an explicit completion event before
  asserting values. To prove that no extra transition occurs, synchronize on the next relevant completion event; an
  immediate equality check after an arbitrary delay is not evidence.
- Register an event waiter before the action that can emit it. Use Node's native `node:events` or a Promise latch for
  cross-process test signals, and Playwright's event or locator waiters for page signals. Keep assertions on externally
  visible Breakout behavior; test exact tick ordering in Node unit tests.
