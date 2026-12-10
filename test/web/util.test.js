'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const U = require('../../web/src/util.js');

test('hostname follows the DNS label rule', () => {
  const ok = ['a', 'hvac-1a2b3c', 'a-b', '0', 'x'.repeat(32)];
  for (const s of ok) assert.equal(U.hostnameCheck(s), null, s);
  assert.equal(U.hostnameCheck(''), 'length');
  assert.equal(U.hostnameCheck('x'.repeat(33)), 'length');
  for (const s of ['-a', 'a-', 'A', 'a_b', 'a b', 'ä', 'a.b']) {
    assert.equal(U.hostnameCheck(s), 'format', s);
  }
});

test('ssid is 1..32 bytes without NUL', () => {
  assert.equal(U.ssidCheck('x'), null);
  assert.equal(U.ssidCheck('x'.repeat(32)), null);
  assert.equal(U.ssidCheck(''), 'length');
  assert.equal(U.ssidCheck('x'.repeat(33)), 'length');
  assert.equal(U.ssidCheck('ä'.repeat(16)), null);
  assert.equal(U.ssidCheck('ä'.repeat(17)), 'length');
  assert.equal(U.ssidCheck('a\u0000b'), 'format');
});

test('psk: open, or 8..63 printable ASCII; no raw 64 hex keys', () => {
  assert.equal(U.pskCheck(''), null);
  assert.equal(U.pskCheck('1234567'), 'length');
  assert.equal(U.pskCheck('12345678'), null);
  assert.equal(U.pskCheck('x'.repeat(63)), null);
  assert.equal(U.pskCheck('a'.repeat(64)), 'length');
  assert.equal(U.pskCheck('x'.repeat(65)), 'length');
  assert.equal(U.pskCheck('ö'.repeat(32)), 'length'); // bytes, like the device
  assert.equal(U.pskCheck('passwörd1'), 'format');
  assert.equal(U.pskCheck('tab\tpassword'), 'format');
});

test('admin password: 8..64 bytes, no control characters', () => {
  assert.equal(U.adminPwCheck('1234567'), 'length');
  assert.equal(U.adminPwCheck('12345678'), null);
  assert.equal(U.adminPwCheck('x'.repeat(64)), null);
  assert.equal(U.adminPwCheck('x'.repeat(65)), 'length');
  assert.equal(U.adminPwCheck('ää'.repeat(16)), null);
  assert.equal(U.adminPwCheck('ää'.repeat(17)), 'length');
  assert.equal(U.adminPwCheck('abcdefg\n'), 'format');
  assert.equal(U.adminPwCheck('abcdefg\u0085'), 'format');
});

test('topics reject wildcards and edge slashes', () => {
  assert.equal(U.topicCheck('e4m/{host}', 64), null);
  for (const s of ['a/+', 'a#', '$SYS', '/a', 'a/']) {
    assert.equal(U.topicCheck(s, 64), 'format', s);
  }
  assert.equal(U.topicCheck('x'.repeat(65), 64), 'length');
});

test('numbers: bounds, whole, tenths', () => {
  assert.equal(U.numCheck(1, 1, 65535, true), null);
  assert.equal(U.numCheck(0, 1, 65535, true), 'range');
  assert.equal(U.numCheck(65536, 1, 65535, true), 'range');
  assert.equal(U.numCheck(1.5, 1, 9, true), 'format');
  assert.equal(U.numCheck(NaN, 1, 9, true), 'invalid');
  assert.equal(U.numCheck('3', 1, 9, true), 'invalid');
  assert.equal(U.numCheck(-10, -10, 10, false, true), null);
  assert.equal(U.numCheck(0.3, -10, 10, false, true), null);
  assert.equal(U.numCheck(0.25, -10, 10, false, true), 'format');
});

const DEMAND = Object.freeze({
  vent_iaq_on: 150, vent_iaq_off: 100, vent_rh_on: 65, vent_rh_off: 60,
  humid_rh_on: 40, humid_rh_off: 48,
});

