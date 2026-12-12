# FacIO Breakout Showcase rules

- Showcase displays only Breakout compiled by `facioc`. The page must use the Release `subleq-vm` to load the fixed
  compiler artifact `breakout.subleq.json`. Never offer Program Image upload, selection, drag-and-drop, paste, or
  arbitrary URL loading. Keep machine inspection and other image validation in Node tests, outside the product page.
- The published `dist/` may contain only `index.html`, page JS/CSS bundles, `favicon.svg`, `breakout.subleq.json`,
  `wasm/subleq-vm.js`, and `wasm/subleq-vm.wasm`. Exclude Debug VM, BDD and benchmark resources, other example images,
  test entries, and scripts. Check the actual file list when changing the build.
- TypeScript calculates page dimensions and positions on initial open and on window or visual viewport changes, then
  assigns fixed pixel sizes to the game group. CSS must not use media queries, viewport units, `clamp()`, or automatic
  size rules to decide game layout; those can oscillate near a threshold. Derive the canvas, side panel, gap, text, and
  key sizes as one group. Preserve a minimum vertical margin, scale the whole group when width is limited, and allow
  side space on wide screens.
- Organize colors in `src/**/*.css` in three layers: palette variables with literal values, semantic variables for page,
  text, borders, and interaction states, then normal styles. Normal styles use semantic variables only, never literal
  colors or palette variables directly. Check hover, focus, and Canvas consistency when adding a color.
- Playwright verifies only Breakout page behavior at the Vite development entry and a nested built entry. Verify WASM
  machine behavior, images, budgets, and Native/WASM comparisons directly with Node in `tests/wasm-node/`. Test Web Host
  input scheduling and Program Image parsing under `showcase/tests/node/`.
- Keep directional input as an event latch: a Ready mouse or button press supplies one preview command, while a held
  control during play may supply subsequent commands. Test tick ordering with Node's native test runner and explicit
  latch consumption. Page BDD waits for observable state; do not use wall-clock sleeps to claim input ordering.
- Keep `BreakoutGame.tsx` focused on page structure, style binding, and UI event wiring. Put game state and input
  scheduling in `useBreakoutGame.ts`, size calculations in `layout.ts`, canvas drawing in `canvas.ts`, frame conversion
  and publication scheduling in `machine.ts`, and shared types in `model.ts`. Preserve one-way dependencies from page to
  VM logic; do not move computation or resource management back into TSX.
- `src/runtime/wasm.ts` is the Release VM host adapter. Keep only Emscripten bindings that are actually called, Program
  Image parsing and limit checks, image loading, input submission, frame reading, and error translation. `src/breakout/`
  owns VM state progression and Breakout-specific frame interpretation; direct VM diagnostics belong in
  `tests/wasm-node/`.
  Search real call sites before keeping a symbol. Delete unused definitions instead of suppressing warnings with
  artificial references, exports, or declarations. Split new adapter responsibilities by boundary rather than
  accumulating unrelated logic in `wasm.ts`.
- Treat Program Image JSON objects as unordered mappings. Sort export names explicitly before making indexed WASM
  descriptors or reading frames; never use JSON or JavaScript object enumeration order as a semantic contract.
