// SPDX-License-Identifier: GPL-2.0-only
export const defaultShortcuts = 'Ctrl Ctrl+C Tab Left Up Down Right Enter';
export const shortcutsPerRow = 8;
export const shortcutWidth = 52;
export const shortcutLimit = 2 * shortcutsPerRow;

export const keyboardActions = ['Switch', 'Mode', 'Hide'];
export const editingKeys = ['Ctrl', 'Alt', 'Shift', 'Esc', 'Tab', 'Enter', 'Backspace', 'Del', 'Ins',
  'Left', 'Up', 'Down', 'Right', 'Home', 'End', 'PgUp', 'PgDn'];
export const controlKeys = ['Ctrl+A', 'Ctrl+C', 'Ctrl+D', 'Ctrl+E', 'Ctrl+K', 'Ctrl+L', 'Ctrl+R',
  'Ctrl+U', 'Ctrl+W', 'Ctrl+Z'];
export const functionKeys = ['F1', 'F2', 'F3', 'F4', 'F5', 'F6', 'F7', 'F8', 'F9', 'F10', 'F11', 'F12'];
export const shellKeys = ['/', '-', '_', '|', '~', '&', '$', '*', '>', '<', '=', ':'];
export const availableShortcuts = keyboardActions.concat(editingKeys, controlKeys, functionKeys, shellKeys);

export function shortcutLabel(key: string): string {
  switch (key) {
    case 'Left': return '←';
    case 'Right': return '→';
    case 'Up': return '↑';
    case 'Down': return '↓';
    case 'Enter': return '↵';
    case 'PgUp': return 'Pg↑';
    case 'PgDn': return 'Pg↓';
    case 'Backspace': return '⌫';
    case 'Switch': return '键盘';
    case 'Mode': return '行输入';
    case 'Hide': return '收起';
    default: return key;
  }
}

// Only known, unique keys can reach the terminal, including after an upgrade.
export function shortcutList(saved: string): string[] {
  if (saved === '') return [];
  const result: string[] = [];
  for (const key of saved.split(' ')) {
    if (availableShortcuts.includes(key) && !result.includes(key)) result.push(key);
    if (result.length === shortcutLimit) break;
  }
  return result.length ? result : defaultShortcuts.split(' ');
}

export function placeShortcut(keys: string[], name: string, index: number): string[] {
  if (!availableShortcuts.includes(name) || (keys.length >= shortcutLimit && !keys.includes(name))) return keys;
  const next = keys.filter((key: string) => key !== name);
  next.splice(Math.max(0, index), 0, name);
  return next;
}

export function shortcutRows(keys: string[], availableWidth: number = 0): string[][] {
  if (!keys.length) return [];
  if (keys.length > shortcutsPerRow && availableWidth >= Math.min(keys.length, shortcutLimit) * shortcutWidth) {
    return [keys.slice(0, shortcutLimit)];
  }
  const first = keys.slice(0, shortcutsPerRow);
  return keys.length > shortcutsPerRow ? [first, keys.slice(shortcutsPerRow, shortcutLimit)] : [first];
}

export function keyHeight(size: number): number {
  return size === 0 ? 30 : size === 2 ? 40 : 34;
}

export function keyFont(size: number): number {
  return size === 0 ? 9 : size === 2 ? 11 : 10;
}
