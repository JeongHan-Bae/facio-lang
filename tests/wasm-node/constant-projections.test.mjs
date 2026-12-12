// Test and verification fixture: run named and anonymous constant projections on Release WASM.
import test from 'node:test';
import assert from 'node:assert/strict';
import { runSourceCase } from './compiled-source-case.mjs';

test('named and anonymous aggregate repeat counts execute on Release WASM', async () => {
  for (const name of ['repeat-local', 'repeat-aggregate',
    'repeat-literal-list', 'repeat-literal-record']) {
    let expected;
    for (const budget of [1, 7, 1_000_000]) {
      const actual = await runSourceCase('mid_constants', name, 5, budget);
      assert.equal(actual.status, 8);
      assert.deepEqual(actual.frames, [[{ name: 'result', values: [5] }]]);
      if (expected) assert.deepEqual(actual, expected);
      else expected = actual;
    }
  }
});
