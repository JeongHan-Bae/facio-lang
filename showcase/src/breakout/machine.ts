import { readFrame, wasmError } from '../runtime/wasm';
import type { ProgramImage, WasmModule } from '../runtime/wasm';
import type { GameFrame, Machine } from './model';

function decodeFrame(vm: WasmModule, program: ProgramImage): GameFrame {
  const published = readFrame(vm, program);
  const words = published.frame;
  if (Object.keys(published).length !== 1 || !words || words.length !== 74 ||
      words[0] <= 0 || words[3] !== 5 || words[4] !== 10 ||
      words.slice(24).some((alive) => alive !== 0 && alive !== 1)) {
    throw new Error('Compiled Breakout Frame violates its host contract');
  }
  return {
    scale: words[0], width: words[1], height: words[2],
    rows: words[3], columns: words[4], brickLeft: words[5], brickTop: words[6],
    brickStepX: words[7], brickStepY: words[8],
    brickWidth: words[9], brickHeight: words[10],
    ballX: words[11], ballY: words[12], ballVx: words[13], ballVy: words[14],
    ballRadius: words[15], paddleX: words[16], paddleY: words[17],
    paddleWidth: words[18], paddleHeight: words[19],
    id: words[20], status: words[21], score: words[22], remaining: words[23],
    bricks: words.slice(24),
  };
}

export function runUntilPublication(machine: Machine, maxSlices: number): GameFrame | null {
  const sliceBudget = Math.min(50_000, machine.vm._vm_max_instruction_budget());
  for (let slice = 0; slice < maxSlices; ++slice) {
    const status = machine.vm._vm_run(sliceBudget);
    if (status < 0) throw new Error(wasmError(machine.vm));
    if (status === 2) continue;
    if (status !== 4) throw new Error(`Expected a published Frame, got VM status ${status}`);
    return decodeFrame(machine.vm, machine.program);
  }
  return null;
}
