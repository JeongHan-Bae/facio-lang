import { useBreakoutGame } from './useBreakoutGame';
import './game.css';

// The icon uses the same inline path as Typed-Markdown-Compiler's GitHub link.
const githubIconPath = 'M12 .297a12 12 0 0 0-3.79 23.39c.6.11.82-.26.82-.58v-2.25c-3.34.73-4.04-1.61-4.04-1.61-.55-1.39-1.34-1.76-1.34-1.76-1.09-.75.08-.74.08-.74 1.2.09 1.84 1.23 1.84 1.23 1.07 1.83 2.81 1.3 3.5.99.11-.77.42-1.3.76-1.6-2.67-.3-5.47-1.33-5.47-5.93 0-1.31.47-2.38 1.24-3.22-.13-.3-.54-1.52.12-3.18 0 0 1.01-.32 3.3 1.23a11.5 11.5 0 0 1 6 0c2.29-1.55 3.3-1.23 3.3-1.23.66 1.66.25 2.88.12 3.18.77.84 1.24 1.91 1.24 3.22 0 4.61-2.8 5.62-5.48 5.92.43.37.81 1.1.81 2.22v3.29c0 .32.22.69.83.57A12 12 0 0 0 12 .297';
const configuredRepository = import.meta.env.VITE_GITHUB_REPOSITORY?.trim();
const repository = configuredRepository && /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(configuredRepository)
  ? configuredRepository : 'JeongHan-Bae/facio-lang';

export function BreakoutGame() {
  const { canvasRef, layout, phase, frame, message, phaseLabel, canvasMouseDown,
    directionButtonDown, queueDirectionTap, toggle, reset } = useBreakoutGame();
  return <section className={`game-panel${layout.portrait ? ' game-panel--portrait' : ''}`}
    aria-label="Breakout game"
    style={{
      width: layout.panelWidth,
      height: layout.panelHeight,
      left: layout.left,
      top: layout.top,
      gridTemplateColumns: layout.portrait
        ? `${layout.boardWidth}px` : `${layout.boardWidth}px ${layout.sidebarWidth}px`,
      gridTemplateRows: layout.portrait
        ? `${layout.iconSize}px ${layout.boardHeight}px ${2 * layout.keyHeight + layout.gap}px`
        : undefined,
      columnGap: layout.portrait ? undefined : layout.gap,
      rowGap: layout.portrait ? layout.gap : undefined,
    }}>
    <div className="game-sidebar" style={{ width: layout.sidebarWidth,
      fontSize: 16 * layout.scale }}>
      <div className="game-heading">
        <div className="game-brand-row" style={{ height: layout.iconSize }}>
          <p className="eyebrow" style={{ fontSize: layout.brandFontSize,
            lineHeight: `${layout.iconSize}px` }}>FacIO Showcase</p>
          <a className="github-link" href={`https://github.com/${repository}#readme`}
            style={{ width: layout.iconSize, height: layout.iconSize,
              flexBasis: layout.iconSize }}
            onClick={(event) => event.currentTarget.blur()}
            target="_blank" rel="noreferrer" aria-label="Visit FacIO-Lang Repo">
            <svg viewBox="0 0 24 24" aria-hidden="true" focusable="false"
              style={{ width: layout.iconSize, height: layout.iconSize }}>
              <path fill="currentColor" d={githubIconPath} />
            </svg>
            <span className="github-tooltip" aria-hidden="true"
              style={{ top: layout.iconSize + 10 }}>Visit FacIO-Lang Repo</span>
          </a>
        </div>
        <h1 style={{ fontSize: layout.headingFontSize }}>Breakout</h1>
      </div>
      <div className="game-state" style={{ top: layout.statusTop }}>
        <p className="game-phase" data-testid="game-status">{phaseLabel[phase]}</p>
        <p aria-live="polite" className="game-message">{message}</p>
      </div>
      <div className="game-keymap" aria-label="Keyboard controls"
        style={{ top: layout.portrait ? undefined : layout.keymapTop,
          width: layout.sidebarWidth,
          gridTemplateColumns: `${layout.keyWidth}px ${layout.keyWidth}px`,
          rowGap: layout.portrait ? layout.gap : 20 * layout.scale,
          columnGap: layout.keyColumnGap }}>
        <div><button type="button" style={{ width: layout.keyWidth,
          height: layout.keyHeight }}
          onPointerDown={(event) => directionButtonDown(event, -1)}
          onClick={(event) => {
            if (event.detail === 0) queueDirectionTap(-1);
            event.currentTarget.blur();
          }}
          aria-label="Move left"><span aria-hidden="true">←</span></button><span>Move left <small>or left click</small></span></div>
        <div><button type="button" style={{ width: layout.keyWidth,
          height: layout.keyHeight }}
          onPointerDown={(event) => directionButtonDown(event, 1)}
          onClick={(event) => {
            if (event.detail === 0) queueDirectionTap(1);
            event.currentTarget.blur();
          }}
          aria-label="Move right"><span aria-hidden="true">→</span></button><span>Move right <small>or right click</small></span></div>
        <div><button type="button" style={{ width: layout.keyWidth,
          height: layout.keyHeight }}
          onClick={(event) => { toggle(); event.currentTarget.blur(); }}
          aria-label="Start or pause"><span className="game-desktop-key">Space</span>
          <svg className="game-portrait-icon" viewBox="0 0 24 24" aria-hidden="true">
            {phase === 'playing'
              ? <path d="M6 4h4v16H6zm8 0h4v16h-4z" fill="currentColor" />
              : <path d="M6 3v18l15-9z" fill="currentColor" />}
          </svg></button><span>Start / pause</span></div>
        <div><button type="button" style={{ width: layout.keyWidth,
          height: layout.keyHeight }}
          onClick={(event) => { reset(); event.currentTarget.blur(); }}
          aria-label="Reset game"><span className="game-desktop-key">Enter</span>
          <svg className="game-portrait-icon" viewBox="0 0 24 24" aria-hidden="true">
            <path d="M20 6v5h-5M20 11a8 8 0 1 0 0 4" fill="none"
              stroke="currentColor" strokeWidth="2" strokeLinecap="round"
              strokeLinejoin="round" />
          </svg></button><span>Reset</span></div>
      </div>
      <div className="game-test-state" aria-hidden="true">
        <span data-testid="game-score">{frame?.score ?? 0}</span>
        <span data-testid="game-remaining">{frame?.remaining ?? '—'}</span>
        <span data-testid="game-frame-id">{frame?.id ?? '—'}</span>
        <span data-testid="game-paddle-x">{frame?.paddleX ?? '—'}</span>
      </div>
    </div>
    <div className="game-stage" style={{ width: layout.boardWidth,
      height: layout.boardHeight }}>
      <canvas ref={canvasRef} className="game-canvas" width={640} height={480}
        style={{ width: layout.boardWidth, height: layout.boardHeight }}
        onPointerDown={canvasMouseDown}
        onContextMenu={(event) => event.preventDefault()}
        aria-label="Breakout board" role="img" />
    </div>
  </section>;
}
