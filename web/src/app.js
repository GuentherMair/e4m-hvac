// SPA. All DOM comes from createElement/textContent (security.md).
const D = document;
const $ = (id) => D.getElementById(id);
const TBL = JSON.parse($('i18n').textContent);
const LANG = D.documentElement.lang || 'en';
const T = E4MTemp;
const U = E4MUtil;

const t = (k, ...a) => {
  const s = TBL[k] === undefined ? k : TBL[k];
  return s.replace(/\{(\d)\}/g, (m, i) => (a[i] === undefined ? m : a[i]));
};

const nfc = {};
const num = (v, d = 0) => {
  if (!nfc[d]) {
    try {
      nfc[d] = new Intl.NumberFormat(LANG, { minimumFractionDigits: d, maximumFractionDigits: d });
    } catch (e) {
      nfc[d] = new Intl.NumberFormat('en', { minimumFractionDigits: d, maximumFractionDigits: d });
    }
  }
  return nfc[d].format(v);
};
const unitSym = (f) => (f ? '°F' : '°C');

// ---- DOM helpers --------------------------------------------------------

const SVG = 'http://www.w3.org/2000/svg';

const h = (tag, a, ...kids) => {
  const e = D.createElement(tag);
  if (a) {
    for (const k of Object.keys(a)) {
      const v = a[k];
      if (v === undefined || v === null || v === false) continue;
      if (k === 'text') e.textContent = v;
      else if (k.slice(0, 2) === 'on') e.addEventListener(k.slice(2), v);
      else e.setAttribute(k, v === true ? '' : v);
    }
  }
  for (const c of kids.flat()) if (c !== undefined && c !== null && c !== false) e.append(c);
  return e;
};

const ic = (name, cls) => {
  const s = D.createElementNS(SVG, 'svg');
  s.setAttribute('class', cls ? 'i ' + cls : 'i');
  s.setAttribute('aria-hidden', 'true');
  const u = D.createElementNS(SVG, 'use');
  u.setAttribute('href', '#i-' + name);
  s.append(u);
  return s;
};

const btn = (icon, label, onclick, cls) =>
  h('button', { type: 'button', class: 'btn ' + (cls || ''), 'aria-label': label, title: label, onclick }, ic(icon));

const errText = (e) => {
  if (e.code === 'locked') return t('err.locked', e.retry || '?');
  const k = 'err.' + e.code;
  return TBL[k] === undefined ? t('err.unknown') : t(k);
};

let toastTimer = 0;
const toast = (msg, bad) => {
  const n = $('toast');
  n.textContent = msg;
  n.className = bad ? 'toast show bad' : 'toast show';
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { n.className = 'toast'; }, 3500);
};

// ---- API ----------------------------------------------------------------

class ApiError extends Error {
  constructor(status, code, field, retry) {
    super(code);
    this.status = status;
    this.code = code;
    this.field = field;
    this.retry = retry;
  }
}

const api = async (method, path, body, o = {}) => {
  const ctl = new AbortController();
  const timer = setTimeout(() => ctl.abort(), o.timeout || 8000);
  const init = { method, credentials: 'same-origin', cache: 'no-store', signal: ctl.signal, headers: {} };
  if (method !== 'GET') {
    init.headers['X-E4M'] = '1';
    init.headers['Content-Type'] = 'application/json';
    init.body = JSON.stringify(body === undefined ? {} : body);
  }
  try {
    const r = await fetch(path, init);
    let data = null;
    if (r.status !== 204) {
      const txt = await r.text();
      try { data = txt ? JSON.parse(txt) : null; } catch (e) { data = null; }
    }
    if (r.ok) return data;
    const err = new ApiError(r.status, (data && data.error) || 'internal', data && data.field,
      Number(r.headers.get('Retry-After')) || 0);
    if (r.status === 401 && !o.quiet) authLost();
    throw err;
  } catch (e) {
    throw e instanceof ApiError ? e : new ApiError(0, 'net');
  } finally {
    clearTimeout(timer);
  }
};

// ---- State --------------------------------------------------------------

const S = {
  mode: 'boot', hello: null, st: null, live: false, drops: 0, uploading: false,
  pend: {}, bad: {}, results: new Map(), logs: [], lastLog: 0,
  ota: { state: 'idle', percent: 0 },
};
let cur = null;
let pending = 0;

// Timer batching, not requestAnimationFrame: hidden tabs must stay current.
const upd = () => {
  if (pending) return;
  pending = setTimeout(() => {
    pending = 0;
    if (cur && cur.upd) cur.upd();
    paintClock();
  }, 0);
};

const hv = () => (S.st && S.st.hvac) || {};
const disF = () => !!(S.st && S.st.limits && S.st.limits.display_f);
const view = (f) => (S.pend[f] ? S.pend[f].v : hv()[f]);
const degText = (v) => num(T.readingShown(v, disF()), 1) + unitSym(disF());

// Text key for why the device does not count humidity for `ventilate` now;
// null while it does, or when the device does not say.
const rhNote = (st) => {
  const v = st.env && st.env.vent_rh;
  return v && v !== 'active' && TBL['env.gate.' + v] !== undefined ? 'env.gate.' + v : null;
};

// ---- Commands -----------------------------------------------------------

const clearOk = () => {
  for (const k of Object.keys(S.pend)) if (S.pend[k].ok) delete S.pend[k];
};

const fail = (field, p, code) => {
  if (S.pend[field] !== p) return;
  clearTimeout(p.t);
  clearTimeout(p.timer);
  delete S.pend[field];
  clearTimeout(S.bad[field]);
  S.bad[field] = setTimeout(() => { delete S.bad[field]; upd(); }, 1500);
  toast(errText({ code }), true);
  upd();
};

const done = (field, p) => {
  clearTimeout(p.t);
  p.ok = true;
  p.id = 0;
  setTimeout(() => {
    if (S.pend[field] === p) { delete S.pend[field]; upd(); }
  }, 2000);
  upd();
};

const send = (field, value) => {
  if (!hv().link) return;
  const old = S.pend[field];
  if (old) { clearTimeout(old.timer); clearTimeout(old.t); }
  const p = { v: value, id: 0, ok: false, t: 0, timer: 0 };
  S.pend[field] = p;
  const drops = S.drops;
  const fire = async () => {
    p.timer = 0;
    try {
      const r = await api('POST', '/api/hvac', { [field]: value });
      if (S.pend[field] !== p) return;
      p.id = r.id;
      const early = S.results.get(r.id);
      if (early) {
        S.results.delete(r.id);
        if (early.ok) done(field, p); else fail(field, p, early.error || 'failed');
      } else {
        p.t = setTimeout(() => {
          // A stream closed meanwhile (hidden tab) may have lost the result.
          if (S.drops === drops) fail(field, p, 'timeout');
          else if (S.pend[field] === p) { delete S.pend[field]; upd(); }
          refreshState();
        }, 10000);
      }
    } catch (e) {
      fail(field, p, e.code);
    }
  };
  if (field === 'setpoint') p.timer = setTimeout(fire, 350);
  else fire();
  upd();
};

const onCmd = (ev) => {
  const f = Object.keys(S.pend).find((k) => ev.id && S.pend[k].id === ev.id);
  if (f === undefined) {
    S.results.set(ev.id, ev);
    if (S.results.size > 16) S.results.delete(S.results.keys().next().value);
    return;
  }
  if (ev.ok) done(f, S.pend[f]); else fail(f, S.pend[f], ev.error || 'failed');
};

const refreshState = async () => {
  try {
    S.st = await api('GET', '/api/state');
    upd();
  } catch (e) { /* the live stream reports link trouble */ }
};

// ---- Logs ---------------------------------------------------------------

const addLog = (l) => {
  if (!l || typeof l.n !== 'number') return;
  if (l.n < S.lastLog) { S.logs.length = 0; S.lastLog = 0; }
  if (l.n <= S.lastLog) return;
  S.lastLog = l.n;
  S.logs.push(l);
  if (S.logs.length > 300) S.logs.shift();
  if (cur && cur.log) cur.log(l);
};

const loadLog = async () => {
  try {
    const r = await api('GET', '/api/log?since=' + S.lastLog);
    for (const l of (r && r.lines) || []) addLog(l);
  } catch (e) { /* the console just stays as it is */ }
};

