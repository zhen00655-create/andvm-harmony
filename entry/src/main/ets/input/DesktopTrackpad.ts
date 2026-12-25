// SPDX-License-Identifier: GPL-2.0-only
type SendMouse = (dx: number, dy: number, buttons: number, wheel: number) => void;

class Contact {
  constructor(public id: number, public x: number, public y: number,
    public originX: number, public originY: number) {}
}

// Finger coordinates are in viewport vp. Linux owns cursor acceleration and position.
export class DesktopTrackpad {
  private fingers: Contact[] = [];
  private multi = false;
  private moved = false;
  private dragging = false;
  private started = 0;
  private lastTap = -1000;
  private tapX = 0;
  private tapY = 0;
  private fractionX = 0;
  private fractionY = 0;
  private scroll = 0;

  constructor(private send: SendMouse) {}

  down(id: number, x: number, y: number, now: number): void {
    if (this.fingers.some(p => p.id === id)) return;
    if (!this.fingers.length) {
      this.started = now;
      this.moved = false;
      this.multi = false;
      this.scroll = this.fractionX = this.fractionY = 0;
      this.dragging = now - this.lastTap <= 300 && Math.hypot(x - this.tapX, y - this.tapY) <= 18;
      this.lastTap = -1000;
      if (this.dragging) this.send(0, 0, 1, 0);
    } else {
      this.multi = true;
      if (this.dragging) this.send(0, 0, 0, 0);
      this.dragging = false;
    }
    this.fingers.push(new Contact(id, x, y, x, y));
  }

  move(id: number, x: number, y: number, scale: number): void {
    const p = this.fingers.find(point => point.id === id);
    if (!p) return;
    if (Math.hypot(x - p.originX, y - p.originY) > 4) this.moved = true;
    if (!this.moved) return;
    const dx = x - p.x;
    const dy = y - p.y;
    p.x = x;
    p.y = y;
    if (this.multi) {
      if (this.fingers.length !== 2) return;
      this.scroll += dy / 2;
      const steps = Math.trunc(this.scroll / 20);
      if (steps) {
        this.scroll -= steps * 20;
        this.send(0, 0, 0, steps * 120);
      }
      return;
    }
    this.fractionX += dx * scale;
    this.fractionY += dy * scale;
    const rx = Math.trunc(this.fractionX);
    const ry = Math.trunc(this.fractionY);
    this.fractionX -= rx;
    this.fractionY -= ry;
    if (rx || ry) this.send(rx, ry, this.dragging ? 1 : 0, 0);
  }

  up(id: number, x: number, y: number, scale: number, now: number): void {
    const i = this.fingers.findIndex(point => point.id === id);
    if (i < 0) return;
    this.move(id, x, y, scale);
    this.fingers.splice(i, 1);
    if (this.fingers.length) return;
    if (this.dragging) {
      this.send(0, 0, 0, 0);
      this.dragging = false;
    } else if (!this.moved) {
      const right = this.multi || now - this.started >= 550;
      this.send(0, 0, right ? 2 : 1, 0);
      this.send(0, 0, 0, 0);
      if (!right) {
        this.lastTap = now;
        this.tapX = x;
        this.tapY = y;
      }
    }
  }

  cancel(): void {
    if (this.dragging) this.send(0, 0, 0, 0);
    this.dragging = false;
    this.fingers = [];
    this.lastTap = -1000;
  }
}