const crossOf = (patch) => U.demandCross({ ...DEMAND, ...patch }, patch);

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
  assert.equal(U.demandState(true), 'on');
  assert.equal(U.demandState(false), 'off');
  for (const v of [undefined, null, 0, 1, '', 'true']) assert.equal(U.demandState(v), null, String(v));
});

test('iaq bands follow the Bosch scale edges', () => {
  const cases = [[0, 0], [50, 0], [51, 1], [100, 1], [101, 2], [150, 2],
    [151, 3], [200, 3], [201, 4], [250, 4], [251, 5], [350, 5], [351, 6]];
  for (const [v, band] of cases) assert.equal(U.iaqBand(v), band, String(v));
});

test('rssi levels', () => {
  assert.equal(U.rssiLevel(-50), 3);
  assert.equal(U.rssiLevel(-60), 3);
  assert.equal(U.rssiLevel(-61), 2);
  assert.equal(U.rssiLevel(-75), 1);
  assert.equal(U.rssiLevel(-90), 0);
});

test('log time', () => {
  assert.equal(U.logTime(0), '00:00.000');
  assert.equal(U.logTime(61234), '01:01.234');
  assert.equal(U.logTime(3661000), '1:01:01');
});

test('scan list accepts both shapes, dedupes, sorts', () => {
  const rows = [
    { ssid: 'b', rssi: -70, secure: true },
    { ssid: 'a', rssi: -40, secure: false },
    { ssid: 'b', rssi: -80, secure: true },
    { ssid: '', rssi: -10, secure: false },
  ];
  const a = U.scanList(rows);
  assert.deepEqual(a.list.map((r) => r.ssid), ['a', 'b']);
  assert.equal(a.list[1].rssi, -70);
  assert.equal(a.scanning, false);
  const b = U.scanList({ scanning: true, aps: rows });
  assert.equal(b.scanning, true);
  assert.equal(b.list.length, 2);
  assert.deepEqual(U.scanList(null), { list: [], scanning: false });
  assert.deepEqual(U.scanList({ aps: 'x' }).list, []);
  assert.equal(U.scanList(Array.from({ length: 30 }, (_, i) => ({ ssid: 's' + i, rssi: -i }))).list.length, 20);
});

const hello = (o) => ({ setup: false, admin_set: true, auth_fault: false, ...o });

test('entry view: never a login form that cannot work', () => {
  const cases = [
    [{ setup: true, admin_set: false }, 'setup'],
    [{ setup: true }, 'setup'],
    [{}, 'login'],
    // Unclaimed and closed here (window over, or the station side).
    [{ admin_set: false }, 'hold'],
    // An unreadable record keeps the login view with its notice.
    [{ admin_set: false, auth_fault: true }, 'login'],
    [{ admin_set: undefined }, 'login'],
  ];
  for (const [o, view] of cases) assert.equal(U.entryView(hello(o)), view, JSON.stringify(o));
});

// A hand cranked timer: run() fires the pending callback and waits for it.
const crank = () => {
  const c = { fn: null, ms: 0, cancelled: 0 };
  c.later = (fn, ms) => { c.fn = fn; c.ms = ms; return 7; };
  c.cancel = (id) => { assert.equal(id, 7); c.cancelled += 1; c.fn = null; };
  c.run = async () => { const f = c.fn; c.fn = null; await f(); };
  return c;
};

test('hold poll asks again until setup opens, then stops', async () => {
  const c = crank();
  const answers = [hello({ admin_set: false }), new Error('link down'),
    hello({ admin_set: false }), hello({ admin_set: false, setup: true })];
  const seen = [];
  let asked = 0;
  U.watchHold(async () => {
    const a = answers[asked++];
    if (a instanceof Error) throw a;
    return a;
  }, (h) => seen.push(h), 3000, c.later, c.cancel);
  assert.equal(asked, 0);
  for (let i = 0; i < 3; i++) {
    assert.equal(c.ms, 3000);
    await c.run();
    assert.equal(seen.length, 0, String(i));
  }
  await c.run();
  assert.equal(asked, 4);
  assert.deepEqual(seen, [answers[3]]);
  assert.equal(c.fn, null);
});