// ---- Live stream --------------------------------------------------------

const setLive = (v) => {
  if (S.live !== v) { S.live = v; upd(); }
};

const handlers = {
  state: (d) => {
    S.st = d;
    clearOk();
    setLive(true);
    if (cur && cur.name === 'maint') loadLog();
  },
  hvac: (d) => { if (S.st) { S.st.hvac = Object.assign({}, S.st.hvac, d); clearOk(); } },
  env: (d) => { if (S.st) S.st.env = d; },
  net: (d) => { if (S.st) S.st.net = d; },
  cmd: onCmd,
  ota: (d) => {
    S.ota = d;
    if (d.state === 'done' && S.mode === 'ready') reconnect('mnt.rebooting', true);
  },
  // Last frame before a planned restart: same overlay, polls hello afterwards.
  reboot: () => {
    if (S.mode === 'ready') reconnect('mnt.rebooting', !!S.ota && S.ota.state === 'done');
  },
  log: addLog,
  ping: () => {},
};

const openStream = (on) => {
  const e = new EventSource('/api/events');
  let watch = 0;
  const arm = () => {
    clearTimeout(watch);
    watch = setTimeout(on.lost, 40000);
  };
  e.addEventListener('open', () => { on.up(); arm(); });
  Object.keys(handlers).forEach((name) => {
    e.addEventListener(name, (ev) => {
      arm();
      let d = null;
      try { d = JSON.parse(ev.data); } catch (err) { return; }
      handlers[name](d);
      upd();
    });
  });
  e.onerror = on.lost;
  return () => {
    clearTimeout(watch);
    e.close();
    S.drops += 1;
    setLive(false);
  };
};

// A hidden tab frees its stream (the device has three), except while it
// uploads firmware. EventSource gives no status on failure: ask hello first.
const live = U.liveLink({
  open: openStream,
  probe: async () => {
    S.hello = await api('GET', '/api/hello', undefined, { quiet: true, timeout: 4000 });
    if (!S.hello.auth_required) return true;
    authLost();
    return false;
  },
  awake: () => !D.hidden || S.uploading,
});

// ---- Clock --------------------------------------------------------------

// The line under every signed-in page: the device's date and time, ticking on
// between state updates, and its firmware version. It lives outside the views.
let anchor = null;
const paintClock = () => {
  const row = $('now');
  const sys = S.mode === 'ready' && S.st && S.st.sys;
  row.hidden = !sys;
  if (!sys) return;
  const [when, ver] = row.children;
  const put = (e, text) => { if (e.textContent !== text) e.textContent = text; };
  put(ver, sys.fw ? 'v' + sys.fw : '');
  const tm = sys.time;
  const known = !!tm && typeof tm.epoch === 'number' && typeof tm.offset_min === 'number';
  when.hidden = !known;  // until the device has the time
  if (!known) return;
  if (!anchor || anchor.src !== tm) anchor = { src: tm, at: performance.now() };
  const s = tm.epoch + Math.floor((performance.now() - anchor.at) / 1000);
  put(when.lastChild, U.clockText(s, tm.offset_min, LANG, !!tm.clock_12h));
};

// ---- Navigation ---------------------------------------------------------

const VIEWS = {};
const go = (p) => { location.hash = '#/' + p; };

const render = () => {
  if (cur && cur.off) cur.off();
  cur = null;
  const main = $('main');
  main.textContent = '';
  $('bar').textContent = '';
  const name = S.mode === 'ready' ? U.viewOf(location.hash) : S.mode;
  const v = VIEWS[name];
  if (!v) return;
  cur = Object.assign({ name }, v(main));
  main.setAttribute('data-view', name);
  window.scrollTo(0, 0);
  if (cur.upd) cur.upd();
  paintClock();
};

// A page with a way `back` is below home and gets a home button, top right.
// The pages before login pass null and get neither.
const setBar = (key, back) => {
  const bar = $('bar');
  bar.textContent = '';
  const below = back !== null;
  if (below) bar.append(btn('back', t('c.back'), () => go(back), 'ghost flip'));
  bar.append(h('h1', { text: key ? t(key) : '' }), h('span', { class: 'grow' }));
  if (below) bar.append(btn('home', t('nav.home'), () => go(''), 'ghost'));
};

const authLost = () => {
  if (S.mode === 'login' || S.mode === 'hold') return;
  live.stop();
  S.pend = {};
  // Unclaimed meanwhile (factory reset): a login form would lead nowhere.
  S.mode = S.hello.admin_set === false ? U.entryView(S.hello) : 'login';
  render();
  toast(t('login.expired'), true);
};

const logout = async () => {
  try { await api('POST', '/api/logout', {}, { quiet: true }); } catch (e) { /* signed out anyway */ }
  live.stop();
  S.mode = 'login';
  render();
};

// Full-screen wait after reboot/reset/OTA: polls hello, then reloads.
const reconnect = U.rebootWait((job) => {
  const { key, quick } = job;
  live.stop();
  const o = $('ovl');
  o.textContent = '';
  o.hidden = false;
  const oldFw = S.hello && S.hello.fw;
  const t0 = Date.now();
  let down = !!quick;
  const again = h('button', { type: 'button', class: 'btn primary', hidden: true, onclick: () => location.reload() }, t('c.reload'));
  o.append(h('div', { class: 'ovl-in', role: 'alert' }, ic('spin', 'spin'), h('p', { text: t(key) }), again));
  setTimeout(() => { again.hidden = false; }, 20000);
  const poll = async () => {
    try {
      const r = await api('GET', '/api/hello', undefined, { quiet: true, timeout: 2500 });
      if (down || Date.now() - t0 > 7000) {
        if (job.ota) {
          const same = r.fw === oldFw;
          try {
            sessionStorage.setItem('e4m.msg', JSON.stringify([same ? 'ota.same' : 'ota.done', r.fw, same]));
          } catch (e) { /* the notice is optional */ }
        }
        location.reload();
        return;
      }
    } catch (e) { down = true; }
    setTimeout(poll, 1200);
  };
  setTimeout(poll, 1500);
});

// ---- Shared widgets -----------------------------------------------------

const chip = (icon, label) => {
  const n = h('small');
  const e = h('span', { class: 'chip off', role: 'img', 'aria-label': label, title: label }, ic(icon), n);
  return {
    e,
    set: (st, txt, tip) => {
      e.className = 'chip ' + st;
      n.textContent = txt || '';
      const l = tip ? label + ' ' + tip : label;
      e.setAttribute('aria-label', l);
      e.title = l;
    },
  };
};

const seg = (cls, label, opts, onpick) => {
  const bs = opts.map((o) => h('button', {
    type: 'button', class: 'opt', 'aria-label': o.label, title: o.label, 'data-v': o.v,
    onclick: () => onpick(o.v),
  }, o.icon ? ic(o.icon) : h('span', { text: o.text })));
  return { el: h('div', { class: 'row ' + cls, role: 'group', 'aria-label': label }, bs), bs, opts };
};

const markSeg = (s, val, pend) => {
  s.bs.forEach((b, i) => {
    const on = s.opts[i].v === val;
    b.setAttribute('aria-pressed', on ? 'true' : 'false');
    b.className = 'opt' + (on ? ' on' : '') + (on && pend ? ' pend' : '');
  });
};

// ---- Control view -------------------------------------------------------

const MODES = ['auto', 'cool', 'dry', 'fan', 'heat'];
const FANS = ['auto', 'quiet', '1', '2', '3', '4'];
const VANES = ['auto', '1', '2', '3', '4', '5', 'swing'];
const WIDES = ['ll', 'l', 'c', 'r', 'rr', 'split', 'swing'];
const FAN_IC = { auto: 'auto', quiet: 'quiet', 1: 'lvl1', 2: 'lvl2', 3: 'lvl3', 4: 'lvl4' };
const VANE_IC = { auto: 'auto', 1: 'v1', 2: 'v2', 3: 'v3', 4: 'v4', 5: 'v5', swing: 'swing-v' };
const WIDE_IC = { ll: 'wv-ll', l: 'wv-l', c: 'wv-c', r: 'wv-r', rr: 'wv-rr', split: 'wv-split', swing: 'swing-h' };

