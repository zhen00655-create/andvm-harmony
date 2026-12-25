import assert from 'node:assert/strict';
import test from 'node:test';
import { DesktopTrackpad } from '../entry/src/main/ets/input/DesktopTrackpad.ts';

function device() {
  const events = [];
  const pad = new DesktopTrackpad((...report) => events.push(report));
  return { events, pad };
}

test('a tap clicks at the current cursor and a stationary hold right-clicks', () => {
  const { events, pad } = device();
  pad.down(1, 120, 230, 0);
  pad.up(1, 121, 230, 2, 40);
  pad.down(2, 12, 30, 600);
  pad.up(2, 12, 30, 2, 1200);
  assert.deepEqual(events, [[0,0,1,0], [0,0,0,0], [0,0,2,0], [0,0,0,0]]);
});

test('glide preserves fractional deltas and lifting after motion never clicks', () => {
  const { events, pad } = device();
  pad.down(1, 20, 30, 0);
  pad.move(1, 25, 30, 1.5);
  pad.move(1, 26, 30, 1.5);
  pad.up(1, 26, 30, 1.5, 100);
  assert.deepEqual(events, [[7,0,0,0], [2,0,0,0]]);
});

test('second tap holds the left button for dragging and cancellation releases it', () => {
  const { events, pad } = device();
  pad.down(1, 10, 10, 0);
  pad.up(1, 10, 10, 1, 50);
  pad.down(2, 10, 10, 150);
  pad.move(2, 30, 10, 1);
  pad.cancel();
  pad.up(2, 40, 10, 1, 220);
  assert.deepEqual(events, [[0,0,1,0], [0,0,0,0], [0,0,1,0], [20,0,1,0], [0,0,0,0]]);
});

test('two fingers scroll without moving the cursor or clicking on lift', () => {
  const { events, pad } = device();
  pad.down(1, 10, 10, 0);
  pad.down(2, 60, 10, 20);
  pad.move(2, 60, 50, 1);
  pad.move(1, 10, 50, 1);
  pad.up(2, 60, 50, 1, 80);
  pad.move(1, 22, 60, 1);
  pad.up(1, 22, 60, 1, 120);
  assert.deepEqual(events, [[0,0,0,120], [0,0,0,120]]);
});
