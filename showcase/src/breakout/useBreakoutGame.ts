import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import type { PointerEvent as ReactPointerEvent } from 'react';

import { assetUrl, createWasmRuntime, loadProgram,
  readProgramResponse, submitInputs, wasmError } from '../runtime/wasm';
import { calculateLayout } from './layout';
import { drawFrame } from './canvas';
import { runUntilPublication } from './machine';
import type { GameFrame, Machine, Phase } from './model';

export function useBreakoutGame() {
  const canvasRef = useRef<HTMLCanvasElement>(null);
  const machineRef = useRef<Machine | null>(null);
  const pendingTickRef = useRef(false);
  const pendingPreviewRef = useRef(false);
  const directionRef = useRef(0);
  const queuedTapRef = useRef(0);
  const heldRef = useRef({ keyLeft: false, keyRight: false,
    mouseLeft: false, mouseRight: false, buttonLeft: false, buttonRight: false });
  const [phase, setPhase] = useState<Phase>('loading');
  const [frame, setFrame] = useState<GameFrame | null>(null);
  const [message, setMessage] = useState('VM is loading the Breakout image…');
  const [layout, setLayout] = useState(calculateLayout);
  const updateDirection = () => {
    const held = heldRef.current;
    directionRef.current = Number(held.keyRight || held.mouseRight || held.buttonRight) -
      Number(held.keyLeft || held.mouseLeft || held.buttonLeft);
  };

  useEffect(() => {
    const resize = () => setLayout(calculateLayout());
    window.addEventListener('resize', resize);
    window.visualViewport?.addEventListener('resize', resize);
    return () => {
      window.removeEventListener('resize', resize);
      window.visualViewport?.removeEventListener('resize', resize);
    };
  }, []);

  useEffect(() => {
    let mounted = true;
    const initialize = async () => {
      const vm = await createWasmRuntime();
      const response = await fetch(assetUrl('breakout.subleq.json'));
      if (!response.ok) throw new Error(`Breakout image request failed: HTTP ${response.status}`);
      const program = loadProgram(vm, await readProgramResponse(response));
      const machine = { vm, program };
      submitInputs(vm, program, { direction: [0] });
      const initial = runUntilPublication(machine, 100);
      if (!initial) throw new Error('Initial Breakout Frame exceeded its instruction limit');
      if (!mounted) return;
      machineRef.current = machine;
      setFrame(initial);
      setPhase('ready');
      setMessage('VM loaded. Ready to play.');
    };
    void initialize().catch((error: unknown) => {
      if (mounted) {
        setPhase('error');
        setMessage(String(error));
      }
    });
    return () => { mounted = false; machineRef.current = null; };
  }, []);

  useEffect(() => {
    const keyDown = (event: KeyboardEvent) => {
      if (event.target instanceof HTMLInputElement ||
          event.target instanceof HTMLTextAreaElement ||
          (event.target instanceof HTMLElement && event.target.isContentEditable)) return;
      if (event.target instanceof Element && event.target.closest('a') &&
          (event.key === 'Enter' || event.key === ' ')) return;
      if (event.key === ' ' || event.key === 'Spacebar') {
        event.preventDefault();
        if (!event.repeat) toggle();
        return;
      }
      if (event.key === 'Enter') {
        event.preventDefault();
        if (!event.repeat) reset();
        return;
      }
      if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
        event.preventDefault();
        if (event.key === 'ArrowLeft') heldRef.current.keyLeft = true;
        else heldRef.current.keyRight = true;
        updateDirection();
        queuedTapRef.current = directionRef.current;
      }
    };
    const keyUp = (event: KeyboardEvent) => {
      if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
        event.preventDefault();
        if (event.key === 'ArrowLeft') heldRef.current.keyLeft = false;
        else heldRef.current.keyRight = false;
        updateDirection();
      }
    };
    const pointerUp = (event: PointerEvent) => {
      if (event.pointerType !== 'mouse') return;
      if (event.button === 0) {
        heldRef.current.mouseLeft = false;
        heldRef.current.buttonLeft = false;
        heldRef.current.buttonRight = false;
      }
      else if (event.button === 2) heldRef.current.mouseRight = false;
      updateDirection();
    };
    const clear = () => {
      heldRef.current = { keyLeft: false, keyRight: false,
        mouseLeft: false, mouseRight: false, buttonLeft: false, buttonRight: false };
      queuedTapRef.current = 0;
      updateDirection();
    };
    window.addEventListener('keydown', keyDown);
    window.addEventListener('keyup', keyUp);
    window.addEventListener('pointerup', pointerUp);
    window.addEventListener('blur', clear);
    return () => {
      window.removeEventListener('keydown', keyDown);
      window.removeEventListener('keyup', keyUp);
      window.removeEventListener('pointerup', pointerUp);
      window.removeEventListener('blur', clear);
    };
  }, []);

  useLayoutEffect(() => {
    const canvas = canvasRef.current;
    if (!frame || !canvas) return;
    const redraw = () => drawFrame(canvas, frame);
    redraw();
    window.addEventListener('resize', redraw);
    return () => window.removeEventListener('resize', redraw);
  }, [frame, layout.boardWidth, layout.boardHeight]);

  useEffect(() => {
    if (phase !== 'ready') return;
    const timer = window.setInterval(() => {
      const machine = machineRef.current;
      if (!machine) return;
      try {
        if (!pendingPreviewRef.current) {
          const direction = directionRef.current || queuedTapRef.current;
          if (direction === 0) return;
          submitInputs(machine.vm, machine.program, { direction: [2 * direction] });
          queuedTapRef.current = 0;
          pendingPreviewRef.current = true;
        }
        const published = runUntilPublication(machine, 16);
        if (!published) return;
        pendingPreviewRef.current = false;
        setFrame(published);
      } catch (error) {
        setPhase('error');
        setMessage(String(error));
      }
    }, 1000 / 60);
    return () => window.clearInterval(timer);
  }, [phase]);

  useEffect(() => {
    if (phase !== 'playing') return;
    const timer = window.setInterval(() => {
      const machine = machineRef.current;
      if (!machine) return;
      try {
        if (pendingPreviewRef.current) {
          const preview = runUntilPublication(machine, 16);
          if (!preview) return;
          pendingPreviewRef.current = false;
          setFrame(preview);
          return;
        }
        if (!pendingTickRef.current) {
          const direction = directionRef.current || queuedTapRef.current;
          submitInputs(machine.vm, machine.program, { direction: [direction] });
          queuedTapRef.current = 0;
          pendingTickRef.current = true;
        }
        const published = runUntilPublication(machine, 16);
        if (!published) return;
        pendingTickRef.current = false;
        setFrame(published);
        if (published.status === 0) return;
        const halted = machine.vm._vm_run(Math.min(50_000, machine.vm._vm_max_instruction_budget()));
        if (halted !== 8) {
          setPhase('error');
          setMessage(`Final Frame did not reach HALT: ${halted}`);
          return;
        }
        setPhase(published.status === 1 ? 'won' : 'lost');
        setMessage(published.status === 1 ? 'You cleared every brick.' : 'The ball left the board.');
      } catch (error) {
        setPhase('error');
        setMessage(String(error));
      }
    }, 1000 / 60);
    return () => window.clearInterval(timer);
  }, [phase]);

  const toggle = () => setPhase((current) => {
    if (current === 'playing') return 'paused';
    if (current === 'ready' || current === 'paused') return 'playing';
    return current;
  });
  const reset = () => {
    const machine = machineRef.current;
    if (!machine) return;
    try {
      if (machine.vm._vm_reset() !== 0) {
        setPhase('error');
        setMessage(wasmError(machine.vm));
        return;
      }
      pendingTickRef.current = false;
      pendingPreviewRef.current = false;
      queuedTapRef.current = 0;
      heldRef.current = { keyLeft: false, keyRight: false,
        mouseLeft: false, mouseRight: false, buttonLeft: false, buttonRight: false };
      directionRef.current = 0;
      submitInputs(machine.vm, machine.program, { direction: [0] });
      const initial = runUntilPublication(machine, 100);
      if (!initial) {
        setPhase('error');
        setMessage('Reset Breakout Frame exceeded its instruction limit');
        return;
      }
      setFrame(initial);
      setPhase('ready');
      setMessage('VM loaded. Ready to play.');
    } catch (error) {
      setPhase('error');
      setMessage(String(error));
    }
  };

  const phaseLabel: Record<Phase, string> = {
    loading: 'Loading', ready: 'Ready', playing: 'Playing', paused: 'Paused',
    won: 'WIN', lost: 'LOSE', error: 'Error',
  };
  const mouseDown = (event: ReactPointerEvent<HTMLElement>) => {
    if (event.pointerType !== 'mouse' || (event.button !== 0 && event.button !== 2)) return;
    if (event.target instanceof Element && event.target.closest('button, a')) return;
    event.preventDefault();
    if (event.button === 0) heldRef.current.mouseLeft = true;
    else heldRef.current.mouseRight = true;
    updateDirection();
    queuedTapRef.current = directionRef.current;
  };
  const directionButtonDown = (event: ReactPointerEvent<HTMLButtonElement>,
                               direction: -1 | 1) => {
    if (event.pointerType !== 'mouse' || event.button !== 0) return;
    event.stopPropagation();
    if (direction === -1) heldRef.current.buttonLeft = true;
    else heldRef.current.buttonRight = true;
    updateDirection();
    queuedTapRef.current = directionRef.current;
  };
  const queueDirectionTap = (direction: -1 | 1) => { queuedTapRef.current = direction; };
  return { canvasRef, layout, phase, frame, message, phaseLabel, mouseDown,
    directionButtonDown, queueDirectionTap, toggle, reset };
}
