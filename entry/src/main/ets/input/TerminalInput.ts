// SPDX-License-Identifier: GPL-2.0-only
import type { TerminalCell, TerminalRun, TerminalViewport } from 'libharmosail.so';

export const modifierShift = 1;
export const modifierAlt = 2;
export const modifierCtrl = 4;
const plainKeys = "1234567890-=[]\\;'" + String.fromCharCode(96) + ",./";
const shiftKeys = '!@#$%^&*()_+{}|:"~<>?';

export function modifierBit(name: string): number {
  if (name === 'Ctrl') return modifierCtrl;
  if (name === 'Alt') return modifierAlt;
  return name === 'Shift' ? modifierShift : 0;
}

export function shiftedKey(text: string): string {
  if (text.length !== 1) return text;
  const index = plainKeys.indexOf(text);
  return index < 0 ? text.toUpperCase() : shiftKeys[index];
}

function chord(text: string, mask: number): string {
  let value = mask & modifierShift ? shiftedKey(text) : text;
  if (mask & modifierCtrl) {
    const code = value.toUpperCase().charCodeAt(0);
    if (code >= 64 && code <= 95) value = String.fromCharCode(code & 31);
    else if (value === ' ' || value === '2') value = '\0';
    else if (value === '?') value = '\x7f';
    else if (value >= '3' && value <= '7') value = String.fromCharCode(code - 24);
    else if (value === '8') value = '\x7f';
    else if (value === '/') value = '\x1f';
    else value = '\x1b[' + value.charCodeAt(0).toString() + ';' + (mask + 1).toString() + 'u';
  }
  return (mask & modifierAlt ? '\x1b' : '') + value;
}

export function useFullKeyboard(layout: string, availableWidth: number): boolean {
  return layout === 'full' || (layout === 'auto' && availableWidth >= 600);
}

export function keyboardRows(symbols: boolean, full: boolean, shortcuts: string[] = []): string[][] {
  if (full) {
    return [
      ['Esc', 'F1', 'F2', 'F3', 'F4', 'F5', 'F6', 'F7', 'F8', 'F9', 'F10', 'F11', 'F12', 'Del'],
      [String.fromCharCode(96)].concat('1234567890-='.split(''), ['Backspace']),
      ['Tab'].concat('qwertyuiop[]\\'.split('')),
      ['Ctrl'].concat("asdfghjkl;'".split(''), ['Enter']),
      ['Shift'].concat('zxcvbnm,./'.split(''), ['PgUp', 'Up', 'PgDn']),
      ['Alt', 'Ins', 'Space', 'Home', 'End', 'Left', 'Down', 'Right']
    ];
  }
  const bottom = ['/', '-', '_', 'Space', symbols ? ',' : '.', ':'];
  if (!shortcuts.includes('Enter')) bottom.push('Enter');
  const lower = symbols ? ['ABC', '+', '=', String.fromCharCode(96), "'", '?', ';', '"', 'Backspace'] :
    ['#+=', 'z', 'x', 'c', 'v', 'b', 'n', 'm', 'Backspace'];
  if (!shortcuts.includes('Shift')) lower.splice(1, 0, 'Shift');
  return [
    '1234567890'.split(''),
    symbols ? '!@#$%^&*()'.split('') : 'qwertyuiop'.split(''),
    symbols ? '~|[]{}<>\\'.split('') : 'asdfghjkl'.split(''),
    lower, bottom
  ];
}

// Each full row spans 15 standard keys, in quarter-key units.
export function keyWeight(name: string, full: boolean): number {
  if (!full) return name === 'Space' ? 3 : 1;
  switch (name) {
    case 'Space': return 24;
    case 'Enter': return 9;
    case 'Ctrl': return 7;
    case 'Shift': case 'Backspace': return 8;
    case 'Esc': case 'Del': case 'Tab': case '\\':
    case 'Alt': case 'Ins': case 'Home': case 'End': return 6;
    default: return 4;
  }
}

function previousPoint(text: string, position: number): number {
  const end = text.charCodeAt(position - 1);
  const start = text.charCodeAt(position - 2);
  return Math.max(0, position - (end >= 0xdc00 && end <= 0xdfff && start >= 0xd800 && start <= 0xdbff ? 2 : 1));
}

export function nextPoint(text: string, position: number): number {
  return Math.min(text.length, position + ((text.codePointAt(position) ?? 0) > 0xffff ? 2 : 1));
}

