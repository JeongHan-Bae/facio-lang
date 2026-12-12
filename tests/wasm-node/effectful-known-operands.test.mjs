// Test and verification fixture: preserve faults while using a known projected operand.
import test from 'node:test';
import assert from 'node:assert/strict';
import { runSourceCase } from './compiled-source-case.mjs';

test('known divisor and remainder keep inner division faults on Release WASM', async () => {
  for (const [name, expected] of [
    ['effectful-known-divisor', 4],
    ['effectful-known-remainder', 1],
  ]) {
    for (const budget of [1, 7, 1_000_000]) {
      for (const sample of [0, 1, 5, -1]) {
        const actual = await runSourceCase('mid_constants', name, sample, budget);
        if (sample === 0) {
          assert.equal(actual.status, -1);
          assert.equal(actual.published, 0);
        } else {
          assert.equal(actual.status, 8);
          assert.deepEqual(actual.frames, [[{ name: 'result', values: [expected] }]]);
        }
      }
    }
  }
});

test('dead writes expose stable constants without dropping inner faults on Release WASM', async () => {
  for (const name of ['dead-write-effectful-divisor',
    'dead-write-effectful-expression', 'dead-write-effectful-list']) {
    for (const budget of [1, 7, 1_000_000]) {
      for (const sample of [0, 1, 5, -1]) {
        const actual = await runSourceCase('mid_constants', name, sample, budget);
        if (sample === 0) {
          assert.equal(actual.status, -1);
          assert.equal(actual.published, 0);
        } else {
          assert.equal(actual.status, 8);
          assert.deepEqual(actual.frames, [[{ name: 'result', values: [4] }]]);
        }
      }
    }
  }
});
