import type { GameFrame } from './model';

export function drawFrame(canvas: HTMLCanvasElement, frame: GameFrame): void {
  const pixel = (value: number) => value / frame.scale;
  const width = pixel(frame.width);
  const height = pixel(frame.height);
  const density = window.devicePixelRatio || 1;
  const backingWidth = Math.max(1, Math.round(canvas.clientWidth * density));
  const backingHeight = Math.max(1, Math.round(canvas.clientHeight * density));
  if (canvas.width !== backingWidth || canvas.height !== backingHeight) {
    canvas.width = backingWidth;
    canvas.height = backingHeight;
  }
  const context = canvas.getContext('2d');
  if (!context) throw new Error('Canvas 2D context is unavailable');
  context.setTransform(backingWidth / width, 0, 0, backingHeight / height, 0, 0);
  context.fillStyle = '#071727';
  context.fillRect(0, 0, width, height);
  context.strokeStyle = '#2b6175';
  context.lineWidth = 2;
  const outline = window.getComputedStyle(canvas);
  const innerRadius = Math.max(0,
    parseFloat(outline.borderTopLeftRadius) - parseFloat(outline.borderTopWidth));
  context.beginPath();
  context.roundRect(1, 1, width - 2, height - 2,
    innerRadius * width / canvas.clientWidth);
  context.stroke();

  for (let index = 0; index < frame.bricks.length; ++index) {
    if (frame.bricks[index] !== 1) continue;
    const row = Math.floor(index / frame.columns);
    const column = index % frame.columns;
    const x = frame.brickLeft + column * frame.brickStepX;
    const y = frame.brickTop + row * frame.brickStepY;
    context.fillStyle = ['#57c5af', '#f4c16f', '#fa8e79', '#8da7ed', '#d997ce'][row];
    context.fillRect(pixel(x), pixel(y), pixel(frame.brickWidth), pixel(frame.brickHeight));
  }

  context.fillStyle = '#dceef4';
  context.fillRect(pixel(frame.paddleX), pixel(frame.paddleY),
                   pixel(frame.paddleWidth), pixel(frame.paddleHeight));
  context.beginPath();
  context.arc(pixel(frame.ballX), pixel(frame.ballY), pixel(frame.ballRadius), 0, Math.PI * 2);
  context.fillStyle = '#ffde8a';
  context.fill();
  context.fillStyle = '#dceef4';
  context.font = 'bold 14px ui-sans-serif, system-ui, sans-serif';
  context.textAlign = 'right';
  context.fillText(`Score ${frame.score}`, width - 12, 22);
  if (frame.status !== 0) {
    const inset = 16;
    context.fillStyle = '#071727cc';
    context.fillRect(inset, height / 2 - 54, width - 2 * inset, 108);
    context.fillStyle = '#ffde8a';
    context.font = 'bold 38px ui-sans-serif, system-ui, sans-serif';
    context.textAlign = 'center';
    context.fillText(frame.status === 1 ? 'YOU WIN' : 'GAME OVER', width / 2, height / 2 + 12);
  }
}
