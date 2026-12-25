// SPDX-License-Identifier: GPL-2.0-only
import { inputMethod } from '@kit.IMEKit';
import guest from 'libharmosail.so';
import { textChords } from './DesktopKeyboard';

export class DesktopIme {
  private controller = inputMethod.getController();
  private wanted = false;
  private attached = false;
  private lifecycle: Promise<void> = Promise.resolve();
  private input: Promise<void> = Promise.resolve();
  private generation = 0;

  private changed: (visible: boolean) => void;
  private failure: () => void;
  constructor(changed: (visible: boolean) => void, failure: () => void) {
    this.changed = changed;
    this.failure = failure;
  }

  private stroke(keys: number[]): boolean {
    const down: number[] = [];
    let ok = true;
    for (const key of keys) {
      if (!guest.terminalSendKey(key, true)) { ok = false; break; }
      down.push(key);
    }
    for (const key of down.reverse()) {
      if (!guest.terminalSendKey(key, false)) ok = false;
    }
    return ok;
  }

  private enqueue(chords: number[][]): void {
    const epoch = this.generation;
    this.input = this.input.then(async () => {
      for (const chord of chords) {
        if (epoch !== this.generation || !this.wanted) return;
        if (!this.stroke(chord)) { this.failure(); return; }
        await new Promise<void>((done: () => void) => setTimeout(done, 10));
      }
    }).catch(() => { if (epoch === this.generation) this.failure(); });
  }

  public key(chord: number[]): void { this.enqueue([chord]); }
  private insert = (value: string): void => {
    const chords: number[][] = [];
    for (const c of value.replace(/\r\n/g, '\n')) {
      for (const chord of textChords(c)) chords.push(chord);
    }
    this.enqueue(chords);
  };
  private erase(count: number, key: number): void {
    const chords: number[][] = [];
    for (let i = 0; i < count; i++) chords.push([key]);
    this.enqueue(chords);
  }
  private left = (n: number): void => this.erase(n, 42);
  private right = (n: number): void => this.erase(n, 76);
  private enter = (): void => this.key([40]);
  private move = (d: inputMethod.Direction): void => {
    const usage = [0,82,81,80,79][d];
    if (usage) this.key([usage]);
  };
  private status = (s: inputMethod.KeyboardStatus): void => {
    if (s === inputMethod.KeyboardStatus.HIDE && this.attached) this.setVisible(false);
  };

  public setVisible(show: boolean): void {
    if (this.wanted === show) return;
    this.wanted = show;
    this.generation++;
    this.changed(show);
    this.lifecycle = this.lifecycle.then(async () => {
      if (this.attached === this.wanted) return;
      if (!this.wanted) {
        this.attached = false;
        this.unlisten();
        await this.controller.detach();
        return;
      }
      await this.controller.attach(true, { inputAttribute: {
        textInputType: inputMethod.TextInputType.MULTILINE, enterKeyType: inputMethod.EnterKeyType.UNSPECIFIED
      } });
      this.attached = true;
      this.controller.on('insertText', this.insert);
      this.controller.on('deleteLeft', this.left);
      this.controller.on('deleteRight', this.right);
      this.controller.on('sendFunctionKey', this.enter);
      this.controller.on('moveCursor', this.move);
      this.controller.on('sendKeyboardStatus', this.status);
    }).catch(async () => {
      if (this.attached) {
        try { this.unlisten(); } catch (_) {}
        try { await this.controller.detach(); } catch (_) {}
      }
      this.attached = false;
      this.wanted = false;
      this.changed(false);
      this.failure();
    });
  }

  private unlisten(): void {
    this.controller.off('insertText', this.insert);
    this.controller.off('deleteLeft', this.left);
    this.controller.off('deleteRight', this.right);
    this.controller.off('sendFunctionKey', this.enter);
    this.controller.off('moveCursor', this.move);
    this.controller.off('sendKeyboardStatus', this.status);
  }
}
