export const start: (image: Uint8Array) => void;
export const send: (text: string) => boolean;
export const read: () => Uint8Array;
export const running: () => boolean;
export const stop: () => void;
export const hasUml: () => boolean;
export const bootUml: (challenge: number) => Promise<string>;
export const decompressStarter: (sourceFd: number, outputFd: number, offset?: number, length?: number) => number;
export const hasAndroidLinux: () => boolean;
export const hasNativeLinux: () => boolean;
export const terminalStart: (filesDir: string, memoryMiB?: number, rootMiB?: number, image?: string, spaceTest?: boolean, cpus?: number) => void;
export const terminalCanGrowRoot: () => boolean;
export const terminalCanBootStarter: () => boolean;
export interface TerminalRun {
  text: string;
  foreground: number;
  background: number;
  bold: boolean;
}
export interface TerminalCell extends TerminalRun {
  row: number;
  column: number;
  width: number;
}
export interface TerminalFrame {
  history: TerminalRun[];
  cells: TerminalCell[];
  rows: number;
  cols: number;
  cursorRow: number;
  cursorColumn: number;
  cursorVisible: boolean;
  pendingWrap: boolean;
  alternate: boolean;
  mouse: boolean;
  reply: string;
}
export interface TerminalViewport {
  update(text: string, rows: number, cols: number): TerminalFrame;
  key(name: string, modifiers: number): string;
  mouse(row: number, col: number, button: number, modifiers: number): Uint8Array;
}
export const terminalCreateViewport: () => TerminalViewport;
export const terminalCreateScreen: () => (text: string) => string;
export const terminalCreateStyledScreen: (reply?: (text: string) => void) => (text: string) => TerminalRun[];
export const terminalRead: () => Uint8Array;
export const terminalSend: (line: string) => boolean;
export const terminalRunning: () => boolean;
export const terminalEndReason: () => string;
export const terminalMemoryPressure: (critical: boolean) => void;
export const terminalSessionVisible: (visible: boolean) => void;
export const terminalTakeRestartNotice: () => boolean;
export const terminalSleepState: () => number;
export const terminalSetBackground: (hidden: boolean) => boolean;
export const terminalSpacePaused: () => boolean;
export const terminalResumeForSpace: () => boolean;
export const terminalSleeping: () => boolean;
export const terminalWake: () => void;
export const terminalStop: () => void;
export const terminalCanDisplay: () => boolean;
export interface GraphicsHolder {
  pid: number; contextId: number; bytes: number; name: string;
}
export type VirglHolder = GraphicsHolder;
export interface SessionStatistics {
  monotonicUs: number; cpuUs: number; scanoutUpdates: number;
  legacyBytes: number; legacyBudget: number; virglBytes: number; virglBudget: number;
  venusHeldBytes: number; venusHolders: GraphicsHolder[];
  virglHeldBytes: number; virglHolders: GraphicsHolder[];
  blobBytes: number; blobBudget: number; resourceRefusals: number;
}
export const terminalStatistics: () => SessionStatistics;
export const terminalDesktopSurface: (surfaceId: string, attach: boolean) => number;
export const terminalFrameSurface: (surfaceId: string, enable: boolean) => boolean;
export const terminalRequestDesktop: () => boolean;
export const terminalDisplayDimensions: () => number;
export const terminalSetDisplayMode: (width: number, height: number) => boolean;
export const terminalReadFrame: (revision: number, pixels: ArrayBuffer) => number;
export const terminalSendKey: (usage: number, pressed: boolean) => boolean;
export const terminalCanMouse: () => boolean;
export const terminalCanMicrophone: () => boolean;
export const terminalSetMicrophone: (enabled: boolean) => boolean;
export const terminalContextClick: (x: number, y: number) => boolean;
export const terminalSendMouse: (dx: number, dy: number, buttons: number, wheel: number, horizontal: number) => boolean;
export const terminalSendTouch: (slot: number, x: number, y: number, action: number) => void;
export const terminalMaxCpus: () => number;
export const terminalMaxRam: () => number;
export interface RamBacking { capacityBytes: number; allocatedBytes: number; }
export const terminalRamBacking: () => RamBacking;
export const terminalGnssPower: () => number;
export const terminalClearLocation: () => void;
export const terminalReportLocation: (latitude: number, longitude: number, accuracy: number, utcMillis: number, approximate: boolean) => void;

export const terminalSetCaptureAllowed: (enabled: boolean) => boolean;
export const terminalSetSshForward: (enabled: boolean) => boolean;
export const terminalSshAddresses: () => string;

export interface RomImportStatus {
  running: boolean;
  done: boolean;
  ok: boolean;
  cancelled: boolean;
  percent: number;
  stage: string;
  message: string;
}
export const importRomStart: (sourceFd: number, outputFd: number) => void;
export const importRomStatus: () => RomImportStatus;
export const importRomCancel: () => void;
