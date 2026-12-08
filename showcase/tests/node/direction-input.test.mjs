import test from 'node:test';
import assert from 'node:assert/strict';

import { DirectionInputLatch } from '../../src/breakout/directionInput.ts';

test('Ready mouse press is consumed once across arbitrarily many preview ticks', () => {
  const input = new DirectionInputLatch();
  input.mouseDown(-1, true);
  assert.equal(input.consume(), -1);
  for (let tick = 0; tick < 20; tick += 1) assert.equal(input.consume(), 0);
  input.pointerUp(0);
  assert.equal(input.consume(), 0);

  input.mouseDown(1, true);
  assert.equal(input.consume(), 1);
  for (let tick = 0; tick < 20; tick += 1) assert.equal(input.consume(), 0);
  input.pointerUp(2);
  assert.equal(input.consume(), 0);
});

test('Ready direction buttons latch once while a playing mouse hold repeats', () => {
  const input = new DirectionInputLatch();
  input.buttonDown(-1, true);
  assert.equal(input.consume(), -1);
  assert.equal(input.consume(), 0);
  input.pointerUp(0);

  input.mouseDown(1, false);
  assert.equal(input.consume(), 1);
  assert.equal(input.consume(), 1);
  input.pointerUp(2);
  assert.equal(input.consume(), 0);
});

test('short keyboard press survives one tick and reset clears every source', () => {
  const input = new DirectionInputLatch();
  input.keyDown(-1);
  input.keyUp(-1);
  assert.equal(input.consume(), -1);
  assert.equal(input.consume(), 0);
  input.keyDown(1);
  assert.equal(input.consume(), 1);
  input.reset();
  assert.equal(input.consume(), 0);
});