const ENV_TILES = [
  ['temperature', 'temp', 'env.temperature', (v) => num(T.readingShown(v, disF()), 1) + unitSym(disF())],
  ['outdoor', 'outdoor', 'env.outdoor', (v) => num(T.readingShown(v, disF()), 1) + unitSym(disF())],
  ['humidity', 'humidity', 'env.humidity', (v) => num(v, 1) + '%'],
  ['pressure', 'pressure', 'env.pressure', (v) => num(v, 1) + ' hPa'],
  ['dew_point', 'dew', 'env.dew_point', (v) => num(T.readingShown(v, disF()), 1) + unitSym(disF())],
  ['abs_humidity', 'humidity', 'env.abs_humidity', (v) => num(v, 1) + ' g/m³'],
  ['iaq', 'air', 'env.iaq', (v) => num(v)],
  ['gas_kohm', 'gas', 'env.gas_kohm', (v) => num(v, 1) + ' kΩ'],
];

// Demand flags in the env state: [field, icon, name, meaning].
const DEMAND = [
  ['ventilate', 'ventilate', 'env.ventilate', 'env.tip.ventilate'],
  ['humidify', 'humidify', 'env.humidify', 'env.tip.humidify'],
];

VIEWS.control = (main) => {
  const bar = $('bar');
  const cHvac = chip('ac', t('ctl.hvac'));
  const cMqtt = chip('mqtt', t('ctl.mqtt'));
  const cWifi = chip('wifi', t('ctl.wifi'));
  // Settings keeps the corner, where the other pages have their home button:
  // a second tap there must not sign out.
  bar.append(
    h('span', { class: 'name', text: (S.hello && S.hello.name) || '' }),
    cHvac.e, cMqtt.e, cWifi.e,
    btn('logout', t('nav.logout'), logout, 'ghost'), btn('settings', t('nav.set'), () => go('set'), 'ghost'),
  );

  const banner = h('div', { class: 'banner', role: 'status', hidden: true }, ic('warning'), h('span'));
  const power = h('button', {
    type: 'button', class: 'power', 'aria-label': t('ctl.power'), title: t('ctl.power'),
    onclick: () => send('power', view('power') === 'on' ? 'off' : 'on'),
  }, ic('power'));

  const bump = (dir) => {
    const l = S.st.limits;
    const c = view('setpoint');
    if (typeof c !== 'number') return;
    const n = T.stepC(c, dir, l.step || 1, l.min, l.max);
    if (n !== c) send('setpoint', n);
  };
  const minus = btn('minus', t('ctl.down'), () => bump(-1), 'round');
  const plus = btn('plus', t('ctl.up'), () => bump(1), 'round');
  const big = h('output', { class: 'big', 'aria-label': t('ctl.sp') });
  const unit = h('span', { class: 'u' });
  const roomV = h('b');
  const room = h('span', { class: 'room', title: t('ctl.room') }, ic('temp'), roomV);
  const op = h('span', { class: 'op', title: t('ctl.op'), hidden: true });
  const remote = h('span', { class: 'tag', text: t('ctl.remote'), hidden: true });

  const rows = [
    ['mode', MODES, (k) => k, 'mode.', 'modes'],
    ['fan', FANS, (k) => FAN_IC[k], 'fan.', ''],
    ['vane', VANES, (k) => VANE_IC[k], 'vane.', ''],
    ['wide_vane', WIDES, (k) => WIDE_IC[k], 'wv.', 'wide'],
  ].map(([field, toks, icOf, pre, cls]) => {
    const s = seg(cls, t('ctl.' + field), toks.map((k) => ({ v: k, icon: icOf(k), label: t(pre + k) })), (v) => send(field, v));
    s.field = field;
    return s;
  });

  const tiles = ENV_TILES.map(([k, icon, key, fmt]) => {
    const v = h('b');
    const extra = k === 'iaq' ? [h('span', { class: 'acc' }, [0, 1, 2].map(() => h('i')))] : [];
    const el = h('div', { class: 'ev', role: 'group', 'aria-label': t(key), title: t(key), hidden: true }, ic(icon), v, extra);
    return { k, fmt, el, v, acc: extra[0] };
  });
  const demand = DEMAND.map(([k, icon, key, tip]) =>
    ({ k, key, tip, el: h('span', { role: 'img', hidden: true }, ic(icon)) }));
  const demandRow = h('div', { class: 'dems', hidden: true }, demand.map((x) => x.el));
  const envCard = h('section', { class: 'card env', hidden: true }, tiles.map((x) => x.el), demandRow);

  main.append(
    banner,
    h('section', { class: 'card hero' },
      power,
      h('div', { class: 'sp' }, minus, h('div', { class: 'spv' }, big, unit), plus),
      h('div', { class: 'sub' }, room, op, remote)),
    h('section', { class: 'card rows' }, rows.map((r) => r.el)),
    envCard,
  );

  return {
    upd: () => {
      const st = S.st;
      if (!st) return;
      const hvac = st.hvac || {};
      const lim = st.limits || { min: 16, max: 31, step: 1, heat: true };
      const f = disF();
      const link = !!hvac.link;
      const stale = !S.live || !link || !!hvac.stale;
      main.classList.toggle('stale', stale);
      banner.hidden = !stale;
      banner.lastChild.textContent = !S.live ? t('ctl.offline') : !link ? t('ctl.nolink') : t('ctl.stale');
      main.setAttribute('data-mode', String(view('mode')));
      main.setAttribute('data-power', String(view('power')));

      const pp = S.pend.power;
      power.setAttribute('aria-pressed', view('power') === 'on' ? 'true' : 'false');
      power.className = 'power' + (pp && !pp.ok ? ' pend' : '') + (S.bad.power ? ' bad' : '');
      power.disabled = !link;

      const sp = view('setpoint');
      if (typeof sp === 'number') {
        const s = T.setpointShown(sp, f, lim.step || 1);
        big.textContent = num(s.value, s.decimals);
      } else {
        big.textContent = '--';
      }
      unit.textContent = unitSym(f);
      big.className = 'big' + (S.pend.setpoint && !S.pend.setpoint.ok ? ' pend' : '') + (S.bad.setpoint ? ' bad' : '');
      minus.disabled = !link || typeof sp !== 'number' || sp <= lim.min;
      plus.disabled = !link || typeof sp !== 'number' || sp >= lim.max;

      roomV.textContent = typeof hvac.room_temp === 'number' ? num(T.readingShown(hvac.room_temp, f), 1) + unitSym(f) : '--';
      op.hidden = !hvac.operating;
      op.replaceChildren(ic(String(hvac.mode) === 'heat' ? 'heat' : 'cool'));
      remote.hidden = !hvac.remote_active;

      for (const r of rows) {
        const val = String(view(r.field));
        markSeg(r, val, S.pend[r.field] && !S.pend[r.field].ok);
        r.el.classList.toggle('bad', !!S.bad[r.field]);
        r.bs.forEach((b) => {
          b.disabled = !link;
          if (r.field === 'mode' && b.getAttribute('data-v') === 'heat') {
            b.hidden = !lim.heat && val !== 'heat';
            b.disabled = b.disabled || !lim.heat;
          }
        });
      }

      const env = st.env;
      envCard.hidden = !(env && env.present);
      const v = (env && env.valid) || {};
      for (const x of tiles) {
        const val = env && env[x.k];
        const show = typeof val === 'number';
        x.el.hidden = !show;
        if (!show) continue;
        x.v.textContent = x.fmt(val);
        if (x.k === 'iaq') {
          x.el.className = 'ev q' + U.iaqBand(val) + (v.iaq ? '' : ' dim');
          x.el.title = t('env.iaq') + ': ' + t('iaq.' + U.iaqBand(val));
          const a = typeof env.iaq_accuracy === 'number' ? env.iaq_accuracy : 0;
          x.acc.title = t('env.acc', a);
          Array.prototype.forEach.call(x.acc.children, (d, i) => { d.className = i < a ? 'on' : ''; });
        } else {
          x.el.className = 'ev' + (v.climate === false ? ' dim' : '');
        }
      }

      let anyDemand = false;
      for (const x of demand) {
        const s = U.demandState(env && env[x.k]);
        x.el.hidden = !s;
        if (!s) continue;
        anyDemand = true;
        const label = t(x.key) + ': ' + t(s === 'on' ? 'env.need' : 'env.noneed');
        x.el.className = 'dem ' + s;
        x.el.setAttribute('aria-label', label);
        x.el.title = label + '\n' + t(x.tip);
      }
      demandRow.hidden = !anyDemand;

      cHvac.set(link ? (hvac.stale ? 'warn' : 'ok') : 'bad', '', t(link ? 'st.up' : 'st.down'));
      const net = st.net || {};
      cMqtt.set(net.mqtt ? 'ok' : 'off', '', t(net.mqtt ? 'st.up' : 'st.down'));
      if (typeof net.rssi === 'number') {
        const lv = U.rssiLevel(net.rssi);
        cWifi.set(lv >= 2 ? 'ok' : lv === 1 ? 'warn' : 'bad', num(net.rssi), num(net.rssi) + ' dBm');
      } else {
        cWifi.set(net.ap ? 'warn' : 'off', '', t('st.down'));
      }
    },
  };
};

