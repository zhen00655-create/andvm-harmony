// SPDX-License-Identifier: GPL-2.0-only
import guest, { TerminalFrame, TerminalViewport } from 'libharmosail.so';
import { util } from '@kit.ArkTS';
import { terminalAgent } from './TerminalAgent';
import { TerminalInput, TerminalGrid, terminalText } from './TerminalInput';

export class TerminalSession {
  id: string;
  name: string;
  viewport: TerminalViewport = guest.terminalCreateViewport();
  frame: TerminalFrame;
  input: TerminalInput;
  revision: number = 0;
  requested: TerminalGrid;
  exited: boolean = false;
  unread: boolean = false;
  following: boolean = true;
  offset: number = 0;
  decoder: util.TextDecoder = util.TextDecoder.create('UTF-8');
  private send: (text: string) => boolean;

  constructor(id: string, send: (text: string) => boolean, rows: number = 30, cols: number = 44) {
    this.id = id;
    this.name = '终端 ' + id;
    this.send = send;
    this.input = new TerminalInput(this.viewport, send);
    this.requested = { rows, cols };
    this.frame = this.viewport.update('', rows, cols);
  }

  render(text: string, rows: number = this.frame.rows, cols: number = this.frame.cols): void {
    this.frame = this.viewport.update(text, rows, cols);
    if (this.frame.reply) this.send(this.frame.reply);
    this.input.screenMode(this.frame.alternate);
    this.revision++;
  }

  transcript(): string {
    return terminalText(this.frame.cells, this.frame.cursorRow, this.frame.history);
  }
}

export interface SshState { enabled: boolean; busy: boolean; message: string; fingerprint: string; }

export interface DesktopState { phase: string; app: string; }

export interface LinuxInfo {
  distribution: string; kernel: string; architecture: string;
  totalBytes: number; usedBytes: number; freeBytes: number;
  memoryBytes: number; memoryUsedBytes: number; cpus: number;
}

interface BrokerEvent {
  rows?: number;
  cols?: number;
  fingerprint?: string;
  enabled?: boolean;
  info?: LinuxInfo;
  phase?: string;
  app?: string;
  kind: string;
  id: string;
  data?: string;
  busy?: boolean;
  message?: string;
  code?: number;
  seq?: number;
}
interface BrokerCommand {
  rows?: number;
  cols?: number;
  enabled?: boolean;
  key?: string;
  app?: string;
  op: string;
  id: string;
  data?: string;
  seq?: number;
}

// This controller keeps inactive PTYs drained and their independent parsers alive.
// The serial link is private to this app; no network listener or guest credentials.
export class TerminalSessions {
  sessions: TerminalSession[] = [];
  activeId: string = '';
  started: boolean = false;
  ready: boolean = false;
  private wire: string = '';
  private bootstrapSent: boolean = false;
  onDesktop: (state: DesktopState) => void = () => {};

  onSsh: (state: SshState) => void = () => {};
  setSsh(enabled: boolean, key: string): void {
    if (this.ready) this.enqueue({ op: 'ssh', id: '0', enabled: enabled, key: key });
  }
  requestSsh(): void {
    if (this.ready) this.enqueue({ op: 'ssh_status', id: '0' });
  }
  onSystemInfo: (info: LinuxInfo) => void = () => {};
  requestSystemInfo(): void {
    if (this.ready) this.enqueue({ op: 'system_info', id: '0' });
  }

  launchApp(app: string): void {
    if (this.ready) this.enqueue({ op: 'desktop', id: '0', app: app });
  }
  private nextId: number = 1;
  private grid: TerminalGrid = { rows: 30, cols: 44 };
  private queue: string[] = [];
  private base64: util.Base64Helper = new util.Base64Helper();
  private sequence: number = 0;
  private wireDecoder: util.TextDecoder = util.TextDecoder.create('UTF-8');

  private changed: () => void;
  private error: (message: string) => void;
  private closeStatus: (id: string, busy: boolean) => void;

  constructor(changed: () => void, error: (message: string) => void,
    closeStatus: (id: string, busy: boolean) => void) {
    this.changed = changed;
    this.error = error;
    this.closeStatus = closeStatus;
  }

  start(): void {
    if (this.started) return;
    this.started = true;
    // The bootstrap runs as the existing console user, then creates real /dev/pts
    // terminals. Keep this below the native pipe's atomic input limit.
    const command = "exec python3 -u -c 'import sys,tty,zlib,base64;tty.setraw(0);print(\"\\x1eHSBOOT\",flush=True);exec(zlib.decompress(base64.b64decode(sys.stdin.buffer.readline())))'\n";
    if (command.length > 4096 || !guest.terminalSend(command)) {
      this.started = false;
      this.error('无法启动终端会话管理，请稍后重试');
    }
  }

  active(): TerminalSession | undefined {
    return this.sessions.find((session: TerminalSession) => session.id === this.activeId);
  }

  create(): void {
    if (!this.ready || this.sessions.length >= 8) return;
    const id = String(this.nextId++);
    this.enqueue({ op: 'open', id: id, rows: this.grid.rows, cols: this.grid.cols });
  }

