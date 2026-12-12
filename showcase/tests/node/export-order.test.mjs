// Test and verification fixture: Web Host Program Image JSON object order.
import test from 'node:test';
import assert from 'node:assert/strict';

import { parseProgram } from '../../src/runtime/wasm.ts';
import { imageFrom } from '../../../tests/wasm-node/vm.mjs';

test('Web Host derives indexed export order from UTF-8 names, not JSON object layout', () => {
  const base = imageFrom('tests/fixtures/runtime/independent-image.json');
  const binding = base.exports.result;
  const names = ['😀', 'zeta', '\uE000', 'alpha'];
  const forward = { ...base, exports: Object.fromEntries(names.map((name) => [name, binding])) };
  const reversed = { ...base, exports: Object.fromEntries(names.toReversed()
    .map((name) => [name, binding])) };
  const expected = ['alpha', 'zeta', '\uE000', '😀'];
  assert.deepEqual(parseProgram(forward).exports.map((item) => item.name), expected);
  assert.deepEqual(parseProgram(reversed).exports.map((item) => item.name), expected);
});