// ---- Menu ---------------------------------------------------------------

VIEWS.menu = (main) => {
  setBar('nav.set', '');
  const items = [['wifi', 'wifi', 'nav.wifi'], ['mqtt', 'mqtt', 'nav.mqtt'], ['unit', 'temp', 'nav.unit']];
  if (S.st && S.st.env && S.st.env.present) items.push(['env', 'air', 'nav.env']);
  items.push(['device', 'chip', 'nav.device'], ['maint', 'upload', 'nav.maint']);
  main.append(h('nav', { class: 'tiles' }, items.map(([p, icon, key]) =>
    h('a', { class: 'tile', href: '#/set/' + p, 'aria-label': t(key), title: t(key) }, ic(icon), h('span', { text: t(key) })))));
  return {};
};

// ---- Config forms -------------------------------------------------------

const lenCheck = (max) => (s) => (U.utf8len(s) > max ? 'length' : null);
const numDef = (k, icon, l, min, max, o) => Object.assign({ k, ty: 'num', ic: icon, l, min, max }, o);

const DEFS = {
  wifi: [
    { k: 'ssid', ty: 'text', ic: 'wifi', l: 'set.net.ssid', max: 32, chk: U.ssidCheck },
    { k: 'psk', ty: 'secret', ic: 'lock', l: 'set.net.psk', max: 64, chk: U.pskCheck },
  ],
  device: [
    { k: 'hostname', ty: 'text', ic: 'chip', l: 'set.net.hostname', max: 32, chk: U.hostnameCheck },
    { k: 'ntp_server', ty: 'text', ic: 'clock', l: 'set.net.ntp', max: 64, chk: lenCheck(64) },
    { k: 'tz_offset_min', ty: 'select', ic: 'clock', l: 'set.net.tz', opts: () => U.tzOffsets() },
    {
      k: 'tz_dst', ty: 'select', ic: 'clock', l: 'set.net.dst',
      opts: () => [['none', t('c.none')], ['eu', 'EU'], ['us', 'US'], ['au', 'AU'], ['nz', 'NZ']],
    },
    { k: 'clock_12h', ty: 'seg', ic: 'clock', l: 'set.net.clock_12h', opts: [[true, '12h'], [false, '24h']] },
    { k: 'public_state', ty: 'bool', ic: 'lock', l: 'set.net.public_state' },
    { k: 'public_state_note', ty: 'note', ic: 'warning', text: 'set.net.public_state_note', show: (g) => g('public_state') },
  ],
  mqtt: [
    { k: 'host', ty: 'text', ic: 'mqtt', l: 'set.mqtt.host', max: 64, chk: lenCheck(64) },
    numDef('port', 'plug', 'set.mqtt.port', 1, 65535, { whole: true }),
    { k: 'user', ty: 'text', ic: 'user', l: 'set.mqtt.user', max: 64, chk: lenCheck(64) },
    { k: 'password', ty: 'secret', ic: 'lock', l: 'set.mqtt.password', max: 64, chk: lenCheck(64) },
    { k: 'base_topic', ty: 'text', ic: 'log', l: 'set.mqtt.base_topic', max: 64, chk: (s) => U.topicCheck(s, 64) },
    { k: 'discovery', ty: 'bool', ic: 'search', l: 'set.mqtt.discovery' },
    { k: 'discovery_prefix', ty: 'text', ic: 'log', l: 'set.mqtt.discovery_prefix', max: 32, chk: (s) => U.topicCheck(s, 32) },
    numDef('env_interval_s', 'clock', 'set.mqtt.env_interval_s', 10, 300, { whole: true }),
  ],
  unit: [
    { k: 'display_f', ty: 'seg', ic: 'temp', l: 'set.unit.display_f', opts: [[false, '°C'], [true, '°F']] },
    numDef('min_c', 'cool', 'set.unit.min_c', 16, 31, { whole: true }),
    numDef('max_c', 'heat', 'set.unit.max_c', 16, 31, { whole: true }),
    { k: 'step', ty: 'seg', ic: 'plus', l: 'set.unit.step', opts: [[1, '1'], [0.5, '0.5']] },
    { k: 'heat_supported', ty: 'bool', ic: 'heat', l: 'set.unit.heat_supported' },
    { k: 'led_enabled', ty: 'bool', ic: 'led', l: 'set.unit.led_enabled' },
    numDef('remote_temp_timeout_s', 'clock', 'set.unit.remote_temp_timeout_s', 30, 3600, { whole: true }),
  ],
  env: [
    numDef('temp_offset_c', 'temp', 'set.env.temp_offset_c', -10, 10, { tenths: true, step: '0.1' }),
    numDef('altitude_m', 'pressure', 'set.env.altitude_m', -500, 5000, { whole: true }),
    numDef('demand_dwell_s', 'clock', 'set.env.demand_dwell_s', 0, 3600, { whole: true, tip: 'env.tip.hold' }),
    { ty: 'head', ic: 'ventilate', l: 'env.ventilate', tip: 'env.tip.ventilate' },
    numDef('vent_iaq_on', 'air', 'set.env.vent_iaq_on', 50, 400, { whole: true }),
    numDef('vent_iaq_off', 'air', 'set.env.vent_iaq_off', 25, 350, { whole: true }),
    { k: 'vent_rh_note', ty: 'note', ic: 'warning', of: rhNote },
    numDef('vent_rh_on', 'humidity', 'set.env.vent_rh_on', 50, 90, { whole: true, dim: rhNote }),
    numDef('vent_rh_off', 'humidity', 'set.env.vent_rh_off', 40, 85, { whole: true, dim: rhNote }),
    { ty: 'head', ic: 'humidify', l: 'env.humidify', tip: 'env.tip.humidify' },
    numDef('humid_rh_on', 'humidity', 'set.env.humid_rh_on', 15, 50, { whole: true }),
    numDef('humid_rh_off', 'humidity', 'set.env.humid_rh_off', 20, 60, { whole: true }),
    { ty: 'head', ic: 'outdoor', l: 'env.outdoor', tip: 'env.tip.outdoor' },
    {
      k: 'out_now', ty: 'live', ic: 'outdoor', l: 'set.env.out_now', of: (st) => st.env && st.env.outdoor,
      fmt: degText, show: (g) => g('out_src') !== 'none',
    },
    {
      k: 'out_src', ty: 'seg', ic: 'outdoor', l: 'set.env.out_src',
      opts: () => [['none', t('c.none')], ['mqtt', 'MQTT'], ['rest', 'REST']],
    },
    { k: 'out_topic', ty: 'text', ic: 'log', l: 'set.env.out_topic', max: 64, chk: lenCheck(64), show: (g) => g('out_src') === 'mqtt' },
    { k: 'out_url', ty: 'text', ic: 'plug', l: 'set.env.out_url', max: 192, chk: lenCheck(192), show: (g) => g('out_src') === 'rest' },
    { k: 'out_path', ty: 'text', ic: 'log', l: 'set.env.out_path', max: 32, chk: lenCheck(32), show: (g) => g('out_src') !== 'none' },
    numDef('out_poll_min', 'clock', 'set.env.out_poll_min', 1, 1440, { whole: true, show: (g) => g('out_src') === 'rest' }),
    numDef('out_max_age_min', 'clock', 'set.env.out_max_age_min', 0, 1440, { whole: true, show: (g) => g('out_src') !== 'none' }),
    numDef('wall_factor_pct', 'temp', 'set.env.wall_factor_pct', 50, 95, { whole: true, show: (g) => g('out_src') !== 'none' }),
    { k: 'season_on', ty: 'bool', ic: 'heat', l: 'set.env.season_on', show: (g) => g('out_src') === 'none' },
    {
      k: 'winter_from', ty: 'select', ic: 'clock', l: 'set.env.winter_from', opts: () => U.monthNames(LANG),
      show: (g) => g('out_src') === 'none' && g('season_on'),
    },
    {
      k: 'winter_to', ty: 'select', ic: 'clock', l: 'set.env.winter_to', opts: () => U.monthNames(LANG),
      show: (g) => g('out_src') === 'none' && g('season_on'),
    },
  ],
};

