// Pure temperature helpers. C is canonical; F is display only (decisions.md).
const E4MTemp = (() => {
  // Half away from zero, never -0 (Math.round rounds -2.5 up to -2).
  const roundAway = (x) => Math.sign(x) * Math.round(Math.abs(x)) + 0;

  const cToF = (c) => (c * 9) / 5 + 32;
  const fToC = (f) => ((f - 32) * 5) / 9;
  const cToWholeF = (c) => roundAway((c * 9) / 5 + 32);
  const cToTenthsF = (c) => roundAway(c * 18 + 320);

  const quantize = (c, step) => roundAway(c / step) * step + 0;
  const onGrid = (c, step) => quantize(c, step) === c;
  const clampC = (c, min, max) => Math.min(max, Math.max(min, c));

  // Next grid point above (dir > 0) or below, clamped to the limits.
  const stepC = (c, dir, step, min, max) => {
    const k = c / step;
    const n = dir > 0 ? Math.floor(k) + 1 : Math.ceil(k) - 1;
    return clampC(n * step + 0, min, max);
  };

  // Whole F when step is 1, tenths of F when 0.5; C shows tenths if needed.
  const setpointShown = (c, f, step) => {
    if (f) {
      return step === 0.5
        ? { value: cToTenthsF(c) / 10, decimals: 1 }
        : { value: cToWholeF(c), decimals: 0 };
    }
    return { value: c, decimals: step === 0.5 || !Number.isInteger(c) ? 1 : 0 };
  };

  // Readings (room, sensor): one decimal in either unit.
  const readingShown = (c, f) => roundAway((f ? cToF(c) : c) * 10) / 10;

  // A displayed value typed or kept back becomes the nearest grid setpoint.
  const fromShown = (v, f, step) => quantize(f ? fToC(v) : v, step);

  const grid = (min, max, step) => {
    const out = [];
    for (let c = min; c <= max; c += step) out.push(c);
    return out;
  };

  return {
    roundAway, cToF, fToC, cToWholeF, cToTenthsF, quantize, onGrid, clampC,
    stepC, setpointShown, readingShown, fromShown, grid,
  };
})();
//#node-only
if (typeof module !== 'undefined') module.exports = E4MTemp;