test('hold poll: a torn down view hears nothing more', async () => {
  const c = crank();
  let release;
  const seen = [];
  const stop = U.watchHold(() => new Promise((r) => { release = r; }), (h) => seen.push(h),
    3000, c.later, c.cancel);
  const pending = c.run();
  stop();
  release(hello({ admin_set: false, setup: true }));
  await pending;
  assert.equal(seen.length, 0);
  assert.equal(c.fn, null);
  assert.equal(c.cancelled, 1);
});

test('view of a hash: unknown and prototype names show Control', () => {
  assert.equal(U.viewOf(''), 'control');
  assert.equal(U.viewOf('#/'), 'control');
  assert.equal(U.viewOf('#/set'), 'menu');
  assert.equal(U.viewOf('#/set/maint'), 'maint');
  for (const h of ['#/toString', '#/constructor', '#/__proto__', '#/hasOwnProperty', '#/valueOf', '#/nope']) {
    assert.equal(U.viewOf(h), 'control', h);
  }
});

// Many timers and one clock; run(ms) fires them in order and settles promises.
const timers = () => {
  let now = 0;
  let id = 0;
  const q = new Map();
  const flush = () => new Promise((r) => setImmediate(r));
  return {
    now: () => now,
    later: (fn, ms) => { q.set(++id, { at: now + ms, fn }); return id; },
    cancel: (i) => q.delete(i),
    pending: () => q.size,
    run: async (ms) => {
      const end = now + ms;
      await flush();
      for (;;) {
        let next = null;
        for (const [k, v] of q) if (v.at <= end && (!next || v.at < next[1].at)) next = [k, v];
        if (!next) break;
        q.delete(next[0]);
        now = next[1].at;
        next[1].fn();
        await flush();
      }
      now = end;
    },
  };
};

// A liveLink over fake streams. `streams` keeps every one ever opened.
const linkRig = (o = {}) => {
  const c = timers();
  const r = { c, streams: [], hidden: false, uploading: false, probes: 0, probe: async () => true };
  r.open = () => r.streams.filter((s) => s.open).length;
  r.last = () => r.streams[r.streams.length - 1];
  r.link = U.liveLink({
    open: (on) => {
      const s = { on, open: true, at: c.now() };
      r.streams.push(s);
      return () => { s.open = false; };
    },
    probe: () => { r.probes += 1; return r.probe(); },
    awake: () => !r.hidden || r.uploading,
    later: c.later,
    cancel: c.cancel,
    now: c.now,
    ...o,
  });
  r.visibility = (hidden) => { r.hidden = hidden; r.link.refresh(); };
  return r;
};

// Loses the newest stream and returns how long the next one took.
const retryDelay = async (r) => {
  const before = r.streams.length;
  const t0 = r.c.now();
  r.last().on.lost();
  await r.c.run(60000);
  assert.equal(r.streams.length, before + 1);
  return r.last().at - t0;
};

test('live link: one stream, and none after stop', async () => {
  const r = linkRig();
  r.link.start();
  assert.equal(r.open(), 1);
  r.link.stop();
  assert.equal(r.open(), 0);
  r.visibility(false);
  await r.c.run(60000);
  assert.equal(r.streams.length, 1);
  assert.equal(r.c.pending(), 0);
});

test('live link: streams that die young back off up to 30 s', async () => {
  const r = linkRig();
  r.link.start();
  const waits = [];
  for (let i = 0; i < 7; i++) {
    r.last().on.up(); // opening does not reset the backoff
    waits.push(await retryDelay(r));
    r.last().at = r.c.now();
  }
  assert.deepEqual(waits, [1000, 2000, 4000, 8000, 16000, 30000, 30000]);
});

