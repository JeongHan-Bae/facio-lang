import { expect, test } from '@playwright/test';
import { compiledVerticalCorridorVariant, compiledWinVariant } from './breakout-test-variants';

test('compiled Breakout starts, accepts keyboard input, pauses and restarts', async ({ page }) => {
  test.setTimeout(60_000);
  await page.goto('index.html');
  const game = page.getByRole('region', { name: 'Breakout game' });
  const status = game.getByTestId('game-status');
  const frameId = game.getByTestId('game-frame-id');
  const paddleX = game.getByTestId('game-paddle-x');
  await expect(status).toHaveText('Ready');
  await expect(frameId).toHaveText('0');
  await expect(game.getByTestId('game-remaining')).toHaveText('50');
  const initialPixels = await game.locator('canvas').evaluate((element) => {
    const canvas = element as HTMLCanvasElement;
    const context = canvas.getContext('2d');
    if (!context) throw new Error('Canvas context missing');
    const pixel = (x: number, y: number) => Array.from(context.getImageData(
      Math.round(x * canvas.width / 640), Math.round(y * canvas.height / 480), 1, 1).data);
    return { corner: pixel(1, 1), brick: pixel(48, 49),
      paddle: pixel(320, 456), ball: pixel(320, 360) };
  });
  expect(initialPixels.corner).toEqual([7, 23, 39, 255]);
  expect(initialPixels.brick).toEqual([87, 197, 175, 255]);
  expect(initialPixels.paddle).toEqual([220, 238, 244, 255]);
  expect(initialPixels.ball).toEqual([255, 222, 138, 255]);

  await page.keyboard.down('ArrowLeft');
  await page.keyboard.press('Space');
  await expect.poll(async () => Number(await frameId.textContent())).toBeGreaterThan(2);
  await page.keyboard.press('Space');
  await page.keyboard.up('ArrowLeft');
  await expect(status).toHaveText('Paused');
  expect(Number(await paddleX.textContent())).toBeLessThan(272 * 256);
  const pausedFrame = await frameId.textContent();
  await page.keyboard.press('ArrowLeft');
  await expect(frameId).toHaveText(pausedFrame ?? '');

  await page.keyboard.press('Enter');
  await expect(status).toHaveText('Ready');
  await expect(frameId).toHaveText('0');
  await expect(game.getByTestId('game-score')).toHaveText('0');
  await expect(game.getByTestId('game-remaining')).toHaveText('50');
});

test('a key tap shorter than one game interval still moves the paddle once', async ({ page }) => {
  await page.goto('index.html');
  const game = page.getByRole('region', { name: 'Breakout game' });
  await expect(game.getByTestId('game-status')).toHaveText('Ready');
  await page.keyboard.press('Space');
  await page.evaluate(() => {
    window.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowLeft' }));
    window.dispatchEvent(new KeyboardEvent('keyup', { key: 'ArrowLeft' }));
  });
  await expect(game.getByTestId('game-paddle-x')).toHaveText(String(267 * 256));
});

test('Ready and post-Reset direction input moves the paddle without starting the ball',
  async ({ page }) => {
    await page.goto('index.html');
    const game = page.getByRole('region', { name: 'Breakout game' });
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    await page.keyboard.press('ArrowLeft');
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(267 * 256));
    await expect(game.getByTestId('game-frame-id')).toHaveText('0');
    await page.keyboard.press('Enter');
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(272 * 256));
    await page.keyboard.press('ArrowRight');
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(277 * 256));
    await expect(game.getByTestId('game-frame-id')).toHaveText('0');
  });

test('mouse buttons provide the same latched left and right input as arrow keys',
  async ({ page }) => {
    await page.goto('index.html');
    const game = page.getByRole('region', { name: 'Breakout game' });
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    const box = await game.locator('canvas').boundingBox();
    if (!box) throw new Error('game board missing');
    await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
    await page.mouse.down({ button: 'left' });
    await page.mouse.up({ button: 'left' });
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(267 * 256));
    await page.keyboard.press('Space');
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(267 * 256));
    await page.keyboard.press('Enter');
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    await page.mouse.down({ button: 'right' });
    await page.mouse.up({ button: 'right' });
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(277 * 256));
    await page.keyboard.press('Space');
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(277 * 256));
  });

