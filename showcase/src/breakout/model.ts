import type { ProgramImage, WasmModule } from '../runtime/wasm';

export type Phase = 'loading' | 'ready' | 'playing' | 'paused' | 'won' | 'lost' | 'error';
export type GameFrame = {
  scale: number;
  width: number;
  height: number;
  rows: number;
  columns: number;
  brickLeft: number;
  brickTop: number;
  brickStepX: number;
  brickStepY: number;
  brickWidth: number;
  brickHeight: number;
  ballX: number;
  ballY: number;
  ballVx: number;
  ballVy: number;
  ballRadius: number;
  paddleX: number;
  paddleY: number;
  paddleWidth: number;
  paddleHeight: number;
  id: number;
  status: number;
  score: number;
  remaining: number;
  bricks: number[];
};

export type Machine = { vm: WasmModule; program: ProgramImage };
export type Layout = {
  boardWidth: number;
  boardHeight: number;
  sidebarWidth: number;
  gap: number;
  left: number;
  top: number;
  statusTop: number;
  keymapTop: number;
  scale: number;
  brandFontSize: number;
  headingFontSize: number;
  iconSize: number;
  keyHeight: number;
  keyColumnGap: number;
  keyWidth: number;
};
