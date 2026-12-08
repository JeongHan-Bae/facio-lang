type Direction = -1 | 0 | 1;

export class DirectionInputLatch {
  private held = { keyLeft: false, keyRight: false,
    mouseLeft: false, mouseRight: false, buttonLeft: false, buttonRight: false };
  private pendingTap: Direction = 0;

  private direction(): Direction {
    return (Number(this.held.keyRight || this.held.mouseRight || this.held.buttonRight) -
      Number(this.held.keyLeft || this.held.mouseLeft || this.held.buttonLeft)) as Direction;
  }

  keyDown(direction: -1 | 1): void {
    if (direction === -1) this.held.keyLeft = true;
    else this.held.keyRight = true;
    this.pendingTap = this.direction();
  }

  keyUp(direction: -1 | 1): void {
    if (direction === -1) this.held.keyLeft = false;
    else this.held.keyRight = false;
  }

  mouseDown(direction: -1 | 1, ready: boolean): void {
    if (ready) {
      this.pendingTap = direction;
      return;
    }
    if (direction === -1) this.held.mouseLeft = true;
    else this.held.mouseRight = true;
    this.pendingTap = this.direction();
  }

  buttonDown(direction: -1 | 1, ready: boolean): void {
    if (ready) {
      this.pendingTap = direction;
      return;
    }
    if (direction === -1) this.held.buttonLeft = true;
    else this.held.buttonRight = true;
    this.pendingTap = this.direction();
  }

  pointerUp(button: 0 | 2): void {
    if (button === 0) {
      this.held.mouseLeft = false;
      this.held.buttonLeft = false;
      this.held.buttonRight = false;
    } else this.held.mouseRight = false;
  }

  tap(direction: -1 | 1): void { this.pendingTap = direction; }

  consume(): Direction {
    const direction = this.direction() || this.pendingTap;
    this.pendingTap = 0;
    return direction;
  }

  reset(): void {
    this.held = { keyLeft: false, keyRight: false,
      mouseLeft: false, mouseRight: false, buttonLeft: false, buttonRight: false };
    this.pendingTap = 0;
  }
}
