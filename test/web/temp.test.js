'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const T = require('../../web/src/temp.js');

const WHOLE_F = {
  16: 61, 17: 63, 18: 64, 19: 66, 20: 68, 21: 70, 22: 72, 23: 73,
  24: 75, 25: 77, 26: 79, 27: 81, 28: 82, 29: 84, 30: 86, 31: 88,
};

test('roundAway: half away from zero, no negative zero', () => {
  const cases = [[2.5, 3], [-2.5, -3], [0.5, 1], [-0.5, -1], [1.49, 1],
    [-1.49, -1], [-0.4, 0], [0, 0]];
  for (const [x, want] of cases) assert.equal(T.roundAway(x), want, String(x));
  assert.ok(Object.is(T.roundAway(-0.4), 0));
  assert.ok(Object.is(T.roundAway(-0), 0));
  assert.ok(Number.isNaN(T.roundAway(NaN)));
});

test('C to whole F matches the reference table', () => {
  for (const [c, f] of Object.entries(WHOLE_F)) {
    assert.equal(T.cToWholeF(Number(c)), f, `${c} C`);
  }
});

test('C to tenths of F is exact on the half degree grid', () => {
  assert.equal(T.cToTenthsF(16), 608);
  assert.equal(T.cToTenthsF(16.5), 617);
  assert.equal(T.cToTenthsF(22.5), 725);
  assert.equal(T.cToTenthsF(0), 320);
  assert.equal(T.cToTenthsF(-0.5), 311);
  assert.equal(T.cToTenthsF(-40), -400);
});

test('negative Fahrenheit rounds away from zero', () => {
  assert.equal(T.cToWholeF(-20.3), -5);
  assert.equal(T.cToWholeF(-19.5), -3);
  assert.equal(T.cToTenthsF(-17.8), 0);
});

test('whole F round trip is stable for every whole degree', () => {
  for (let f = -40; f <= 140; f++) {
    assert.equal(T.cToWholeF(T.fToC(f)), f, `${f} F`);
  }
});

test('tenths F round trip is stable for every tenth', () => {
  for (let t = -400; t <= 1400; t++) {
    assert.equal(T.cToTenthsF(T.fToC(t / 10)), t, `${t / 10} F`);
  }
});

for (const step of [1, 0.5]) {
  test(`shown F value returns the same setpoint on the grid, step ${step}`, () => {
    for (const c of T.grid(-20, 60, step)) {
      const { value } = T.setpointShown(c, true, step);
      assert.equal(T.fromShown(value, true, step), c, `${c} C`);
    }
  });

  test(`shown C value returns the same setpoint, step ${step}`, () => {
    for (const c of T.grid(16, 31, step)) {
      const { value } = T.setpointShown(c, false, step);
      assert.equal(T.fromShown(value, false, step), c);
    }
  });

  test(`stepping walks the grid without gaps, step ${step}`, () => {
    const g = T.grid(16, 31, step);
    for (let i = 0; i + 1 < g.length; i++) {
      assert.equal(T.stepC(g[i], 1, step, 16, 31), g[i + 1]);
      assert.equal(T.stepC(g[i + 1], -1, step, 16, 31), g[i]);
    }
    assert.equal(T.stepC(31, 1, step, 16, 31), 31);
    assert.equal(T.stepC(16, -1, step, 16, 31), 16);
  });

  test(`in F every press changes the shown value, step ${step}`, () => {
    let c = 16;
    let last = T.setpointShown(c, true, step).value;
    for (;;) {
      const n = T.stepC(c, 1, step, 16, 31);
      if (n === c) break;
      const shown = T.setpointShown(n, true, step).value;
      assert.ok(shown > last, `${c} -> ${n}`);
      c = n;
      last = shown;
    }
    assert.equal(c, 31);
  });
}

test('display decimals follow the step', () => {
  assert.deepEqual(T.setpointShown(22, false, 1), { value: 22, decimals: 0 });
  assert.deepEqual(T.setpointShown(22, false, 0.5), { value: 22, decimals: 1 });
  assert.deepEqual(T.setpointShown(22.5, false, 1), { value: 22.5, decimals: 1 });
  assert.deepEqual(T.setpointShown(22, true, 1), { value: 72, decimals: 0 });
  assert.deepEqual(T.setpointShown(22.5, true, 1), { value: 73, decimals: 0 });
  assert.deepEqual(T.setpointShown(16.5, true, 0.5), { value: 61.7, decimals: 1 });
});

test('legacy drift cases keep their setpoint through F', () => {
  for (const c of [18, 19, 23, 24, 28, 29]) {
    const { value } = T.setpointShown(c, true, 1);
    assert.equal(T.fromShown(value, true, 1), c, `${c} C`);
  }
});

test('stepC from an off-grid value goes to the neighbouring grid point', () => {
  assert.equal(T.stepC(22.3, 1, 1, 16, 31), 23);
  assert.equal(T.stepC(22.3, -1, 1, 16, 31), 22);
  assert.equal(T.stepC(22.5, 1, 1, 16, 31), 23);
  assert.equal(T.stepC(22.5, -1, 1, 16, 31), 22);
  assert.equal(T.stepC(22.2, 1, 0.5, 16, 31), 22.5);
  assert.equal(T.stepC(22.2, -1, 0.5, 16, 31), 22);
  assert.equal(T.stepC(40, -1, 1, 16, 31), 31);
});

test('limits clamp stepping', () => {
  assert.equal(T.stepC(20, 1, 1, 18, 20), 20);
  assert.equal(T.stepC(18, -1, 1, 18, 20), 18);
  assert.equal(T.clampC(5, 16, 31), 16);
  assert.equal(T.clampC(50, 16, 31), 31);
});

test('quantize and onGrid', () => {
  assert.equal(T.quantize(22.26, 0.5), 22.5);
  assert.equal(T.quantize(22.24, 0.5), 22);
  assert.equal(T.quantize(22.5, 1), 23);
  assert.equal(T.quantize(-22.5, 1), -23);
  assert.ok(T.onGrid(22.5, 0.5));
  assert.ok(!T.onGrid(22.5, 1));
  assert.ok(!T.onGrid(22.3, 0.5));
});

test('readings show one decimal in either unit', () => {
  assert.equal(T.readingShown(23.46, false), 23.5);
  assert.equal(T.readingShown(23.5, true), 74.3);
  assert.equal(T.readingShown(-0.04, false), 0);
  assert.equal(T.readingShown(0, true), 32);
});