test('live link: only a stream that stayed up 10 s resets the backoff', async () => {
  for (const [upMs, next] of [[9999, 8000], [10000, 1000]]) {
    const r = linkRig();
    r.link.start();
    for (let i = 0; i < 3; i++) {
      r.last().on.lost();
      await r.c.run([1000, 2000, 4000][i]);
    }
    r.last().on.up();
    await r.c.run(upMs);
    assert.equal(await retryDelay(r), next, String(upMs));
  }
  // Never came up at all: age alone is not enough.
  const r = linkRig();
  r.link.start();
  r.last().on.lost();
  await r.c.run(1000);
  await r.c.run(20000);
  assert.equal(await retryDelay(r), 2000);
});

test('live link: a hidden tab holds no stream and no timer', async () => {
  const r = linkRig();
  r.link.start();
  r.visibility(true);
  assert.equal(r.open(), 0);
  await r.c.run(120000);
  assert.deepEqual([r.streams.length, r.c.pending()], [1, 0]);
  r.visibility(false);
  r.link.refresh();
  assert.deepEqual([r.streams.length, r.open()], [2, 1]);
});

test('live link: started in a hidden tab it waits for the tab', () => {
  const r = linkRig();
  r.hidden = true;
  r.link.start();
  assert.equal(r.streams.length, 0);
  r.visibility(false);
  assert.equal(r.open(), 1);
});

test('live link: an upload keeps the stream of a hidden tab', async () => {
  const r = linkRig();
  r.link.start();
  r.uploading = true;
  r.visibility(true);
  assert.equal(r.open(), 1);
  r.last().on.lost(); // and it is restored while still hidden
  await r.c.run(1000);
  assert.equal(r.open(), 1);
  r.uploading = false;
  r.link.refresh();
  assert.equal(r.open(), 0);
});

test('live link: a pending retry never adds a second stream', async () => {
  const r = linkRig();
  r.link.start();
  r.last().on.lost();
  r.link.refresh(); // visible: the retry stays in charge
  r.link.refresh();
  assert.equal(r.streams.length, 1);
  await r.c.run(1000);
  assert.deepEqual([r.streams.length, r.open()], [2, 1]);

  // The probe is under way while the tab is hidden and shown again.
  let release;
  r.probe = () => new Promise((done) => { release = done; });
  r.last().on.lost();
  await r.c.run(30000);
  r.visibility(true);
  r.visibility(false);
  assert.deepEqual([r.streams.length, r.open()], [3, 1]);
  release(true); // the stale answer changes nothing
  await r.c.run(60000);
  assert.deepEqual([r.streams.length, r.open()], [3, 1]);
});

test('live link: errors of a closed stream are ignored', async () => {
  const r = linkRig();
  r.link.start();
  const old = r.last();
  old.on.lost();
  await r.c.run(1000);
  old.on.lost();
  old.on.up();
  await r.c.run(60000);
  assert.deepEqual([r.streams.length, r.open()], [2, 1]);
});

test('live link: an unreachable device is asked again, a refusal is not', async () => {
  const r = linkRig();
  r.link.start();
  r.probe = async () => { throw new Error('down'); };
  r.last().on.lost();
  await r.c.run(1000 + 2000 + 4000);
  assert.deepEqual([r.probes, r.streams.length], [3, 1]);
  r.probe = async () => false; // the session is gone
  await r.c.run(120000);
  assert.deepEqual([r.probes, r.streams.length, r.c.pending()], [4, 1, 0]);
});