const errT = (code) => (TBL['err.' + code] === undefined ? t('err.unknown') : t('err.' + code));

const mkField = (d) => {
  const err = h('small', { class: 'ferr', role: 'alert' });
  const label = t(d.l);
  const head = h('span', { class: 'ft', title: d.tip && t(d.tip) }, ic(d.ic), h('span', { text: label }));
  const wrap = (...c) => h('div', { class: 'fld' }, head, c, err);
  const f = { d, err: (code) => { err.textContent = code ? errT(code) : ''; } };
  const changed = () => { if (f.on) f.on(); };
  let box = null;

  if (d.ty === 'text' || d.ty === 'num' || d.ty === 'secret') {
    const input = h('input', {
      type: d.ty === 'num' ? 'number' : d.ty === 'secret' ? 'password' : 'text', name: d.k, 'aria-label': label,
      maxlength: d.ty === 'num' ? null : d.max, min: d.ty === 'num' ? d.min : null, max: d.ty === 'num' ? d.max : null,
      step: d.step || (d.ty === 'num' ? '1' : null), inputmode: d.ty === 'num' && d.whole ? 'numeric' : null,
      autocomplete: d.ty === 'secret' ? 'new-password' : 'off', autocapitalize: 'off', spellcheck: 'false',
    });
    f.input = input;
    if (d.ty === 'secret') {
      let cleared = false;
      const isSet = h('span', { class: 'tag', text: t('set.isset'), hidden: true });
      const clr = btn('trash', t('c.clear'), () => {
        cleared = !cleared;
        clr.setAttribute('aria-pressed', String(cleared));
        input.value = '';
        input.disabled = cleared;
      }, 'ghost');
      clr.hidden = true;
      box = wrap(h('div', { class: 'in' }, input, isSet, clr));
      f.set = (v) => {
        cleared = false;
        input.value = '';
        input.disabled = false;
        clr.setAttribute('aria-pressed', 'false');
        isSet.hidden = clr.hidden = !v[d.k + '_set'];
      };
      f.patch = () => {
        if (input.value !== '') {
          const c = d.chk ? d.chk(input.value) : null;
          return c ? { code: c } : { p: { [d.k]: input.value } };
        }
        return cleared ? { p: { ['clear_' + d.k]: true } } : undefined;
      };
    } else if (d.ty === 'num') {
      box = wrap(input);
      f.set = (v) => { input.value = v[d.k]; };
      input.addEventListener('input', changed);
      f.val = () => input.valueAsNumber;
      f.patch = (v) => {
        const n = input.valueAsNumber;
        if (n === v[d.k]) return undefined;
        const c = U.numCheck(n, d.min, d.max, d.whole, d.tenths);
        return c ? { code: c } : { p: { [d.k]: n } };
      };
    } else {
      box = wrap(input);
      f.set = (v) => { input.value = v[d.k] === undefined ? '' : v[d.k]; };
      f.val = () => input.value;
      f.patch = (v) => {
        if (input.value === v[d.k]) return undefined;
        const c = d.chk ? d.chk(input.value) : null;
        return c ? { code: c } : { p: { [d.k]: input.value } };
      };
    }
  } else if (d.ty === 'bool') {
    let on = false;
    const sw = h('button', {
      type: 'button', class: 'sw', role: 'switch', 'aria-label': label,
      onclick: () => { on = !on; sw.setAttribute('aria-checked', String(on)); changed(); },
    }, h('i'));
    box = h('div', { class: 'fld' }, h('div', { class: 'sw-row' }, head, sw), err);
    f.set = (v) => { on = !!v[d.k]; sw.setAttribute('aria-checked', String(on)); };
    f.val = () => on;
    f.patch = (v) => (on === !!v[d.k] ? undefined : { p: { [d.k]: on } });
  } else if (d.ty === 'select') {
    const opts = d.opts();
    const byText = new Map(opts.map(([v]) => [String(v), v]));
    let val = null;
    const sel = h('select', { name: d.k, 'aria-label': label },
      opts.map(([v, text]) => h('option', { value: String(v), text })));
    sel.addEventListener('change', () => { val = byText.get(sel.value); changed(); });
    box = wrap(sel);
    f.set = (v) => { val = v[d.k]; sel.value = String(val); };
    f.val = () => val;
    f.patch = (v) => (val === v[d.k] ? undefined : { p: { [d.k]: val } });
  } else {
    let val = null;
    const opts = typeof d.opts === 'function' ? d.opts() : d.opts;
    const s = seg('', label, opts.map(([v, text]) => ({ v, text })), (v) => { val = v; markSeg(s, val); changed(); });
    box = wrap(s.el);
    f.set = (v) => { val = v[d.k]; markSeg(s, val); };
    f.val = () => val;
    f.patch = (v) => (val === v[d.k] ? undefined : { p: { [d.k]: val } });
  }
  f.row = box;
  return f;
};

// Rows that show state and are not settings: no value, no patch, no error.
const inert = () => ({ set: () => {}, val: () => undefined, patch: () => undefined, err: () => {} });

// Read-only row: `of` takes the value from the state, `fmt` shows it. Only a
// fresh value arrives: the device omits a missing or stale one.
const mkLive = (d) => {
  const out = h('span', { class: 'live' });
  return Object.assign(inert(), {
    d,
    row: h('div', { class: 'fld' }, h('span', { class: 'ft' }, ic(d.ic), h('span', { text: t(d.l) })), out),
    paint: () => {
      const v = S.st && d.of(S.st);
      const s = typeof v === 'number' ? d.fmt(v) : '—';
      if (out.textContent !== s) out.textContent = s;
    },
  });
};

// A line of explanation. `of` takes the text key from the state and shows it
// while there is one; `text` is a fixed key, shown by the def's `show`.
const mkNote = (d) => {
  const txt = h('span', { text: d.text ? t(d.text) : '' });
  const row = h('p', { class: 'note', hidden: true }, ic(d.ic), txt);
  return Object.assign(inert(), {
    d,
    row,
    paint: d.of && (() => {
      const k = S.st ? d.of(S.st) : null;
      row.hidden = !k;
      if (k && txt.textContent !== t(k)) txt.textContent = t(k);
    }),
  });
};

const mkTab = (d, i) => {
  const id = 'tab-' + d.ic;
  const button = h('button', {
    type: 'button', class: 'tab', role: 'tab', id, 'aria-controls': id + '-p', title: t(d.tip),
  }, ic(d.ic), h('span', { text: t(d.l) }));
  const panel = h('div', { class: 'panel', role: 'tabpanel', id: id + '-p', 'aria-labelledby': id });
  return { i, button, panel };
};

// One tab shows at a time; every panel stays in the form, so Save sends all.
const mkTabs = (tabs) => {
  const pick = (i, focus) => {
    tabs.forEach((x) => {
      const on = x.i === i;
      x.button.setAttribute('aria-selected', String(on));
      x.button.tabIndex = on ? 0 : -1;
      x.panel.hidden = !on;
    });
    if (focus) tabs[i].button.focus();
  };
  tabs.forEach((x) => {
    x.button.addEventListener('click', () => pick(x.i));
    x.button.addEventListener('keydown', (ev) => {
      const to = U.tabKey(tabs.length, x.i, ev.key, D.documentElement.dir === 'rtl');
      if (to === null) return;
      ev.preventDefault();
      pick(to, true);
    });
  });
  pick(0);
  return { el: h('div', { class: 'tabs', role: 'tablist' }, tabs.map((x) => x.button)), pick };
};