export class TerminalInput {
  draft: string = '';
  start: number = 0;
  end: number = 0;
  pc: boolean = false;
  reading: boolean = false;
  paging: boolean = false;
  live: boolean = false;
  symbols: boolean = false;
  locked: number = 0;
  private once: number = 0;
  private lastBit: number = 0;
  private lastTime: number = 0;
  private alternate: boolean = false;
  private normalMode: boolean = false;
  private viewport: TerminalViewport;
  private send: (text: string) => boolean;

  constructor(viewport: TerminalViewport, send: (text: string) => boolean) {
    this.viewport = viewport;
    this.send = send;
  }

  screenMode(alternate: boolean): void {
    if (alternate === this.alternate) return;
    if (alternate) this.normalMode = this.live;
    this.alternate = alternate;
    this.live = alternate || this.normalMode;
    this.paging = false;
    this.locked = 0;
    this.consume();
  }

  mask(): number {
    return this.locked | this.once;
  }

  applyShortcuts(keys: string[], full: boolean = false): void {
    if (!keys.includes('Switch')) this.pc = false;
    let mask = this.pc ? modifierShift : 0;
    if (this.pc && full) mask |= modifierCtrl | modifierAlt;
    for (const key of keys) mask |= modifierBit(key);
    this.locked &= mask;
    this.once &= mask;
    this.lastBit &= mask;
  }

  setReading(reading: boolean): void {
    this.reading = reading;
    this.paging = false;
  }

  tapToType(atEnd: boolean, onInput: boolean, selecting: boolean): boolean {
    if (selecting || this.paging || (!atEnd && !onInput) || (this.pc && !this.reading)) return false;
    // A text tap asks for the phone IME. The explicit keyboard button still
    // restores the last keyboard, including the PC layout.
    this.pc = false;
    this.setReading(false);
    return true;
  }

  browse(name: string): boolean {
    if (!this.reading || !this.paging) return false;
    if (name !== 'PgUp' && name !== 'PgDn' && name !== 'Latest') return false;
    const sequence = name === 'Latest' ? this.viewport.key('End', modifierCtrl) : this.viewport.key(name, 0);
    return sequence.length > 0 && this.send(sequence);
  }

  toggle(name: string, now: number): void {
    const bit = modifierBit(name);
    if (this.reading || !bit) return;
    if (this.locked & bit) {
      this.locked &= ~bit;
      this.lastBit = 0;
    } else if (bit === this.lastBit && now >= this.lastTime && now - this.lastTime < 420 && (this.once & bit)) {
      this.locked |= bit;
      this.once &= ~bit;
      this.lastBit = 0;
    } else {
      this.once ^= bit;
      this.lastBit = bit;
      this.lastTime = now;
    }
  }

  consume(): void {
    this.once = 0;
    this.lastBit = 0;
  }

  select(start: number, end: number): void {
    this.start = Math.max(0, Math.min(this.draft.length, Math.min(start, end)));
    this.end = Math.max(this.start, Math.min(this.draft.length, Math.max(start, end)));
  }

  setDraft(text: string, position: number): void {
    this.draft = text;
    this.select(position, position);
  }

  private replace(text: string): void {
    this.setDraft(this.draft.slice(0, this.start) + text + this.draft.slice(this.end), this.start + text.length);
  }

  private transmit(sequence: string, clear: boolean = false): boolean {
    if (!sequence || !this.send(sequence)) return false;
    if (clear) this.setDraft('', 0);
    this.consume();
    return true;
  }

  paste(text: string): boolean {
    if (this.reading || !text) return false;
    const value = text.replace(/\r\n?/g, '\n');
    if (/[\x00-\x08\x0b-\x1f\x7f]/.test(value)) return false;
    if (!this.live) {
      this.replace(value);
      this.consume();
      return true;
    }
    const begin = this.viewport.key('PasteStart', 0);
    const end = this.viewport.key('PasteEnd', 0);
    if (!begin && /[\n\t]/.test(value)) return false;
    return this.transmit(begin + value + end);
  }