// The device keeps three streams and evicts the oldest. Four visible tabs used
// to reopen about once a second each, for ever.
test('live link: four tabs on a three stream server settle down', async () => {
  const c = timers();
  const server = [];
  let opened = 0;
  const tab = () => U.liveLink({
    open: (on) => {
      const s = { on };
      opened += 1;
      server.push(s);
      c.later(() => { if (server.includes(s)) on.up(); }, 10);
      if (server.length > 3) {
        const victim = server.shift();
        c.later(() => victim.on.lost(), 20);
      }
      return () => { const i = server.indexOf(s); if (i >= 0) server.splice(i, 1); };
    },
    probe: async () => true,
    awake: () => true,
    later: c.later,
    cancel: c.cancel,
    now: c.now,
  });
  for (let i = 0; i < 4; i++) tab().start();
  await c.run(600000);
  assert.ok(opened < 150, `${opened} streams in 10 minutes`);
});

const scanRig = (answers) => {
  const c = timers();
  const r = { c, asked: 0, shown: [], failed: 0, done: 0 };
  r.poll = U.scanPoll({
    ask: async () => {
      const a = answers[Math.min(r.asked++, answers.length - 1)];
      if (a instanceof Error) throw a;
      return a;
    },
    show: (a) => { r.shown.push(a); return a.scanning; },
    fail: () => { r.failed += 1; },
    done: () => { r.done += 1; },
    later: c.later,
    cancel: c.cancel,
  });
  return r;
};

test('scan poll asks every 2 s until the scan ends', async () => {
  const r = scanRig([{ scanning: true }, { scanning: true }, { scanning: false }]);
  r.poll.start();
  await r.c.run(3999);
  assert.deepEqual([r.asked, r.done], [2, 0]);
  await r.c.run(1);
  await r.c.run(60000);
  assert.deepEqual([r.asked, r.shown.length, r.done, r.c.pending()], [3, 3, 1, 0]);
});

test('scan poll gives up after nine asks, or at the first error', async () => {
  const r = scanRig([{ scanning: true }]);
  r.poll.start();
  await r.c.run(60000);
  assert.deepEqual([r.asked, r.done, r.c.pending()], [9, 1, 0]);
  const e = scanRig([new Error('x')]);
  e.poll.start();
  await e.c.run(60000);
  assert.deepEqual([e.asked, e.failed, e.done, e.c.pending()], [1, 1, 1, 0]);
});

test('scan poll: stop ends the chain, also with an answer under way', async () => {
  const r = scanRig([{ scanning: true }]);
  r.poll.start();
  await r.c.run(2000);
  r.poll.stop();
  await r.c.run(60000);
  assert.deepEqual([r.asked, r.c.pending()], [2, 0]);

  const late = scanRig([{ scanning: true }]);
  late.poll.start(); // not awaited: the view goes before the answer arrives
  late.poll.stop();
  await late.c.run(60000);
  assert.deepEqual([late.shown.length, late.done, late.c.pending()], [0, 0, 0]);
});

test('scan poll: starting again leaves one chain', async () => {
  const r = scanRig([{ scanning: true }]);
  r.poll.start();
  await r.c.run(100);
  r.poll.start();
  await r.c.run(100);
  assert.equal(r.c.pending(), 1);
});

test('reboot wait runs once and remembers that it was an OTA', () => {
  const runs = [];
  const wait = U.rebootWait((job) => runs.push(job));
  wait('mnt.rebooting', false);
  assert.deepEqual(runs[0], { key: 'mnt.rebooting', ota: false, quick: false });
  wait('mnt.rebooting', true);
  wait('mnt.rebooting', false);
  assert.equal(runs.length, 1);
  assert.equal(runs[0].ota, true);
});