// A def of type 'head' starts a tab and the fields after it fill its panel;
// fields before the first head stay above the tabs.
const cfgForm = (group, defs, cross) => {
  const loose = [];
  const tabs = [];
  const fields = [];
  for (const d of defs) {
    if (d.ty === 'head') {
      tabs.push(mkTab(d, tabs.length));
      continue;
    }
    const f = d.ty === 'live' ? mkLive(d) : d.ty === 'note' ? mkNote(d) : mkField(d);
    // `dim` greys a field out while it does not apply; it stays editable.
    if (d.dim) f.paint = () => f.row.classList.toggle('dim', !!(S.st && d.dim(S.st)));
    fields.push(f);
    f.tab = tabs[tabs.length - 1];
    if (f.tab) f.tab.panel.append(f.row); else loose.push(f.row);
  }
  const tabset = tabs.length ? mkTabs(tabs) : null;
  // An error in a tab that is not showing must not stay out of sight: the
  // first one brings its tab forward and every tab with one is marked.
  let shown = false;
  const fail = (x, code) => {
    x.err(code);
    if (!code || !x.tab) return;
    x.tab.button.setAttribute('data-bad', '');
    if (!shown) { shown = true; tabset.pick(x.tab.i); }
  };
  const save = h('button', { type: 'submit', class: 'btn primary wide', 'aria-label': t('c.save'), title: t('c.save') }, ic('check'));
  const form = h('form', { class: 'form card', novalidate: true },
    loose, tabset && tabset.el, tabs.map((x) => x.panel), save);
  let vals = null;
  // Rows with `show` follow the current values of the other fields.
  const sync = () => {
    const get = (k) => {
      const x = fields.find((y) => y.d.k === k);
      return x && x.val ? x.val() : undefined;
    };
    fields.forEach((x) => { if (x.d.show) x.row.hidden = !x.d.show(get); });
  };
  fields.forEach((x) => { x.on = sync; });
  const fill = (v) => { vals = v; fields.forEach((x) => x.set(v)); sync(); };
  // Called on every state update; only rows that follow the state have anything to do.
  form.paint = () => fields.forEach((x) => { if (x.paint) x.paint(); });
  const reload = async () => {
    try { fill(await api('GET', '/api/config/' + group)); } catch (e) { toast(errText(e), true); }
  };
  form.addEventListener('submit', async (ev) => {
    ev.preventDefault();
    if (!vals || save.disabled) return;
    const patch = {};
    let bad = false;
    shown = false;
    tabs.forEach((x) => x.button.removeAttribute('data-bad'));
    for (const x of fields) {
      x.err('');
      const r = x.patch(vals);
      if (!r) continue;
      if (r.code) { fail(x, r.code); bad = true; } else Object.assign(patch, r.p);
    }
    const cr = !bad && cross ? cross(fields, patch) : null;
    if (cr) { fail(fields.find((x) => x.d.k === cr[0]), cr[1]); return; }
    if (bad) return;
    if (!Object.keys(patch).length) { toast(t('c.nochange')); return; }
    save.disabled = true;
    try {
      const v = await api('PUT', '/api/config/' + group, patch);
      fill(v);
      toast(t('c.saved'));
      if (group === 'unit' || group === 'net') refreshState();
    } catch (e) {
      const x = fields.find((y) => y.d.k === e.field);
      if (x) fail(x, e.code); else toast(errText(e), true);
    } finally {
      save.disabled = false;
    }
  });
  reload();
  return form;
};

const simple = (group, key, defs, cross) => (main) => {
  setBar(key, 'set');
  const form = cfgForm(group, defs, cross);
  main.append(form);
  return { upd: form.paint };
};

VIEWS.mqtt = simple('mqtt', 'nav.mqtt', DEFS.mqtt);
VIEWS.env = simple('env', 'nav.env', DEFS.env, (fs, patch) =>
  U.demandCross(Object.fromEntries(fs.map((x) => [x.d.k, x.val()])), patch));
VIEWS.unit = simple('unit', 'nav.unit', DEFS.unit, (fs) => {
  const v = (k) => fs.find((x) => x.d.k === k).val();
  return v('min_c') > v('max_c') ? ['max_c', 'cross'] : null;
});

// ---- Wi-Fi scan list (setup mode) ---------------------------------------

const scanBox = (ssidInput) => {
  const list = h('ul', { class: 'scan', 'aria-label': t('c.scan') });
  const run = btn('search', t('c.scan'), () => scan(), 'ghost');
  const poll = U.scanPoll({
    ask: () => api('GET', '/api/wifi/scan', undefined, { quiet: true, timeout: 10000 }),
    show: (resp) => {
      const r = U.scanList(resp);
      list.textContent = '';
      if (!r.list.length && !r.scanning) list.append(h('li', { class: 'empty', text: t('setup.nonet') }));
      for (const ap of r.list) {
        list.append(h('li', {},
          h('button', {
            type: 'button', class: 'ap',
            onclick: () => { ssidInput.value = ap.ssid; ssidInput.focus(); },
          }, ic(ap.secure ? 'lock' : 'wifi'), h('span', { class: 'ssid', text: ap.ssid }), h('small', { text: num(ap.rssi) }))));
      }
      return r.scanning;
    },
    fail: (e) => toast(errText(e), true),
    done: () => { run.disabled = false; },
  });
  const scan = () => {
    run.disabled = true;
    poll.start();
  };
  return { run, list, scan, stop: poll.stop };
};

VIEWS.wifi = (main) => {
  setBar('nav.wifi', 'set');
  const form = cfgForm('net', DEFS.wifi);
  main.append(form);
  let sb = null;
  if (S.st && S.st.sys && S.st.sys.setup) {
    sb = scanBox(form.querySelector('input[name=ssid]'));
    main.append(h('section', { class: 'card' }, sb.run, sb.list));
  }
  return { off: sb && sb.stop };
};

// ---- Device (name, admin password) --------------------------------------

VIEWS.device = (main) => {
  setBar('nav.device', 'set');
  main.append(cfgForm('net', DEFS.device));
  const pw = (k, l, ac) => h('input', {
    type: 'password', name: k, 'aria-label': t(l), placeholder: t(l), autocomplete: ac, maxlength: 64,
  });
  const cu = pw('current', 'dev.cur', 'current-password');
  const nw = pw('new', 'dev.new', 'new-password');
  const rp = pw('repeat', 'dev.rep', 'new-password');
  const err = h('small', { class: 'ferr', role: 'alert' });
  const go = h('button', { type: 'submit', class: 'btn primary wide', 'aria-label': t('c.save'), title: t('c.save') }, ic('check'));
  const form = h('form', { class: 'form card', novalidate: true },
    h('div', { class: 'fld' }, h('span', { class: 'ft' }, ic('user'), h('span', { text: 'admin' }))),
    h('div', { class: 'fld' }, h('span', { class: 'ft' }, ic('key'), h('span', { text: t('dev.pw') })), cu, nw, rp,
      h('small', { class: 'hint', text: t('dev.hint') }), err),
    go);
  form.addEventListener('submit', async (ev) => {
    ev.preventDefault();
    if (go.disabled) return;
    err.textContent = '';
    const c = U.adminPwCheck(nw.value) || (nw.value !== rp.value ? 'mismatch' : null);
    if (c || !cu.value) { err.textContent = errT(c || 'invalid'); return; }
    go.disabled = true;
    try {
      await api('PUT', '/api/auth/password', { current: cu.value, new: nw.value });
      cu.value = nw.value = rp.value = '';
      toast(t('dev.done'));
    } catch (e) {
      err.textContent = errText(e);
    } finally {
      go.disabled = false;
    }
  });
  main.append(form);
  return {};
};

// ---- Maintenance --------------------------------------------------------

const upload = (file, onprog) => new Promise((resolve, reject) => {
  const x = new XMLHttpRequest();
  x.open('POST', '/api/ota');
  x.setRequestHeader('X-E4M', '1');
  x.setRequestHeader('Content-Type', 'application/octet-stream');
  x.upload.onprogress = (e) => { if (e.lengthComputable) onprog(e.loaded / e.total); };
  x.onload = () => {
    let d = null;
    try { d = JSON.parse(x.responseText); } catch (e) { d = null; }
    if (x.status >= 200 && x.status < 300) { resolve(d); return; }
    if (x.status === 401) authLost();
    reject(new ApiError(x.status, (d && d.error) || 'internal', d && d.field, 0));
  };
  x.onerror = () => reject(new ApiError(0, 'net'));
  x.ontimeout = x.onerror;
  x.send(file);
});

