// The heat pump's pages. The rest of the UI is core.js of e4x-modules.
const T = E4MTemp;
const H = E4MHvac;

const unitSym = (f) => (f ? '°F' : '°C');
const hv = () => (S.st && S.st.hvac) || {};
const disF = () => !!(S.st && S.st.limits && S.st.limits.display_f);
const degText = (v) => num(T.readingShown(v, disF()), 1) + unitSym(disF());

// Text key for why the device does not count humidity for `ventilate` now;
// null while it does, or when the device does not say.
const rhNote = (st) => {
  const v = st.env && st.env.vent_rh;
  return v && v !== 'active' && TBL['env.gate.' + v] !== undefined ? 'env.gate.' + v : null;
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
  const cHvac = chip('ac', t('ctl.hvac'));
  const paintLinks = homeBar(cHvac);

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
          x.el.className = 'ev q' + H.iaqBand(val) + (v.iaq ? '' : ' dim');
          x.el.title = t('env.iaq') + ': ' + t('iaq.' + H.iaqBand(val));
          const a = typeof env.iaq_accuracy === 'number' ? env.iaq_accuracy : 0;
          x.acc.title = t('env.acc', a);
          Array.prototype.forEach.call(x.acc.children, (d, i) => { d.className = i < a ? 'on' : ''; });
        } else {
          x.el.className = 'ev' + (v.climate === false ? ' dim' : '');
        }
      }

      let anyDemand = false;
      for (const x of demand) {
        const s = H.demandState(env && env[x.k]);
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
      paintLinks();
    },
  };
};

// ---- Settings -----------------------------------------------------------

DEFS.unit = [
  { k: 'display_f', ty: 'seg', ic: 'temp', l: 'set.unit.display_f', opts: [[false, '°C'], [true, '°F']] },
  numDef('min_c', 'cool', 'set.unit.min_c', 16, 31, { whole: true }),
  numDef('max_c', 'heat', 'set.unit.max_c', 16, 31, { whole: true }),
  { k: 'step', ty: 'seg', ic: 'plus', l: 'set.unit.step', opts: [[1, '1'], [0.5, '0.5']] },
  { k: 'heat_supported', ty: 'bool', ic: 'heat', l: 'set.unit.heat_supported' },
  { k: 'led_enabled', ty: 'bool', ic: 'led', l: 'set.unit.led_enabled' },
  numDef('remote_temp_timeout_s', 'clock', 'set.unit.remote_temp_timeout_s', 30, 3600, { whole: true }),
];

DEFS.env = [
  numDef('interval_s', 'clock', 'set.env.interval_s', 10, 300, { whole: true }),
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
    k: 'winter_from', ty: 'select', ic: 'clock', l: 'set.env.winter_from', opts: () => H.monthNames(LANG),
    show: (g) => g('out_src') === 'none' && g('season_on'),
  },
  {
    k: 'winter_to', ty: 'select', ic: 'clock', l: 'set.env.winter_to', opts: () => H.monthNames(LANG),
    show: (g) => g('out_src') === 'none' && g('season_on'),
  },
];

VIEWS.env = simple('env', 'nav.env', DEFS.env, (fs, patch) =>
  H.demandCross(Object.fromEntries(fs.map((x) => [x.d.k, x.val()])), patch));
VIEWS.unit = simple('unit', 'nav.unit', DEFS.unit, (fs) => {
  const v = (k) => fs.find((x) => x.d.k === k).val();
  return v('min_c') > v('max_c') ? ['max_c', 'cross'] : null;
});

// ---- Start --------------------------------------------------------------

Object.assign(handlers, {
  hvac: (d) => { if (S.st) { S.st.hvac = Object.assign({}, S.st.hvac, d); clearOk(); } },
  env: (d) => { if (S.st) S.st.env = d; },
});

Object.assign(PRODUCT, {
  icon: 'ac',
  cmd: '/api/hvac',
  debounce: { setpoint: 350 },
  ready: () => !!hv().link,
  value: (f) => hv()[f],
  routes: { 'set/unit': 'unit', 'set/env': 'env' },
  menu: () => [['unit', 'temp', 'nav.unit'],
    ...(S.st && S.st.env && S.st.env.present ? [['env', 'air', 'nav.env']] : [])],
  refresh: ['unit'],
  trace: ['packets', 'mnt.dbg.packets'],
});

boot();
