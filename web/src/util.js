// Pure helpers: field checks (mirror settings.md), scan list, log time.
// A check returns null when fine, else the REST error code it would get.
const E4MUtil = (() => {
  const utf8len = (s) => new TextEncoder().encode(s).length;
  const hasCtl = (s) => /[\u0000-\u001f\u007f-\u009f]/.test(s);

  const hostnameCheck = (s) => {
    if (s.length < 1 || s.length > 32) return 'length';
    return /^[a-z0-9]([a-z0-9-]*[a-z0-9])?$/.test(s) ? null : 'format';
  };

  const ssidCheck = (s) => {
    const n = utf8len(s);
    if (n < 1 || n > 32) return 'length';
    return s.indexOf('\u0000') < 0 ? null : 'format';
  };

  // Empty = open network; else 8..63 bytes of printable ASCII.
  const pskCheck = (s) => {
    if (s === '') return null;
    const n = utf8len(s);
    if (n < 8 || n > 63) return 'length';
    return /^[ -~]+$/.test(s) ? null : 'format';
  };

  const adminPwCheck = (s) => {
    const n = utf8len(s);
    if (n < 8 || n > 64) return 'length';
    return hasCtl(s) ? 'format' : null;
  };

  const topicCheck = (s, max) => {
    if (utf8len(s) > max) return 'length';
    return /[+#$]/.test(s) || /^\/|\/$/.test(s) ? 'format' : null;
  };

  const numCheck = (v, min, max, whole, tenths) => {
    if (typeof v !== 'number' || !Number.isFinite(v)) return 'invalid';
    if (v < min || v > max) return 'range';
    if (whole && !Number.isInteger(v)) return 'format';
    if (tenths && Math.abs(v * 10 - Math.round(v * 10)) > 1e-6) return 'format';
    return null;
  };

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

  const rssiLevel = (dbm) => (dbm >= -60 ? 3 : dbm >= -70 ? 2 : dbm >= -80 ? 1 : 0);

  const pad = (n, w) => String(n).padStart(w, '0');
  const logTime = (ms) => {
    const s = Math.floor(ms / 1000);
    const h = Math.floor(s / 3600);
    const hms = `${pad(Math.floor(s / 60) % 60, 2)}:${pad(s % 60, 2)}`;
    return h > 0 ? `${h}:${hms}` : `${hms}.${pad(ms % 1000, 3)}`;
  };

  // UTC offsets the device accepts: -12:00..+14:00 in 15 minute steps.
  const tzLabel = (m) => {
    if (m === 0) return 'UTC';
    const a = Math.abs(m);
    return `UTC${m < 0 ? '-' : '+'}${pad(Math.floor(a / 60), 2)}:${pad(a % 60, 2)}`;
  };
  const tzOffsets = () => {
    const out = [];
    for (let m = -720; m <= 840; m += 15) out.push([m, tzLabel(m)]);
    return out;
  };

  // The device's local time from its UTC epoch and offset (seconds, minutes).
  // The browser's own time zone plays no part: the shifted instant is
  // printed as if it were UTC.
  const clockText = (epoch, offsetMin, lang, h12) => {
    const d = new Date((epoch + offsetMin * 60) * 1000);
    try {
      return new Intl.DateTimeFormat(lang || undefined, {
        timeZone: 'UTC', weekday: 'short', day: 'numeric', month: 'short', hour: '2-digit', minute: '2-digit',
        hourCycle: h12 ? 'h12' : 'h23',
      }).format(d);
    } catch (e) {
      return d.toISOString().slice(0, 16).replace('T', ' ');
    }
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

  // Accepts an array or {scanning, aps}; strongest first, one row per SSID.
  const scanList = (resp) => {
    const raw = Array.isArray(resp) ? resp : resp && resp.aps;
    const seen = new Set();
    const list = [];
    const rows = Array.isArray(raw) ? raw.slice() : [];
    rows.sort((a, b) => (b.rssi || -127) - (a.rssi || -127));
    for (const r of rows) {
      if (!r || typeof r.ssid !== 'string' || r.ssid === '' || seen.has(r.ssid)) continue;
      seen.add(r.ssid);
      list.push({ ssid: r.ssid, rssi: Number(r.rssi) || -127, secure: !!r.secure });
    }
    return { list: list.slice(0, 20), scanning: !!(resp && resp.scanning) };
  };

  // First view without a session, from /api/hello. 'hold': unclaimed and no
  // setup window open for this visitor, so no form could work.
  const entryView = (hello) => {
    if (hello.setup) return 'setup';
    return hello.admin_set === false && !hello.auth_fault ? 'hold' : 'login';
  };

  // Asks hello every `ms` until the view changes; returns a stop function.
  const watchHold = (getHello, onChange, ms, later = setTimeout, cancel = clearTimeout) => {
    let timer = 0;
    let stopped = false;
    const poll = async () => {
      try {
        const hello = await getHello();
        if (!stopped && entryView(hello) !== 'hold') {
          stopped = true;
          onChange(hello);
        }
      } catch (e) { /* unreachable for now: keep asking */ }
      if (!stopped) timer = later(poll, ms);
    };
    timer = later(poll, ms);
    return () => { stopped = true; cancel(timer); };
  };

  // Hash -> view when signed in. A Map: `#/constructor` is no view.
  const PATHS = new Map([
    ['', 'control'], ['set', 'menu'], ['set/wifi', 'wifi'], ['set/mqtt', 'mqtt'],
    ['set/unit', 'unit'], ['set/env', 'env'], ['set/device', 'device'], ['set/maint', 'maint'],
  ]);
  const viewOf = (hash) => PATHS.get(hash.replace(/^#\/?/, '')) || 'control';

  // The one live event stream. open({up, lost}) returns its close(); probe()
  // resolves false when retrying is pointless; awake() false: hold no stream.
  const liveLink = ({ open, probe, awake, later = setTimeout, cancel = clearTimeout, now = () => performance.now() }) => {
    let on = false;
    let close = null;
    let timer = 0;
    let waiting = false; // a retry is pending, its probe included
    let gen = 0; // bumping it voids old callbacks and retries
    let tries = 0;
    let upAt = null;

    const drop = () => {
      // The server evicts the oldest stream: only a lasting one resets.
      if (upAt !== null && now() - upAt >= 10000) tries = 0;
      upAt = null;
      gen += 1;
      cancel(timer);
      waiting = false;
      const c = close;
      close = null;
      if (c) c();
    };
    const connect = () => {
      drop();
      const mine = gen;
      close = open({
        up: () => { if (mine === gen) upAt = now(); },
        lost: () => { if (mine === gen) { drop(); retry(); } },
      });
    };
    const retry = () => {
      const mine = gen;
      waiting = true;
      timer = later(async () => {
        let go = false;
        try {
          go = await probe();
        } catch (e) {
          if (mine === gen) retry();
          return;
        }
        if (mine !== gen) return;
        waiting = false;
        if (go && awake()) connect();
      }, Math.min(30000, 1000 * 2 ** tries++));
    };
    const refresh = () => {
      if (!on) return;
      if (!awake()) drop();
      else if (!close && !waiting) connect();
    };
    return {
      start: () => { drop(); on = true; tries = 0; refresh(); },
      stop: () => { on = false; drop(); },
      refresh,
    };
  };

  // Asks for scan results until show() says it ended, nine times at most.
  const scanPoll = ({ ask, show, fail, done, later = setTimeout, cancel = clearTimeout }) => {
    let timer = 0;
    let gen = 0;
    const step = async (mine, n) => {
      let more = false;
      try {
        const r = await ask();
        if (mine !== gen) return;
        more = show(r) && n < 8;
      } catch (e) {
        if (mine !== gen) return;
        fail(e);
      }
      if (more) timer = later(() => step(mine, n + 1), 2000);
      else done();
    };
    const stop = () => { gen += 1; cancel(timer); };
    return { start: () => { stop(); step(gen, 0); }, stop };
  };

  // One reload wait, however many things announce the restart; a later
  // caller can still say that it was an OTA.
  const rebootWait = (run) => {
    let job = null;
    return (key, ota, quick) => {
      if (job) { job.ota = job.ota || !!ota; return; }
      job = { key, ota: !!ota, quick: !!quick };
      run(job);
    };
  };

  // Tab to focus after `key` in a tab list of `n` tabs, or null. The arrows
  // follow the visual row, so they swap in a right-to-left page.
  const tabKey = (n, i, key, rtl) => {
    if (key === 'Home') return 0;
    if (key === 'End') return n - 1;
    if (key === (rtl ? 'ArrowLeft' : 'ArrowRight')) return (i + 1) % n;
    if (key === (rtl ? 'ArrowRight' : 'ArrowLeft')) return (i + n - 1) % n;
    return null;
  };

  return {
    utf8len, hostnameCheck, ssidCheck, pskCheck, adminPwCheck, topicCheck,
    numCheck, demandCross, demandState, iaqBand, rssiLevel, logTime, scanList,
    tzOffsets, clockText, monthNames, tabKey,
    entryView, watchHold, viewOf, liveLink, scanPoll, rebootWait,
  };
})();
//#node-only
if (typeof module !== 'undefined') module.exports = E4MUtil;
