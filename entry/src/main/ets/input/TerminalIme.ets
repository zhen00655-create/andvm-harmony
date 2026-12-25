// SPDX-License-Identifier: GPL-2.0-only
import { inputMethod } from '@kit.IMEKit';

export class TerminalIme {
  private static transitions: Promise<void> = Promise.resolve();
  private controller = inputMethod.getController();
  private attached: boolean = false;
  private generation: number = 0;
  wanted: boolean = false;
  onText: (text: string) => void = () => {};
  onKey: (name: string) => void = () => {};
  onHide: () => void = () => {};
  onFailure: () => void = () => {};

  private insert = (text: string): void => {
    if (this.wanted && text) this.onText(text);
  };
  private erase(count: number, name: string): void {
    if (!this.wanted) return;
    for (let index = 0; index < Math.min(32, count); index++) this.onKey(name);
  }
  private left = (count: number): void => this.erase(count, 'Backspace');
  private right = (count: number): void => this.erase(count, 'Del');
  private enter = (): void => {
    if (this.wanted) this.onKey('Enter');
  };
  private move = (direction: inputMethod.Direction): void => {
    const name = ['', 'Up', 'Down', 'Left', 'Right'][direction];
    if (this.wanted && name) this.onKey(name);
  };
  private status = (status: inputMethod.KeyboardStatus): void => {
    if (status === inputMethod.KeyboardStatus.HIDE && this.attached && this.wanted) {
      this.setVisible(false);
      this.onHide();
    }
  };

  // TextArea already owns the IME in line mode. Reopen it without replacing
  // the field's native editing connection or its composition.
  showForEditor(): void {
    if (this.attached || this.wanted) return;
    try { this.controller.showTextInput().catch(() => {}); } catch (_) {}
  }

  setVisible(show: boolean): void {
    if (this.wanted === show) return;
    this.wanted = show;
    const generation = ++this.generation;
    TerminalIme.transitions = TerminalIme.transitions.then(async () => {
      if (generation !== this.generation || show === this.attached) return;
      if (!show) {
        await this.close();
        return;
      }
      await this.controller.attach(true, { inputAttribute: {
        textInputType: inputMethod.TextInputType.MULTILINE,
        enterKeyType: inputMethod.EnterKeyType.UNSPECIFIED
      } });
      this.attached = true;
      if (generation !== this.generation) {
        await this.close();
        return;
      }
      this.controller.on('insertText', this.insert);
      this.controller.on('deleteLeft', this.left);
      this.controller.on('deleteRight', this.right);
      this.controller.on('moveCursor', this.move);
      this.controller.on('sendFunctionKey', this.enter);
      this.controller.on('sendKeyboardStatus', this.status);
    }).catch(async () => {
      try { await this.close(); } catch (_) {}
      if (generation === this.generation && this.wanted) {
        this.wanted = false;
        this.onFailure();
      }
    });
  }

  private async close(): Promise<void> {
    if (!this.attached) return;
    this.attached = false;
    try {
      this.controller.off('insertText', this.insert);
      this.controller.off('deleteLeft', this.left);
      this.controller.off('deleteRight', this.right);
      this.controller.off('moveCursor', this.move);
      this.controller.off('sendFunctionKey', this.enter);
      this.controller.off('sendKeyboardStatus', this.status);
    } finally {
      await this.controller.detach();
    }
  }
}