test('time zone offsets run from -12:00 to +14:00 in quarter hours', () => {
  const o = U.tzOffsets();
  assert.equal(o.length, 105);
  assert.deepEqual(o[0], [-720, 'UTC-12:00']);
  assert.deepEqual(o[o.length - 1], [840, 'UTC+14:00']);
  assert.ok(o.some(([m, s]) => m === 0 && s === 'UTC'));
  assert.ok(o.some(([m, s]) => m === 345 && s === 'UTC+05:45'));
  assert.ok(o.some(([m, s]) => m === -210 && s === 'UTC-03:30'));
  assert.ok(o.some(([m, s]) => m === -15 && s === 'UTC-00:15'));
  for (let i = 1; i < o.length; i++) assert.equal(o[i][0] - o[i - 1][0], 15);
  assert.equal(new Set(o.map((x) => x[1])).size, o.length);
});

test('clock text is the local time of the device, not of the browser', () => {
  const noon = 1768478400; // 2026-01-15 12:00:00 UTC
  assert.match(U.clockText(noon, 60, 'en-GB'), /13:00/);
  assert.match(U.clockText(noon, -345, 'en-GB'), /06:15/);
  assert.match(U.clockText(noon, 0, 'en-GB'), /12:00/);
  // The offset moves the date too.
  const midnight = 1768521600; // 2026-01-16 00:00:00 UTC
  const t = U.clockText(midnight, -15, 'en-GB');
  assert.match(t, /23:45/);
  assert.match(t, /15/);
  assert.doesNotMatch(t, /16/);
  assert.match(U.clockText(midnight, 840, 'en-GB'), /14:00/);
});

test('clock text follows the 12 or 24 hour choice, not the language', () => {
  const afternoon = 1768482000; // 2026-01-15 13:00:00 UTC
  for (const lang of ['en-US', 'de']) {
    assert.match(U.clockText(afternoon, 0, lang, false), /13:00/, lang);
    assert.match(U.clockText(afternoon, 0, lang, true), /01:00/, lang);
  }
  assert.match(U.clockText(afternoon, 0, 'en-US', true), /PM/);
  assert.doesNotMatch(U.clockText(afternoon, 0, 'en-US', false), /PM/);
  // Midnight is 00:00 or 12:00, never 24:00.
  const midnight = 1768521600;
  assert.match(U.clockText(midnight, 0, 'en-US', false), /00:00/);
  assert.match(U.clockText(midnight, 0, 'en-US', true), /12:00/);
});

test('clock text survives an unknown language', () => {
  assert.match(U.clockText(1768478400, 60, 'xx-invalid-tag-!'), /13:00/);
  assert.equal(typeof U.clockText(0, 0, ''), 'string');
});

test('month names come from the browser, one per month', () => {
  const m = U.monthNames('en');
  assert.equal(m.length, 12);
  assert.deepEqual(m[0], [1, 'January']);
  assert.deepEqual(m[11], [12, 'December']);
  assert.equal(U.monthNames('de')[2][1], 'März');
  assert.equal(U.monthNames('xx-invalid-tag-!')[4][0], 5);
});

test('tab keys move along the visual row and wrap', () => {
  assert.equal(U.tabKey(3, 0, 'ArrowRight', false), 1);
  assert.equal(U.tabKey(3, 2, 'ArrowRight', false), 0);
  assert.equal(U.tabKey(3, 0, 'ArrowLeft', false), 2);
  assert.equal(U.tabKey(3, 1, 'ArrowLeft', false), 0);
  assert.equal(U.tabKey(3, 1, 'Home', false), 0);
  assert.equal(U.tabKey(3, 1, 'End', false), 2);
});

test('in a right-to-left page the arrows swap, Home and End do not', () => {
  assert.equal(U.tabKey(3, 0, 'ArrowLeft', true), 1);
  assert.equal(U.tabKey(3, 0, 'ArrowRight', true), 2);
  assert.equal(U.tabKey(3, 1, 'Home', true), 0);
  assert.equal(U.tabKey(3, 1, 'End', true), 2);
});

test('other keys leave the tabs alone', () => {
  for (const k of ['Tab', 'Enter', ' ', 'ArrowUp', 'ArrowDown', 'a']) {
    assert.equal(U.tabKey(3, 1, k, false), null, k);
  }
});