  insert(text: string): boolean {
    if (this.reading || text.length === 0) return false;
    if (text === '\r' || text === '\n' || text === '\r\n') return this.press('Enter');
    const printable = text.length === 1 && text.charCodeAt(0) >= 32 && text.charCodeAt(0) <= 126;
    if (/[\x00-\x1f\x7f]/.test(text)) return this.paste(text);
    const mask = printable ? this.mask() : 0;
    const value = printable ? chord(text, mask) : text;
    if (this.live || (mask & (modifierCtrl | modifierAlt)))
      return this.transmit(value, !this.live && value === '\x03');
    this.replace(value);
    this.consume();
    return true;
  }

  private edit(name: string): boolean {
    switch (name) {
      case 'Left':
        if (this.start === this.end) this.start = previousPoint(this.draft, this.start);
        this.end = this.start;
        break;
      case 'Right':
        if (this.start === this.end) this.end = nextPoint(this.draft, this.end);
        this.start = this.end;
        break;
      case 'Home': this.select(0, 0); break;
      case 'End': this.select(this.draft.length, this.draft.length); break;
      case 'Backspace':
      case 'Del':
        if (this.start === this.end) {
          if (name === 'Backspace') this.start = previousPoint(this.draft, this.start);
          else this.end = nextPoint(this.draft, this.end);
        }
        this.replace('');
        break;
      default: return false;
    }
    return true;
  }

  press(name: string): boolean {
    if (this.reading) return false;
    if (/^Ctrl\+[A-Z]$/.test(name)) {
      return this.transmit(chord(name.slice(-1), modifierCtrl), !this.live && name === 'Ctrl+C');
    }
    if (name === 'Esc') return this.transmit('\x1b');
    if (name.length === 1 || name === 'Space') return this.insert(name === 'Space' ? ' ' : name);
    const mask = this.mask();
    if (!this.live && !mask) {
      if (this.draft && this.edit(name)) return true;
      if (name === 'Enter' || name === 'Tab') {
        return this.transmit(this.draft + (name === 'Enter' ? '\n' : '\t'), true);
      }
    }
    return this.transmit(this.viewport.key(name, mask));
  }
}

export interface TerminalGrid {
  rows: number;
  cols: number;
}

export function useSideKeyboard(width: number, height: number): boolean {
  return width >= 620 && height > 0 && height < 510 && width > height * 1.35;
}

export function sideKeyHeight(height: number): number {
  return Math.min(52, Math.max(16, Math.floor((height - 32) / 8)));
}

export function terminalGrid(width: number, height: number, cell: number, line: number): TerminalGrid {
  return { cols: Math.max(2, Math.min(500, Math.floor(width / Math.max(1, cell)))),
    rows: Math.max(2, Math.min(200, Math.floor(height / Math.max(1, line)))) };
}

export function terminalText(cells: TerminalCell[], last: number, history: TerminalRun[] = []): string {
  let row = 0;
  let text = history.map((run: TerminalRun) => run.text).join('');
  for (const cell of cells) {
    if (cell.row > row) text += '\n'.repeat(cell.row - row);
    text += cell.text;
    row = cell.row;
  }
  return text + '\n'.repeat(Math.max(0, last - row));
}

export class TerminalGesture {
  private active: boolean = false;
  private began: number = 0;
  private dragged: boolean = false;
  private horizontalDrag: boolean = false;
  private startX: number = 0;
  private startY: number = 0;
  private anchor: number = 0;

  start(horizontal: number, vertical: number, now: number = Date.now()): void {
    this.active = true;
    this.began = now;
    this.dragged = false;
    this.horizontalDrag = false;
    this.startX = horizontal;
    this.startY = this.anchor = vertical;
  }

  move(horizontal: number, vertical: number, step: number): number {
    if (!this.active) return 0;
    const x = Math.abs(horizontal - this.startX);
    const y = Math.abs(vertical - this.startY);
    if (!this.dragged && (x > 7 || y > 7)) {
      this.dragged = true;
      this.horizontalDrag = x > y * 1.4;
    }
    if (this.horizontalDrag) return 0;
    const distance = this.anchor - vertical;
    const ticks = Math.trunc(distance / Math.max(1, step));
    if (ticks) this.anchor += ticks * -step;
    return Math.max(-6, Math.min(6, ticks));
  }

  finish(horizontal: number, vertical: number, now: number = Date.now()): boolean {
    const tap = this.active && !this.dragged && now >= this.began && now - this.began < 350 &&
      Math.abs(horizontal - this.startX) <= 7 &&
      Math.abs(vertical - this.startY) <= 7;
    this.cancel();
    return tap;
  }

  cancel(): void {
    this.active = false;
  }
}
