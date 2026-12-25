// SPDX-License-Identifier: GPL-2.0-only
// USB HID usages for the bundled Debian desktop's US keyboard layout.
export const shortcutNames = ['Ctrl+A', 'Ctrl+C', 'Ctrl+V', 'Ctrl+X', 'Ctrl+Z', 'Ctrl+L', 'Alt+Tab', 'Ctrl+Alt+T'];
const shortcuts: number[][] = [[224,4], [224,6], [224,25], [224,27], [224,29], [224,15], [226,43], [224,226,23]];

export function shortcutChord(name: string): number[] {
  return shortcuts[shortcutNames.indexOf(name)] ?? [];
}

export function textChords(character: string): number[][] {
  const n = character.codePointAt(0) ?? 0;
  if (n >= 97 && n <= 122) return [[n - 93]];
  if (n >= 65 && n <= 90) return [[225, n - 61]];
  if (character === '\n' || character === '\r') return [[40]];
  if (character === '\t') return [[43]];
  if (character === ' ') return [[44]];
  const plain = "1234567890-=[]\\;'`,./";
  const shifted = '!@#$%^&*()_+{}|:"~<>?';
  const usages = [30,31,32,33,34,35,36,37,38,39,45,46,47,48,49,51,52,53,54,55,56];
  const index = plain.indexOf(character);
  if (index >= 0) return [[usages[index]]];
  const upper = shifted.indexOf(character);
  if (upper >= 0) return [[225, usages[upper]]];
  if (n < 32 || n === 127) return [];
  // GTK/Chromium Unicode input, with one confirmation per scalar (including non-BMP text).
  const result: number[][] = [[224,225,24]];
  for (const digit of n.toString(16)) result.push(textChords(digit)[0]);
  result.push([40]);
  return result;
}
