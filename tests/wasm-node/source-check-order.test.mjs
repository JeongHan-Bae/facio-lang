// Test and verification fixture: preserve checked source identity and first-fault order.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { projectPath } from './vm.mjs';
import { runSourceCase } from './compiled-source-case.mjs';

test('dynamic indexed source borrows its frozen element across yield', async () => {
  for (const name of ['dynamic-source', 'parenthesized-source']) {
    for (const budget of [1, 7, 1_000_000]) {
      const directory = name === 'dynamic-source' ? 'source_versions' : 'call_bindings';
      const actual = await runSourceCase(directory, name, 0, budget);
      assert.deepEqual(actual, { status: 8, yields: 1,
        frames: [[{ name: 'seen', values: [7] }]] });
    }
  }
});

test('an earlier indexed source fault precedes a later divide fault', async () => {
  const source = readFileSync(
    projectPath('tests/fixtures/call_bindings/ordered-args.facio'), 'utf8');
  const begin = source.indexOf('a[sample + 2]');
  assert.notEqual(begin, -1);
  for (const budget of [1, 7, 1_000_000]) {
    const actual = await runSourceCase('call_bindings', 'ordered-args', 0, budget);
    assert.deepEqual(actual, { status: -1, yields: 0, reason: 2,
      begin, end: begin + 'a[sample + 2]'.length, published: 0 });
  }
});
