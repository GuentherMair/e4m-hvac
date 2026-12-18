// Pure helpers of the heat pump's pages. Runs in node too (util tests).
const E4MHvac = (() => {
  // Demand pairs [off, on, off stays below on]. Like the firmware, the error
  // names `off` if it is in the patch, else `on`: [field, 'cross'] or null.
  const DEMAND_PAIRS = [
    ['vent_iaq_off', 'vent_iaq_on', true], ['vent_rh_off', 'vent_rh_on', true],
    ['humid_rh_off', 'humid_rh_on', false],
  ];
  const demandCross = (v, patch) => {
    for (const [off, on, below] of DEMAND_PAIRS) {
      if (below ? v[off] < v[on] : v[off] > v[on]) continue;
      return [off in patch ? off : on, 'cross'];
    }
    return null;
  };

  // Demand flags are omitted when unknown: only real booleans count.
  const demandState = (v) => (v === true ? 'on' : v === false ? 'off' : null);

  // Bosch scale: 0 good ... 6 extremely polluted.
  const iaqBand = (iaq) => {
    const edges = [50, 100, 150, 200, 250, 350];
    const i = edges.findIndex((e) => iaq <= e);
    return i < 0 ? 6 : i;
  };

  const monthNames = (lang) => {
    const out = [];
    for (let m = 1; m <= 12; m++) {
      let name = String(m);
      try {
        name = new Intl.DateTimeFormat(lang || undefined, { timeZone: 'UTC', month: 'long' }).format(Date.UTC(2000, m - 1, 15));
      } catch (e) { /* the number stands in */ }
      out.push([m, name]);
    }
    return out;
  };

  return { demandCross, demandState, iaqBand, monthNames };
})();
//#node-only
if (typeof module !== 'undefined') module.exports = E4MHvac;