  resize(session: TerminalSession, grid: TerminalGrid): void {
    if (session.exited || (session.requested.rows === grid.rows && session.requested.cols === grid.cols)) return;
    if (!session.id) {
      session.requested = grid;
      session.render('', grid.rows, grid.cols);
      return;
    }
    if (session !== this.active() || !this.ready) return;
    this.grid = session.requested = grid;
    this.enqueue({ op: 'resize', id: session.id, rows: grid.rows, cols: grid.cols });
  }

  select(id: string): void {
    const session = this.sessions.find((item: TerminalSession) => item.id === id);
    if (!session) return;
    this.activeId = id;
    session.unread = false;
    this.changed();
  }

  rename(id: string, name: string): void {
    const session = this.sessions.find((item: TerminalSession) => item.id === id);
    if (session && name.trim()) { session.name = name.trim().slice(0, 24); this.changed(); }
  }

  checkClose(id: string): void {
    const session = this.sessions.find((item: TerminalSession) => item.id === id);
    if (session?.exited) this.closeStatus(id, false);
    else this.enqueue({ op: 'check', id: id });
  }

  close(id: string): void {
    const session = this.sessions.find((item: TerminalSession) => item.id === id);
    if (session && !session.exited) this.enqueue({ op: 'close', id: id });
    this.sessions = this.sessions.filter((item: TerminalSession) => item.id !== id);
    if (this.activeId === id) this.activeId = this.sessions[0]?.id ?? '';
    this.changed();
  }

  send(text: string, id: string = this.activeId): boolean {
    return this.sendBytes(new util.TextEncoder().encodeInto(text), id);
  }

  sendBytes(bytes: Uint8Array, id: string): boolean {
    const session = this.sessions.find((item: TerminalSession) => item.id === id);
    if (!session || session.exited || bytes.length === 0 || bytes.length > 16384 ||
      this.queue.length + Math.ceil(bytes.length / 1500) > 32) return false;
    for (let offset = 0; offset < bytes.length; offset += 1500) {
      this.enqueue({ op: 'write', id: id, seq: ++this.sequence,
        data: this.base64.encodeToStringSync(bytes.slice(offset, offset + 1500)) });
    }
    return true;
  }

  private enqueue(command: BrokerCommand): void {
    this.queue.push(JSON.stringify(command) + '\n');
    this.flush();
  }

  flush(): void {
    while (this.queue.length && guest.terminalSend(this.queue[0])) this.queue.shift();
  }

  read(bytes: Uint8Array): void {
    this.wire += this.wireDecoder.decodeToString(bytes, { stream: true });
    if (!this.bootstrapSent && this.wire.indexOf('\x1eHSBOOT\n') >= 0) {
      this.bootstrapSent = true;
      const payload = terminalAgent + '\n';
      for (let offset = 0; offset < payload.length; offset += 1500) this.queue.push(payload.slice(offset, offset + 1500));
      this.flush();
    }
    const prefix = '\x1eHS1 ';
    for (;;) {
      const start = this.wire.indexOf(prefix);
      if (start < 0) {
        this.wire = this.wire.slice(-16);
        break;
      }
      const end = this.wire.indexOf('\n', start);
      if (end < 0) { this.wire = this.wire.slice(start); break; }
      const line = this.wire.slice(start + prefix.length, end);
      this.wire = this.wire.slice(end + 1);
      try { this.event(JSON.parse(line) as BrokerEvent); }
      catch (_) { this.error('终端会话数据解析失败'); }
    }
    this.flush();
  }

  private event(event: BrokerEvent): void {
    if (event.kind === 'ssh') {
      this.onSsh({ enabled: event.enabled === true, busy: event.busy === true, message: event.message ?? '', fingerprint: event.fingerprint ?? '' });
    } else if (event.kind === 'system_info' && event.info) {
      this.onSystemInfo(event.info);
    } else if (event.kind === 'desktop') {
      this.onDesktop({ phase: event.phase ?? 'failed', app: event.app ?? '' });
    } else if (event.kind === 'ready') {
      this.ready = true;
      this.create();
      this.changed();
    } else if (event.kind === 'opened') {
      const id = event.id;
      this.sessions.push(new TerminalSession(id, (text: string) => this.send(text, id), event.rows, event.cols));
      this.select(id);
    } else if (event.kind === 'resized') {
      const session = this.sessions.find((item: TerminalSession) => item.id === event.id);
      if (!session || !event.rows || !event.cols) return;
      session.render('', event.rows, event.cols);
      this.changed();
    } else if (event.kind === 'output') {
      const session = this.sessions.find((item: TerminalSession) => item.id === event.id);
      if (!session || !event.data) return;
      const text = session.decoder.decodeToString(this.base64.decodeSync(event.data), { stream: true });
      session.render(text);
      session.unread = session.id !== this.activeId;
      this.changed();
    } else if (event.kind === 'exited') {
      const session = this.sessions.find((item: TerminalSession) => item.id === event.id);
      if (session) { session.exited = true; this.changed(); }
    } else if (event.kind === 'status') {
      this.closeStatus(event.id, event.busy === true);
    } else if (event.kind === 'error') {
      this.error(event.message || '终端操作失败');
    }
  }
}