const dur = (s) => {
  const fmt = (n, unit) => {
    try {
      return new Intl.NumberFormat(LANG, { style: 'unit', unit, unitDisplay: 'narrow' }).format(n);
    } catch (e) {
      return n + unit.charAt(0);
    }
  };
  const out = [];
  let r = s;
  for (const [n, unit] of [[86400, 'day'], [3600, 'hour'], [60, 'minute']]) {
    const q = Math.floor(r / n);
    r -= q * n;
    if (q > 0 || out.length) out.push(fmt(q, unit));
  }
  return out.slice(0, 2).join(' ') || fmt(0, 'minute');
};

VIEWS.maint = (main) => {
  setBar('nav.maint', 'set');
  const sys = (S.st && S.st.sys) || {};

  // firmware
  const file = h('input', { type: 'file', accept: '.bin,application/octet-stream', 'aria-label': t('mnt.pick'), class: 'sr' });
  const pick = h('button', { type: 'button', class: 'btn', onclick: () => file.click() }, ic('upload'), h('span', { text: t('mnt.pick') }));
  const fname = h('span', { class: 'fn' });
  const prog = h('progress', { max: 100, value: 0, hidden: true, 'aria-label': t('mnt.fw') });
  const go = h('button', { type: 'button', class: 'btn primary', disabled: true, 'aria-label': t('mnt.upload'), title: t('mnt.upload') }, ic('upload'), h('span', { text: t('mnt.upload') }));
  const fmsg = h('small', { class: 'ferr', role: 'alert' });
  let xhrPct = 0;
  let busy = false;
  const showProg = () => {
    const o = S.ota || {};
    const live = o.state === 'receiving' || o.state === 'verifying';
    prog.hidden = !busy && !live;
    prog.value = Math.max(xhrPct, live ? o.percent || 0 : 0);
    if (o.state === 'verifying') fmsg.textContent = t('ota.verifying');
    else if (o.state === 'failed') fmsg.textContent = t('ota.failed');
  };
  file.addEventListener('change', () => {
    fmsg.textContent = '';
    const f = file.files[0];
    fname.textContent = f ? f.name : '';
    go.disabled = !f;
  });
  go.addEventListener('click', async () => {
    const f = file.files[0];
    if (!f || busy) return;
    fmsg.textContent = '';
    try {
      const b = new Uint8Array(await f.slice(0, 1).arrayBuffer());
      if (!f.size || b[0] !== 0xe9) { fmsg.textContent = t('ota.magic'); return; }
    } catch (e) { fmsg.textContent = t('ota.magic'); return; }
    busy = true;
    xhrPct = 0;
    go.disabled = pick.disabled = true;
    showProg();
    S.uploading = true; // keep the event stream, also in a hidden tab
    try {
      await upload(f, (p) => { xhrPct = Math.round(p * 100); showProg(); });
      reconnect('mnt.rebooting', true);
    } catch (e) {
      busy = false;
      go.disabled = pick.disabled = false;
      const k = e.code === 'image' && e.field ? 'ota.' + e.field : '';
      fmsg.textContent = k && TBL[k] !== undefined ? t(k) : errText(e);
      showProg();
    } finally {
      S.uploading = false;
      live.refresh();
    }
  });

  // reboot / reset
  const arm = (b, run) => {
    let on = 0;
    b.addEventListener('click', () => {
      if (!on) {
        on = setTimeout(() => { on = 0; b.classList.remove('arm'); }, 3000);
        b.classList.add('arm');
        return;
      }
      clearTimeout(on);
      on = 0;
      b.classList.remove('arm');
      run();
    });
  };
  const reboot = h('button', { type: 'button', class: 'btn', 'aria-label': t('mnt.reboot'), title: t('mnt.reboot') }, ic('reboot'), h('span', { text: t('mnt.reboot') }));
  arm(reboot, async () => {
    try { await api('POST', '/api/reboot', {}); reconnect('mnt.rebooting'); } catch (e) { toast(errText(e), true); }
  });
  const word = h('input', { type: 'text', 'aria-label': t('mnt.typereset'), placeholder: 'reset', autocomplete: 'off', autocapitalize: 'off', spellcheck: 'false' });
  const wipe = h('button', { type: 'button', class: 'btn danger', disabled: true, 'aria-label': t('mnt.reset'), title: t('mnt.reset') }, ic('warning'), h('span', { text: t('mnt.reset') }));
  word.addEventListener('input', () => { wipe.disabled = word.value !== 'reset'; });
  wipe.addEventListener('click', async () => {
    if (word.value !== 'reset') return;
    try { await api('POST', '/api/factory-reset', { confirm: 'reset' }); reconnect('mnt.rebooting'); } catch (e) { toast(errText(e), true); }
  });

  // debug toggles
  const dbg = { mqtt_log: false, packets: false, log_level: 'info' };
  const swMqtt = h('button', { type: 'button', class: 'sw', role: 'switch', 'aria-label': t('mnt.dbg.mqtt'), 'aria-checked': 'false' }, h('i'));
  const swPkt = h('button', { type: 'button', class: 'sw', role: 'switch', 'aria-label': t('mnt.dbg.packets'), 'aria-checked': 'false' }, h('i'));
  const lvl = seg('', t('mnt.dbg.level'), ['error', 'warn', 'info', 'debug'].map((k) => ({ v: k, text: t('lvl.' + k), label: t('lvl.' + k) })), (v) => setDbg({ log_level: v }));
  const showDbg = (d) => {
    Object.assign(dbg, d);
    swMqtt.setAttribute('aria-checked', String(!!dbg.mqtt_log));
    swPkt.setAttribute('aria-checked', String(!!dbg.packets));
    markSeg(lvl, dbg.log_level);
  };
  const setDbg = async (p) => {
    try { showDbg(await api('PUT', '/api/debug', p)); } catch (e) { toast(errText(e), true); }
  };
  swMqtt.addEventListener('click', () => setDbg({ mqtt_log: !dbg.mqtt_log }));
  swPkt.addEventListener('click', () => setDbg({ packets: !dbg.packets }));
  setDbg({});

  // log console
  const con = h('div', { class: 'log', role: 'log', 'aria-label': t('mnt.log'), tabindex: '0' });
  const line = (l) => {
    const near = con.scrollHeight - con.scrollTop - con.clientHeight < 40;
    con.append(h('div', { class: 'ln l-' + l.l }, h('time', { text: U.logTime(l.t) }), h('span', { text: l.m })));
    while (con.childElementCount > 300) con.firstChild.remove();
    if (near) con.scrollTop = con.scrollHeight;
  };
  S.logs.forEach(line);
  loadLog();

  main.append(
    h('section', { class: 'card' },
      h('div', { class: 'info' }, ic('chip'), h('span', { text: sys.fw || '' }), h('small', { text: sys.uptime_s ? dur(sys.uptime_s) : '' })),
      h('div', { class: 'ft' }, ic('upload'), h('span', { text: t('mnt.fw') })),
      file, h('div', { class: 'act' }, pick, fname, go), prog, fmsg),
    h('section', { class: 'card act' }, reboot, h('div', { class: 'danger-zone' }, word, wipe)),
    h('section', { class: 'card' },
      h('div', { class: 'ft' }, ic('bug'), h('span', { text: t('mnt.dbg') })),
      h('div', { class: 'fld sw-row' }, h('span', { class: 'ft' }, ic('mqtt'), h('span', { text: t('mnt.dbg.mqtt') })), swMqtt),
      h('div', { class: 'fld sw-row' }, h('span', { class: 'ft' }, ic('ac'), h('span', { text: t('mnt.dbg.packets') })), swPkt),
      lvl.el),
    h('section', { class: 'card' },
      h('div', { class: 'ft' }, ic('log'), h('span', { text: t('mnt.log') }),
        h('span', { class: 'grow' }), btn('trash', t('c.clear'), () => { con.textContent = ''; }, 'ghost')),
      con));
  return { upd: showProg, log: line, off: () => {} };
};

// ---- Login --------------------------------------------------------------

