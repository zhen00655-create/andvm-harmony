import assert from 'node:assert/strict';
import test from 'node:test';
import { shortcutChord, textChords } from '../entry/src/main/ets/input/DesktopKeyboard.ts';

test('desktop input preserves case and the shifted punctuation keys', () => {
  assert.deepEqual(textChords('A'), [[225, 4]]);
  assert.deepEqual(textChords('#'), [[225, 32]]);
  assert.deepEqual(textChords('~'), [[225, 53]]);
  assert.deepEqual(textChords('/'), [[56]]);
  assert.deepEqual(shortcutChord('Ctrl+L'), [224, 15]);
});

test('Unicode entry commits one scalar, including a supplementary character', () => {
  assert.deepEqual(textChords('中'), [[224,225,24], [33], [8], [31], [7], [40]]); // U+4E2D
  assert.deepEqual(textChords('😀'), [[224,225,24], [30], [9], [35], [39], [39], [40]]);
});
