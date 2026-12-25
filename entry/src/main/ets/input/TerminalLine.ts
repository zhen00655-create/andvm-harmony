// SPDX-License-Identifier: GPL-2.0-only
import type { TerminalRun } from 'libharmosail.so';

export interface TerminalLine {
  history: TerminalRun[];
  line: TerminalRun[];
  hasHistory: boolean;
}

// Keep the live line beside the editor, even when a color change splits the prompt.
export function splitTerminalLine(runs: TerminalRun[]): TerminalLine {
  for (let i = runs.length - 1; i >= 0; --i) {
    const run = runs[i];
    const end = run.text.lastIndexOf('\n');
    if (end < 0) continue;
    const history = runs.slice(0, i);
    const line = runs.slice(i + 1);
    if (end > 0) history.push(part(run, run.text.slice(0, end)));
    if (end + 1 < run.text.length) line.unshift(part(run, run.text.slice(end + 1)));
    return { history, line, hasHistory: true };
  }
  return { history: [], line: runs, hasHistory: false };
}

function part(run: TerminalRun, text: string): TerminalRun {
  return { text, foreground: run.foreground, background: run.background, bold: run.bold };
}