VIEWS.login = (main) => {
  setBar('login.title', null);
  const pw = h('input', {
    type: 'password', name: 'password', 'aria-label': t('login.pw'), placeholder: t('login.pw'),
    autocomplete: 'current-password', maxlength: 64, required: true,
  });
  const user = h('input', { type: 'text', name: 'username', value: 'admin', autocomplete: 'username', readonly: true, tabindex: '-1', class: 'sr', 'aria-hidden': 'true' });
  const msg = h('small', { class: 'ferr', role: 'alert' });
  const go = h('button', { type: 'submit', class: 'btn primary wide', 'aria-label': t('login.go'), title: t('login.go') }, ic('check'));
  let wait = 0;
  const lock = (secs) => {
    clearInterval(wait);
    let n = secs;
    go.disabled = true;
    const tick = () => {
      if (n <= 0) { clearInterval(wait); go.disabled = false; msg.textContent = ''; return; }
      msg.textContent = t('err.locked', n--);
    };
    tick();
    wait = setInterval(tick, 1000);
  };
  const form = h('form', { class: 'form card login' },
    h('div', { class: 'logo' }, ic('ac')), user,
    h('div', { class: 'fld' }, h('span', { class: 'ft' }, ic('key')), pw, msg), go);
  form.addEventListener('submit', async (ev) => {
    ev.preventDefault();
    if (go.disabled) return;
    msg.textContent = '';
    go.disabled = true;
    try {
      await api('POST', '/api/login', { password: pw.value }, { quiet: true });
      pw.value = '';
      await start();
    } catch (e) {
      msg.textContent = errText(e);
      if (e.code === 'locked' && e.retry) { lock(e.retry); return; }
      pw.select();
    }
    go.disabled = false;
  });
  main.append(form);
  if (S.hello && S.hello.auth_fault) {
    main.append(h('section', { class: 'card', role: 'alert' }, h('p', { text: t('login.fault') }),
      h('small', { class: 'hint', text: t('login.fix') })));
  }
  if (S.hello && S.hello.setup) {
    main.append(btn('settings', t('setup.title'), () => { S.mode = 'setup'; render(); }, 'ghost wide'));
  }
  setTimeout(() => pw.focus(), 0);
  return { off: () => clearInterval(wait) };
};

// ---- Unclaimed, window closed -------------------------------------------

VIEWS.hold = (main) => {
  setBar('setup.title', null);
  main.append(h('section', { class: 'card done hold', role: 'status' },
    ic('press', 'big-i'), h('p', { text: t('setup.hold') }), h('p', { text: t('setup.then') })));
  const stop = U.watchHold(
    () => api('GET', '/api/hello', undefined, { quiet: true, timeout: 4000 }),
    (hello) => { S.hello = hello; S.mode = U.entryView(hello); render(); },
    3000);
  return { off: stop };
};

// ---- First-boot / setup -------------------------------------------------

VIEWS.setup = (main) => {
  setBar('setup.title', null);
  const mk = (k, icon, l, o) => {
    const input = h('input', Object.assign({
      type: 'text', name: k, 'aria-label': t(l), placeholder: t(l), autocomplete: 'off',
      autocapitalize: 'off', spellcheck: 'false',
    }, o));
    const err = h('small', { class: 'ferr', role: 'alert' });
    return { input, err, el: h('div', { class: 'fld' }, h('span', { class: 'ft' }, ic(icon), h('span', { text: t(l) })), input, err) };
  };
  const ssid = mk('ssid', 'wifi', 'set.net.ssid', { maxlength: 32 });
  const psk = mk('psk', 'lock', 'set.net.psk', { type: 'password', maxlength: 64, autocomplete: 'new-password' });
  const host = mk('hostname', 'chip', 'setup.name', { maxlength: 32, placeholder: (S.hello && S.hello.name) || '' });
  // Only the first setup sets the admin password (hello.admin_set).
  const first = !(S.hello && S.hello.admin_set);
  const adm = mk('admin_password', 'key', 'dev.new', { type: 'password', maxlength: 64, autocomplete: 'new-password' });
  const rep = mk('repeat', 'key', 'dev.rep', { type: 'password', maxlength: 64, autocomplete: 'new-password' });
  const sb = scanBox(ssid.input);
  const save = h('button', { type: 'submit', class: 'btn primary wide', 'aria-label': t('c.save'), title: t('c.save') }, ic('check'));
  const all = first ? [ssid, psk, host, adm, rep] : [ssid, psk, host];
  const form = h('form', { class: 'form card', novalidate: true },
    h('div', { class: 'in' }, sb.run), sb.list, ssid.el, psk.el, host.el,
    ...(first ? [adm.el, rep.el, h('small', { class: 'hint', text: t('dev.hint') })] : []),
    ...(S.hello && S.hello.auth_fault ? [h('small', { class: 'ferr', role: 'alert', text: t('login.fault') })] : []), save);
  const finish = (name) => {
    sb.stop();
    main.textContent = '';
    main.append(h('section', { class: 'card done', role: 'status' },
      ic('check', 'big-i'), h('h2', { text: t('setup.saved') }), h('p', { text: t('setup.rejoin') }),
      h('code', { text: name + '.local' })));
  };
  form.addEventListener('submit', async (ev) => {
    ev.preventDefault();
    if (save.disabled) return;
    all.forEach((x) => { x.err.textContent = ''; });
    const body = { ssid: ssid.input.value, psk: psk.input.value };
    const bad = [];
    const chk = (x, c) => { if (c) { x.err.textContent = errT(c); bad.push(x); } };
    chk(ssid, U.ssidCheck(body.ssid));
    chk(psk, U.pskCheck(body.psk));
    if (host.input.value) { body.hostname = host.input.value; chk(host, U.hostnameCheck(body.hostname)); }
    if (first && (adm.input.value || rep.input.value)) {
      body.admin_password = adm.input.value;
      chk(adm, U.adminPwCheck(body.admin_password));
      chk(rep, rep.input.value !== adm.input.value ? 'mismatch' : null);
    }
    if (bad.length) { bad[0].input.focus(); return; }
    save.disabled = true;
    try {
      await api('POST', '/api/setup', body, { quiet: true });
      finish(body.hostname || (S.hello && S.hello.name) || '');
      return;
    } catch (e) {
      const x = { ssid, psk, hostname: host, admin_password: adm }[e.field];
      if (e.code === 'cross' && e.field === 'admin_password') {
        adm.input.value = rep.input.value = '';
        adm.err.textContent = t('setup.admset');
      } else if (x) {
        x.err.textContent = errT(e.code);
        x.input.focus();
      } else if (e.code === 'forbidden') {
        toast(t('setup.hold'), true);  // window over: reopen it, save again
      } else {
        toast(errText(e), true);
      }
    }
    save.disabled = false;
  });
  main.append(form);
  if (!first) main.append(btn('key', t('login.title'), () => { S.mode = 'login'; render(); }, 'ghost wide'));
  sb.scan();
  return { off: sb.stop };
};

// ---- Boot ---------------------------------------------------------------

const start = async () => {
  try {
    S.st = await api('GET', '/api/state');
  } catch (e) {
    if (e.code !== 'auth') toast(errText(e), true);
    return;
  }
  S.mode = 'ready';
  render();
  live.start();
};

const boot = async () => {
  const app = $('app');
  app.append(h('header', { class: 'bar', id: 'bar' }), h('main', { id: 'main' }),
    h('p', { id: 'now', class: 'now', hidden: true },
      h('span', { class: 'when' }, ic('clock'), h('time')), h('span', { class: 'ver' })),
    h('div', { id: 'toast', class: 'toast', role: 'status', 'aria-live': 'polite' }),
    h('div', { id: 'ovl', class: 'ovl', hidden: true }));
  window.addEventListener('hashchange', () => { if (S.mode === 'ready') render(); });
  D.addEventListener('visibilitychange', () => live.refresh());
  setInterval(paintClock, 1000);
  try {
    const m = JSON.parse(sessionStorage.getItem('e4m.msg') || 'null');
    sessionStorage.removeItem('e4m.msg');
    if (m) toast(t(m[0], m[1]), m[2]);
  } catch (e) { /* no stored notice */ }
  try {
    S.hello = await api('GET', '/api/hello', undefined, { quiet: true });
  } catch (e) {
    reconnect('ctl.offline', false, true);
    return;
  }
  if (S.hello.auth_required) {
    S.mode = U.entryView(S.hello);
    render();
  } else {
    await start();
  }
};

boot();
