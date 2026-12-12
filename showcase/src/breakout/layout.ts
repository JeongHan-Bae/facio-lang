import type { Layout } from './model';

export function calculateLayout(): Layout {
  const width = document.documentElement.clientWidth || window.innerWidth;
  const height = document.documentElement.clientHeight || window.innerHeight;
  const verticalInset = Math.max(20, Math.round(height * 0.03));
  const horizontalInset = Math.max(12, Math.round(width * 0.012));
  if (height > width) {
    const availableWidth = Math.max(1, width - 2 * horizontalInset);
    const availableHeight = Math.max(1, height - 2 * verticalInset);
    const nominalGap = Math.max(8, Math.round(width * 0.024));
    const nominalIcon = 32;
    const nominalKeyWidth = Math.min(112, availableWidth * 0.3);
    const nominalKeyHeight = nominalKeyWidth / 2;
    const nominalHeight = nominalIcon + 3 * nominalGap +
      availableWidth * 0.75 + 2 * nominalKeyHeight;
    const scale = Math.min(1, availableHeight / nominalHeight);
    const boardWidth = Math.round(availableWidth * scale);
    const boardHeight = Math.round(boardWidth * 0.75);
    const gap = Math.round(nominalGap * scale);
    const iconSize = Math.round(nominalIcon * scale);
    const keyWidth = Math.round(nominalKeyWidth * scale);
    const keyHeight = keyWidth / 2;
    const keymapWidth = 2 * keyWidth + gap;
    const panelHeight = iconSize + 3 * gap + boardHeight + 2 * keyHeight;
    return {
      portrait: true, panelWidth: boardWidth, panelHeight,
      boardWidth, boardHeight, sidebarWidth: keymapWidth, gap, scale,
      left: Math.max(0, Math.floor((width - boardWidth) / 2)),
      top: Math.max(0, Math.floor((height - panelHeight) / 2)),
      statusTop: 0, keymapTop: 0,
      brandFontSize: 0, headingFontSize: 0, iconSize,
      keyHeight, keyColumnGap: gap, keyWidth,
    };
  }
  const gap = Math.round(width * 0.024);
  const nominalBoardHeight = Math.max(1, height - 2 * verticalInset);
  const nominalBoardWidth = nominalBoardHeight * 4 / 3;
  const nominalSidebarWidth = nominalBoardWidth * 0.3;
  const availableWidth = Math.max(1, width - 2 * horizontalInset - gap);
  const scale = Math.min(1, availableWidth /
    (nominalBoardWidth + nominalSidebarWidth));
  const boardWidth = Math.round(nominalBoardWidth * scale);
  const boardHeight = Math.round(nominalBoardHeight * scale);
  const sidebarWidth = Math.round(nominalSidebarWidth * scale);
  const keyColumnGap = 14 * scale;
  return {
    portrait: false,
    panelWidth: boardWidth + gap + sidebarWidth,
    panelHeight: boardHeight,
    boardWidth, boardHeight, sidebarWidth, gap, scale,
    left: Math.max(0, (width - boardWidth - sidebarWidth - gap) / 2),
    top: Math.max(0, Math.floor((height - boardHeight) / 2)),
    statusTop: Math.round(boardHeight * 0.29),
    keymapTop: Math.round(boardHeight / 2),
    brandFontSize: Math.round(22 * scale),
    headingFontSize: Math.round(54 * scale),
    iconSize: Math.round(28 * scale),
    keyHeight: Math.round(42 * scale),
    keyColumnGap,
    keyWidth: Math.max(1, (sidebarWidth - keyColumnGap) / 2),
  };
}