test('mouse clicks outside the canvas do not queue paddle input', async ({ page }) => {
  await page.goto('index.html');
  const game = page.getByRole('region', { name: 'Breakout game' });
  await expect(game.getByTestId('game-status')).toHaveText('Ready');
  const heading = await game.locator('.game-heading h1').boundingBox();
  if (!heading) throw new Error('game heading missing');
  const x = heading.x + heading.width / 2;
  const y = heading.y + heading.height / 2;
  for (const button of ['left', 'right'] as const) {
    await page.mouse.click(x, y, { button });
    await page.keyboard.press('Space');
    await expect.poll(async () => Number(await game.getByTestId('game-frame-id').textContent()))
      .toBeGreaterThan(2);
    await page.keyboard.press('Space');
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(272 * 256));
    await page.keyboard.press('Enter');
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(272 * 256));
  }
});

test('control and repository clicks do not steer the paddle', async ({ page }) => {
  await page.goto('index.html');
  const game = page.getByRole('region', { name: 'Breakout game' });
  await expect(game.getByTestId('game-status')).toHaveText('Ready');
  await game.getByRole('button', { name: 'Move right' }).click();
  await expect(game.locator('.game-keymap button:focus-visible')).toHaveCount(0);
  await game.getByRole('button', { name: 'Start or pause' }).click();
  await expect(game.getByTestId('game-paddle-x')).toHaveText(String(277 * 256));
  await page.keyboard.press('Space');
  await expect(game.getByTestId('game-status')).toHaveText('Paused');
  await expect(game.locator('.game-keymap button:focus-visible')).toHaveCount(0);
  await game.getByRole('button', { name: 'Reset game' }).click();
  await expect(game.getByTestId('game-status')).toHaveText('Ready');
  await game.getByRole('button', { name: 'Move left' }).click();
  await game.getByRole('button', { name: 'Start or pause' }).click();
  await expect(game.getByTestId('game-paddle-x')).toHaveText(String(267 * 256));
  const link = game.getByRole('link', { name: 'Visit FacIO-Lang Repo' });
  await expect(link).toHaveAttribute('href', /github\.com\/[^/]+\/[^/#]+#readme$/);
  await link.hover();
  await expect(game.getByText('Visit FacIO-Lang Repo', { exact: true })).toBeVisible();
  await game.getByRole('button', { name: 'Reset game' }).click();
  const box = await link.boundingBox();
  if (!box) throw new Error('GitHub link missing');
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down({ button: 'left' });
  await page.mouse.move(box.x - 20, box.y + box.height / 2);
  await page.mouse.up({ button: 'left' });
  await game.getByRole('button', { name: 'Start or pause' }).click();
  await expect(game.getByTestId('game-paddle-x')).toHaveText(String(272 * 256));
});

test('desktop game layout recalculates as one centered unit on resize', async ({ page }) => {
  await page.goto('index.html');
  await expect(page.getByTestId('game-status')).toHaveText('Ready');
  await expect(page.locator('input[type="file"]')).toHaveCount(0);
  const measure = () => page.evaluate(() => {
    const board = document.querySelector('canvas')?.getBoundingClientRect();
    const side = document.querySelector('.game-sidebar')?.getBoundingClientRect();
    const keys = document.querySelector('.game-keymap')?.getBoundingClientRect();
    if (!board || !side || !keys) throw new Error('game layout missing');
    const canvas = document.querySelector('canvas') as HTMLCanvasElement;
    return {
      boardWidth: board.width, boardTop: board.top, sideTop: side.top,
      gap: side.left - board.right,
      margins: [board.left, window.innerWidth - side.right],
      keyTop: keys.top,
      scrollHeight: document.documentElement.scrollHeight,
      viewportHeight: window.innerHeight,
      backgroundHeight: document.documentElement.getBoundingClientRect().height,
      backgroundImage: getComputedStyle(document.documentElement).backgroundImage,
      backingWidth: canvas.width,
      expectedBackingWidth: Math.round(canvas.clientWidth * window.devicePixelRatio),
    };
  });
  const wide = await measure();
  expect(Math.abs(wide.gap - 0.024 * 1280)).toBeLessThan(2);
  expect(Math.abs(wide.margins[0] - wide.margins[1])).toBeLessThan(2);
  expect(Math.abs(wide.boardTop - wide.sideTop)).toBeLessThan(2);
  expect(Math.abs(wide.keyTop - wide.viewportHeight / 2)).toBeLessThan(2);
  expect(wide.scrollHeight).toBeLessThanOrEqual(wide.viewportHeight);
  expect(wide.backgroundHeight).toBeGreaterThanOrEqual(wide.viewportHeight);
  expect(wide.backgroundImage).toContain('radial-gradient');
  expect(Math.abs(wide.backingWidth - wide.expectedBackingWidth)).toBeLessThanOrEqual(1);
  await page.setViewportSize({ width: 1100, height: 720 });
  await expect.poll(async () => (await measure()).boardWidth).toBeLessThan(wide.boardWidth);
  const narrow = await measure();
  expect(narrow.boardWidth).toBeLessThan(wide.boardWidth);
  expect(narrow.boardTop).toBeGreaterThan(wide.boardTop);
  expect(Math.abs(narrow.gap - 0.024 * 1100)).toBeLessThan(2);
  expect(Math.abs(narrow.margins[0] - narrow.margins[1])).toBeLessThan(2);
  expect(narrow.backgroundHeight).toBeGreaterThanOrEqual(narrow.viewportHeight);
});

test('portrait layout places the repository link, board and icon controls in one fitted column',
  async ({ page }) => {
    await page.setViewportSize({ width: 390, height: 844 });
    await page.goto('index.html');
    const game = page.getByRole('region', { name: 'Breakout game' });
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    const measure = () => page.evaluate(() => {
      const rect = (element: Element | null) => {
        const bounds = element?.getBoundingClientRect();
        if (!bounds) throw new Error('portrait game layout missing');
        return { left: bounds.left, right: bounds.right, top: bounds.top,
          bottom: bounds.bottom, width: bounds.width, height: bounds.height };
      };
      const panel = rect(document.querySelector('.game-panel'));
      const github = rect(document.querySelector('.github-link'));
      const board = rect(document.querySelector('canvas'));
      const buttons = Array.from(document.querySelectorAll('.game-keymap button'))
        .map(rect);
      if (buttons.length !== 4) throw new Error('portrait controls missing');
      return {
        panel, github, board, buttons,
        viewportWidth: window.innerWidth, viewportHeight: window.innerHeight,
        scrollWidth: document.documentElement.scrollWidth,
        scrollHeight: document.documentElement.scrollHeight,
      };
    });
    const portrait = await measure();
    expect(portrait.github.bottom).toBeLessThan(portrait.board.top);
    expect(portrait.board.bottom).toBeLessThan(portrait.buttons[0].top);
    expect(portrait.buttons[0].top).toBe(portrait.buttons[1].top);
    expect(portrait.buttons[2].top).toBe(portrait.buttons[3].top);
    expect(portrait.buttons[2].top).toBeGreaterThan(portrait.buttons[0].bottom);
    expect(Math.abs((portrait.buttons[0].left + portrait.buttons[1].right) / 2 -
      (portrait.board.left + portrait.board.right) / 2)).toBeLessThan(2);
    expect(portrait.buttons[0].width).toBeLessThan(portrait.board.width / 3);
    expect(Math.abs(portrait.buttons[0].width / portrait.buttons[0].height - 2)).toBeLessThan(0.02);
    expect(Math.abs(portrait.panel.left -
      (portrait.viewportWidth - portrait.panel.right))).toBeLessThan(2);
    expect(portrait.scrollWidth).toBeLessThanOrEqual(portrait.viewportWidth);
    expect(portrait.scrollHeight).toBeLessThanOrEqual(portrait.viewportHeight);
    await expect(game.locator('.game-keymap > div > span').first()).toBeHidden();
    await expect(game.locator('.game-portrait-icon').first()).toBeVisible();
    await game.getByRole('button', { name: 'Move left' }).dispatchEvent('pointerdown',
      { pointerType: 'touch', button: 0, bubbles: true });
    await expect(game.getByTestId('game-paddle-x')).toHaveText(String(267 * 256));
    await game.getByRole('button', { name: 'Start or pause' }).click();
    await expect(game.getByTestId('game-status')).toHaveText('Playing');
    await game.getByRole('button', { name: 'Reset game' }).click();
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    await page.setViewportSize({ width: 320, height: 568 });
    await expect.poll(async () => (await measure()).board.width).toBeLessThan(portrait.board.width);
    const compact = await measure();
    expect(compact.panel.bottom).toBeLessThanOrEqual(compact.viewportHeight);
    expect(compact.scrollHeight).toBeLessThanOrEqual(compact.viewportHeight);
    expect(Math.abs(compact.buttons[0].width / compact.buttons[0].height - 2)).toBeLessThan(0.02);
  });

test('device mode switches after loading recalculate against the CSS viewport',
  async ({ page }) => {
    await page.goto('index.html');
    const game = page.getByRole('region', { name: 'Breakout game' });
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    const device = await page.context().newCDPSession(page);
    await device.send('Emulation.setDeviceMetricsOverride', {
      width: 375, height: 667, deviceScaleFactor: 2, mobile: true,
    });
    await expect(game).toHaveClass(/game-panel--portrait/);
    await expect.poll(() => page.evaluate(() => {
      const board = document.querySelector('canvas')?.getBoundingClientRect();
      const github = document.querySelector('.github-link')?.getBoundingClientRect();
      if (!board || !github) throw new Error('game layout missing');
      return board.right <= document.documentElement.clientWidth &&
        github.right <= document.documentElement.clientWidth &&
        board.bottom <= document.documentElement.clientHeight;
    })).toBe(true);
    await device.send('Emulation.clearDeviceMetricsOverride');
    await expect(game).not.toHaveClass(/game-panel--portrait/);
    await expect.poll(() => page.evaluate(() => {
      const board = document.querySelector('canvas')?.getBoundingClientRect();
      const side = document.querySelector('.game-sidebar')?.getBoundingClientRect();
      return Boolean(board && side && side.left > board.right &&
        side.right <= document.documentElement.clientWidth);
    })).toBe(true);
  });

test('vertical travel beside cleared columns publishes each tick without a skipped display interval',
  async ({ page }) => {
    test.setTimeout(30_000);
    const image = compiledVerticalCorridorVariant();
    await page.route('**/breakout.subleq.json', (route) =>
      route.fulfill({ status: 200, contentType: 'application/json', body: image }));
    await page.goto('index.html');
    const game = page.getByRole('region', { name: 'Breakout game' });
    await expect(game.getByTestId('game-status')).toHaveText('Ready');
    await expect(game.getByTestId('game-score')).toHaveText('100');
    await expect(game.getByTestId('game-remaining')).toHaveText('40');
    const elapsed = await page.evaluate(async () => {
      const frame = document.querySelector('[data-testid="game-frame-id"]');
      if (!frame) throw new Error('game frame missing');
      return new Promise<number>((resolve, reject) => {
        const began = performance.now();
        const timeout = window.setTimeout(() => {
          observer.disconnect();
          reject(new Error('vertical corridor did not publish twelve frames'));
        }, 10_000);
        const observer = new MutationObserver(() => {
          if (Number(frame.textContent) < 12) return;
          observer.disconnect();
          window.clearTimeout(timeout);
          resolve(performance.now() - began);
        });
        observer.observe(frame, { childList: true, characterData: true, subtree: true });
        window.dispatchEvent(new KeyboardEvent('keydown', { key: ' ', bubbles: true }));
      });
    });
    console.log(`CORRIDOR_FRAME_PACE ${elapsed.toFixed(1)}ms for 12 ticks`);
    expect(elapsed).toBeLessThan(260);
  });

test('first compiled brick hit removes its Canvas rectangle and increases score', async ({ page }) => {
  test.setTimeout(60_000);
  await page.goto('index.html');
  const game = page.getByRole('region', { name: 'Breakout game' });
  await expect(game.getByTestId('game-status')).toHaveText('Ready');
  await page.keyboard.press('Space');
  await expect(game.getByTestId('game-score')).toHaveText('10');
  await page.keyboard.press('Space');
  await expect(game.getByTestId('game-remaining')).toHaveText('49');
  await expect.poll(async () => game.locator('canvas').evaluate((element) => {
    const canvas = element as HTMLCanvasElement;
    const context = canvas.getContext('2d');
    if (!context) throw new Error('Canvas context missing');
    return Array.from(context.getImageData(
      Math.round(468 * canvas.width / 640), Math.round(145 * canvas.height / 480),
      1, 1).data).join(',');
  })).toBe('7,23,39,255');
});

test('a normal unattended game publishes LOSE and keeps its terminal frame', async ({ page }) => {
  test.setTimeout(30_000);
  await page.goto('index.html');
  const game = page.getByRole('region', { name: 'Breakout game' });
  await expect(game.getByTestId('game-status')).toHaveText('Ready');
  await page.keyboard.press('Space');
  await expect(game.getByTestId('game-status')).toHaveText('LOSE', { timeout: 20_000 });
  const finalFrame = await game.getByTestId('game-frame-id').textContent();
  expect(Number(finalFrame)).toBeGreaterThan(51);
  await expect(game.getByTestId('game-remaining')).toHaveText('49');
  await page.keyboard.press('Space');
  await expect(game.getByTestId('game-status')).toHaveText('LOSE');
  await expect(game.getByTestId('game-frame-id')).toHaveText(finalFrame ?? '');
});

test('compiler-generated final-brick variant renders WIN, halts and restarts', async ({ page }) => {
  test.setTimeout(60_000);
  const image = compiledWinVariant();
  await page.route('**/breakout.subleq.json', (route) =>
    route.fulfill({ status: 200, contentType: 'application/json', body: image }));
  await page.goto('index.html');
  const game = page.getByRole('region', { name: 'Breakout game' });
  const status = game.getByTestId('game-status');
  const frameId = game.getByTestId('game-frame-id');
  await expect(status).toHaveText('Ready');
  await expect(game.getByTestId('game-score')).toHaveText('490');
  await expect(game.getByTestId('game-remaining')).toHaveText('1');
  await page.keyboard.press('Space');
  await expect(status).toHaveText('WIN');
  await expect(game.getByTestId('game-score')).toHaveText('500');
  await expect(game.getByTestId('game-remaining')).toHaveText('0');
  const border = await game.locator('canvas').evaluate((element) => {
    const canvas = element as HTMLCanvasElement;
    const context = canvas.getContext('2d');
    if (!context) throw new Error('Canvas context missing');
    const x = Math.round(canvas.width / 640);
    const pixel = (y: number) => Array.from(context.getImageData(x, y, 1, 1).data);
    return { atBanner: pixel(Math.round(canvas.height / 2)),
      aboveBanner: pixel(Math.round(canvas.height / 4)) };
  });
  expect(border.atBanner).toEqual(border.aboveBanner);
  const wonFrame = await frameId.textContent();
  await page.keyboard.press('Space');
  await expect(status).toHaveText('WIN');
  await expect(frameId).toHaveText(wonFrame ?? '');
  await page.keyboard.press('Enter');
  await expect(status).toHaveText('Ready');
  await expect(game.getByTestId('game-score')).toHaveText('490');
  await expect(game.getByTestId('game-remaining')).toHaveText('1');
});
