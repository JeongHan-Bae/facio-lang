import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

function compileVariant(name: string, replacements: ReadonlyArray<readonly [string, string]>): string {
  const sourcePath = fileURLToPath(new URL('../../examples/breakout/breakout.facio', import.meta.url));
  const compiler = fileURLToPath(new URL('../../build-native/compiler/facioc', import.meta.url));
  let source = readFileSync(sourcePath, 'utf8');
  const replaceOnce = (before: string, after: string): void => {
    if (source.split(before).length !== 2) throw new Error(`${name} fixture source changed: ${before}`);
    source = source.replace(before, after);
  };
  for (const [before, after] of replacements) replaceOnce(before, after);
  const directory = mkdtempSync(join(tmpdir(), `subleq-breakout-${name}-`));
  try {
    const input = join(directory, `${name}.facio`);
    const output = join(directory, `${name}.subleq.json`);
    writeFileSync(input, source);
    execFileSync(compiler, ['--target', 'subleq', input, '-o', output], { encoding: 'utf8' });
    return readFileSync(output, 'utf8');
  } finally {
    rmSync(directory, { recursive: true, force: true });
  }
}

export function compiledWinVariant(): string {
  return compileVariant('win', [
    ['x: 320 * SCALE, y: 360 * SCALE',
     'x: 82 * SCALE + 3 * SCALE / 4, y: 160 * SCALE + SCALE / 4'],
    ['x: 3 * SCALE, y: -4 * SCALE', 'x: -4 * SCALE, y: -3 * SCALE'],
    ['frame.score = 0;', 'frame.score = 490;'],
    ['frame.remaining_bricks = BRICK_COUNT;', 'frame.remaining_bricks = 1;'],
    ['frame.bricks[i] = 1;',
     'if (i == 41) { frame.bricks[i] = 1; } else { frame.bricks[i] = 0; }'],
    ['row_remaining[row] = COLS;',
     'if (row == 4) { row_remaining[row] = 1; } else { row_remaining[row] = 0; }'],
    ['has_empty_row = false;', 'has_empty_row = true;'],
  ]);
}
export function compiledVerticalCorridorVariant(): string {
  return compileVariant('vertical-corridor', [
    ['x: 320 * SCALE, y: 360 * SCALE', 'x: 530 * SCALE, y: 100 * SCALE'],
    ['x: 3 * SCALE, y: -4 * SCALE', 'x: 0, y: -5 * SCALE'],
    ['frame.score = 0;', 'frame.score = 100;'],
    ['frame.remaining_bricks = BRICK_COUNT;', 'frame.remaining_bricks = 40;'],
    ['frame.bricks[i] = 1;',
     'if (i % COLS < 8) { frame.bricks[i] = 1; } else { frame.bricks[i] = 0; }'],
    ['row_remaining[row] = COLS;', 'row_remaining[row] = 8;'],
  ]);
}
