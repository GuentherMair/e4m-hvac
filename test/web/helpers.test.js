'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const H = require('../../web/src/helpers.js');

const DEMAND = Object.freeze({
  vent_iaq_on: 150, vent_iaq_off: 100, vent_rh_on: 65, vent_rh_off: 60,
  humid_rh_on: 40, humid_rh_off: 48,
});

const crossOf = (patch) => H.demandCross({ ...DEMAND, ...patch }, patch);

test('demand thresholds: defaults and the tightest gaps pass', () => {
  assert.equal(crossOf({}), null);
  assert.equal(crossOf({ vent_iaq_off: 149, vent_rh_off: 64, humid_rh_off: 41 }), null);
});

test('demand thresholds: an equal or inverted pair names the sent field', () => {
  const cases = [
    ['vent_iaq_off', { vent_iaq_off: 150 }], ['vent_iaq_on', { vent_iaq_on: 99 }],
    ['vent_rh_off', { vent_rh_off: 65 }], ['vent_rh_on', { vent_rh_on: 59 }],
    ['humid_rh_off', { humid_rh_off: 40 }], ['humid_rh_on', { humid_rh_on: 48 }],
    ['vent_iaq_off', { vent_iaq_on: 120, vent_iaq_off: 130 }],
    ['humid_rh_off', { humid_rh_on: 45, humid_rh_off: 44 }],
  ];
  for (const [field, patch] of cases) {
    assert.deepEqual(crossOf(patch), [field, 'cross'], JSON.stringify(patch));
  }
});

test('demand flag: only booleans show, omitted means unknown', () => {
  assert.equal(H.demandState(true), 'on');
  assert.equal(H.demandState(false), 'off');
  for (const v of [undefined, null, 0, 1, '', 'true']) assert.equal(H.demandState(v), null, String(v));
});

test('iaq bands follow the Bosch scale edges', () => {
  const cases = [[0, 0], [50, 0], [51, 1], [100, 1], [101, 2], [150, 2],
    [151, 3], [200, 3], [201, 4], [250, 4], [251, 5], [350, 5], [351, 6]];
  for (const [v, band] of cases) assert.equal(H.iaqBand(v), band, String(v));
});

test('month names come from the browser, one per month', () => {
  const m = H.monthNames('en');
  assert.equal(m.length, 12);
  assert.deepEqual(m[0], [1, 'January']);
  assert.deepEqual(m[11], [12, 'December']);
  assert.equal(H.monthNames('de')[2][1], 'März');
  assert.equal(H.monthNames('xx-invalid-tag-!')[4][0], 5);
});
