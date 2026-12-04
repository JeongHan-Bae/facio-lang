import type { Layout } from './model';

export function calculateLayout(): Layout {
  const width = window.innerWidth;
  const height = window.innerHeight;
  const verticalInset = Math.max(20, Math.round(height * 0.03));
  const horizontalInset = Math.max(12, Math.round(width * 0.012));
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
