import assert from 'node:assert/strict';
import test from 'node:test';
import { createPillDrag } from '../src/views/pillDrag.ts';

const press = { screenX: 300, screenY: 86, clientX: 72.4, clientY: 25.7 };

test('small movements stay clicks, larger vertical moves hand off just once', async () => {
  const starts = [];
  const track = createPillDrag(press, () => assert.fail('duplicate movement'), async (x, y) => {
    starts.push([x, y]);
    return true;
  });
  assert.equal(track(301, 88), false);
  assert.deepEqual(starts, []);
  assert.equal(track(300, 90), true);
  track(300, 260);
  await Promise.resolve();
  assert.equal(track(300, 86, true), true);
  assert.deepEqual(starts, [[72, 26]]);
});

test('release before capture replays the final displacement once', async () => {
  const moves = [];
  const track = createPillDrag(press, (x, y) => moves.push([x, y]), async () => false);
  track(300, 100);
  track(342, 250);
  assert.equal(track(344, 255, true), true);
  await Promise.resolve();
  assert.deepEqual(moves, [[44, 169]]);
});

test('fractional pointer coordinates accumulate without sending fractional IPC deltas', () => {
  const moves = [];
  const track = createPillDrag(press, (x, y) => moves.push([x, y]));
  for (let i = 1; i <= 120; ++i) track(300 - i / 1.5, 86 + i / 1.25);
  assert.ok(moves.every(([x, y]) => Number.isInteger(x) && Number.isInteger(y)));
  assert.deepEqual(moves.reduce(([a, b], [x, y]) => [a + x, b + y], [0, 0]), [-80, 96]);
});
