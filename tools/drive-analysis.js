// Wheel Bridge drive analysis: reads WheelBridge-session-*.csv recordings
// (Record drive) and explains what the car and the steering wheel did.
//
//   Browser: open tools/drive-report.html and pick one or more CSV files.
//   Node:    node tools/drive-analysis.js report.html Run=WheelBridge-session-123.csv [...]
//
// Rules this follows (see docs/drive-analysis.md):
// - One clock: every analysis comes from the same rows of the same session.
// - A missing or invalid sample is never a measured zero; it is skipped and counted.
// - Each figure is labelled observed (read from the game), estimated (derived
//   by Wheel Bridge from observed values), modeled (Wheel Bridge's own output)
//   or unavailable.
// - Evidence first. No claim of cause, no differential type, no torque
//   vectoring, no tyre temperature / wear / true axle torque, no ideal angle.
(function (root) {
'use strict';
const WHEELS = ['fl', 'fr', 'rl', 'rr'];
const abs = Math.abs, deg = 180 / Math.PI;
const fin = Number.isFinite;

// ---------------------------------------------------------------- parsing
function parse(csv) {
  const lines = csv.split(/\r?\n/).filter(l => l.length);
  const keys = lines[0].split(',');
  const rows = [];
  for (let i = 1; i < lines.length; ++i) {
    const cells = lines[i].split(',');
    const r = {};
    for (let k = 0; k < keys.length; ++k) {
      const v = cells[k];
      r[keys[k]] = v === undefined || v.trim() === '' ? NaN : Number(v);
    }
    rows.push(r);
  }
  return { keys, rows };
}
const has = (keys, list) => list.every(k => keys.includes(k));
const median = a => { if (!a.length) return NaN; const s = a.slice().sort((x, y) => x - y); return s[Math.floor(s.length / 2)]; };
const quantile = (a, q) => { if (!a.length) return NaN; const s = a.slice().sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.max(0, Math.round(q * (s.length - 1))))]; };
const pct = x => fin(x) ? Math.round(100 * x) : NaN;
const r1 = x => fin(x) ? Math.round(x * 10) / 10 : NaN;
function corr(xs, ys) {
  const n = xs.length; if (n < 20) return NaN;
  let mx = 0, my = 0; for (let i = 0; i < n; ++i) { mx += xs[i]; my += ys[i]; } mx /= n; my /= n;
  let sxy = 0, sxx = 0, syy = 0;
  for (let i = 0; i < n; ++i) { const a = xs[i] - mx, b = ys[i] - my; sxy += a * b; sxx += a * a; syy += b * b; }
  return sxx > 0 && syy > 0 ? sxy / Math.sqrt(sxx * syy) : NaN;
}

// --------------------------------------------------------- derived channels
// Device: 0 wheel, 1 controller. Throttle: the wheel's pedal, or the pad's
// trigger (pad_ry) while the controller drives.
function prepare(rows, keys) {
  const out = [];
  let prev = null;
  for (const r of rows) {
    const d = { t: r.seconds, raw: r };
    d.device = r.wheel_paused === 1 ? 1 : 0;
    d.speed = r.speed_ms;
    d.kmh = r.speed_ms * 3.6;
    d.airborne = fin(r.flags) && (r.flags & 2) !== 0;
    d.motion = r.motion_valid === 1 && fin(r.forward_ms) && fin(r.right_ms);
    d.wheelData = r.wheel_data_valid === 1;
    d.fwd = d.motion ? r.forward_ms : NaN;
    d.right = d.motion ? r.right_ms : NaN;
    const moving = d.motion ? Math.hypot(d.fwd, d.right) : NaN;
    // Signed body sideslip (+ right), the full circle so reverse shows as past 90.
    d.slip = d.motion && moving > 1 ? Math.atan2(d.right, d.fwd) * deg : NaN;
    d.yaw = fin(r.yaw_left_dps) && d.motion ? r.yaw_left_dps : NaN;
    d.throttle = d.device ? (r.pad_valid === 1 && fin(r.pad_ry) && r.pad_ry >= 0 ? r.pad_ry : NaN) : r.gas;
    d.brake = d.device ? NaN : r.brake;
    d.handbrake = r.hb_sent === 1;
    d.steer = d.device ? (r.pad_valid === 1 ? r.pad_x : NaN) : r.steer;   // -1..1, the driver's steering
    d.dt = prev ? d.t - prev.t : NaN;
    d.gap = !prev || !(d.dt > 0 && d.dt <= 0.15) || prev.device !== d.device;
    // A hit: speed lost faster than any brakes manage (about 2.5 g), over 20 ms or more.
    d.impact = !d.gap && d.dt >= 0.02 && (prev.speed - d.speed) / d.dt > 25;
    out.push(d);
    prev = d;
  }
  return out;
}

// -------------------------------------------------- 1. differential behaviour
function differential(data) {
  const ok = data.filter(d => !d.gap && d.wheelData && !d.airborne && d.speed > 3);
  const res = { label: 'Differential behaviour', samples: ok.length, axles: {}, notes: [] };
  if (ok.length < 50) { res.unavailable = 'Not enough rows with wheel data while moving.'; return res; }
  for (const [axle, l, r] of [['front', 'fl', 'fr'], ['rear', 'rl', 'rr']]) {
    const dd = [], ds = [], th = [], st = [], ld = [];
    for (const d of ok) {
      const x = d.raw;
      const drive = x[r + '_drive_raw'] - x[l + '_drive_raw'];
      const spinL = x[l + '_spin_rad_s'], spinR = x[r + '_spin_rad_s'];
      if (!fin(drive) || !fin(spinL) || !fin(spinR)) continue;
      dd.push(drive); ds.push(spinR - spinL);
      th.push(fin(d.throttle) ? d.throttle : 0); st.push(fin(d.steer) ? d.steer : 0);
      const loadL = x['load' + WHEELS.indexOf(l) + '_N'], loadR = x['load' + WHEELS.indexOf(r) + '_N'];
      ld.push(fin(loadL) && fin(loadR) ? loadR - loadL : 0);
    }
    res.axles[axle] = {
      rows: dd.length,
      driveDiffMedianRaw: r1(median(dd)), driveDiffIqrRaw: [r1(quantile(dd, .25)), r1(quantile(dd, .75))],
      wheelSpeedDiffMedian: r1(median(ds)),
      corrDriveVsWheelSpeed: r1(corr(dd, ds) * 10) / 10,
      corrDriveVsSteer: r1(corr(dd, st) * 10) / 10,
      corrDriveVsLoad: r1(corr(dd, ld) * 10) / 10,
      corrDriveVsThrottle: r1(corr(dd.map(abs), th) * 10) / 10,
    };
  }
  // Front / rear drive share, only where the total is clearly above noise and the driver is on the throttle.
  const totals = ok.map(d => WHEELS.reduce((s, w) => s + abs(d.raw[w + '_drive_raw'] || 0), 0));
  const floor = Math.max(1e-6, quantile(totals.filter(x => x > 0), 0.5) * 0.5);
  const shares = [];
  ok.forEach((d, i) => {
    if (!(totals[i] > floor) || !(d.throttle > 0.3)) return;
    const front = abs(d.raw.fl_drive_raw || 0) + abs(d.raw.fr_drive_raw || 0);
    shares.push(front / totals[i]);
  });
  res.frontShare = shares.length >= 30 ? { median: pct(median(shares)), iqr: [pct(quantile(shares, .25)), pct(quantile(shares, .75))], rows: shares.length } : null;
  if (!res.frontShare) res.notes.push('Front/rear drive share not reported: too few rows with a reliable total on throttle.');
  res.notes.push('Drive, transfer, brake and reaction channels are in raw game units (unverified as torque). A left/right difference alone does not identify a differential type or torque vectoring.');
  res.kind = 'observed (raw units); correlations estimated';
  return res;
}

// ------------------------------------------------------- 2. tyre recovery
function rearSpin(d) {
  const a = ['rl', 'rr'].map(w => {
    const road = d.raw[w + '_road_rad_s'], spin = d.raw[w + '_spin_rad_s'];
    return fin(road) && fin(spin) && abs(road) > 5 ? (spin - road) / abs(road) : NaN;
  });
  return fin(a[0]) && fin(a[1]) ? (a[0] + a[1]) / 2 : NaN;
}
function tyreRecovery(data) {
  const res = { label: 'Tyre recovery', events: [], notes: [], kind: 'sideslip and yaw estimated from observed velocity; spin ratio estimated from observed wheel speeds' };
  let ev = null;
  const close = (d, why) => {
    if (ev && ev.rows.length >= 8) {
      const rows = ev.rows;
      const peak = rows.reduce((m, x) => abs(x.slip) > abs(m.slip) ? x : m, rows[0]);
      const thr = rows.map(x => x.throttle).filter(fin);
      const sustained = thr.length > rows.length * 0.8 && Math.min(...thr) >= 0.6;
      const lift = thr.length > 4 && Math.max(...thr) - thr[thr.length - 1] > 0.3;
      const braked = rows.some(x => x.brake > 0.1), hb = rows.some(x => x.handbrake);
      // Separate events: wheelspin settling, and the body straightening.
      let spinSettle = NaN, straight = NaN;
      for (let i = 0; i < rows.length; ++i) {
        const s = rearSpin(rows[i]);
        const lowLoad = (rows[i].raw.load2_N || 0) + (rows[i].raw.load3_N || 0) < 1000;
        if (!fin(spinSettle) && fin(s) && !lowLoad && abs(s) < 0.10 && rows[i].speed > 4) spinSettle = rows[i].t - rows[0].t;
        if (!fin(straight) && abs(rows[i].slip) < 5) straight = rows[i].t - rows[0].t;
      }
      res.events.push({
        start: r1(rows[0].t), seconds: r1(rows.at(-1).t - rows[0].t), device: rows[0].device ? 'controller' : 'wheel',
        peakSlip: r1(peak.slip), entryKmh: Math.round(rows[0].kmh),
        throttle: sustained ? 'sustained' : lift ? 'lift' : braked ? 'braking' : hb ? 'handbrake' : 'mixed',
        spinSettles: fin(spinSettle) ? r1(spinSettle) : null, bodyStraightens: fin(straight) ? r1(straight) : null,
        flags: [...new Set(ev.flags)], ended: why,
        evidence: evidenceLine(rows),
      });
    }
    ev = null;
  };
  for (const d of data) {
    if (d.gap) { close(d, 'interrupted data'); }
    if (!fin(d.slip)) { if (ev) ev.flags.push('missing motion'); continue; }
    const slipping = abs(d.slip) >= 15 && d.speed > 4;
    if (slipping && !ev) ev = { rows: [], flags: [] };
    if (ev) {
      ev.rows.push(d);
      if (d.airborne) ev.flags.push('airborne');
      if (d.fwd < 0) ev.flags.push('reversal');
      if (d.fwd < -0.5 && abs(d.slip) > 100) { close(d, 'spin (travelling backwards)'); continue; }
      if (d.impact) ev.flags.push('impact');
      if (d.speed < 4) ev.flags.push('low speed (ratios blocked)');
      if (!slipping && abs(d.slip) < 5) {
        // keep 0.5 s after straightening so the settle events are seen
        ev.after = (ev.after || 0) + (d.dt || 0);
        if (ev.after > 0.5) close(d, 'straightened');
      } else ev.after = 0;
    }
  }
  close(null, 'end of recording');
  res.notes.push('A lower wheelspin ratio alone does not show lateral grip recovered; the body straightening is reported separately. Ratios are blocked below 4 m/s or with little rear load.');
  return res;
}
// "Throttle fell from 100% to 45% while sideslip grew from 40 deg to 89 deg." (no cause claimed)
function evidenceLine(rows) {
  let best = null;
  for (let i = 0; i < rows.length; ++i)
    for (let j = i + 3; j < rows.length && rows[j].t - rows[i].t <= 1.2; ++j) {
      const a = rows[i], b = rows[j];
      if (!fin(a.throttle) || !fin(b.throttle)) continue;
      const dThr = b.throttle - a.throttle, dSlip = abs(b.slip) - abs(a.slip);
      if (abs(dThr) >= 0.3 && abs(dSlip) >= 20 && (!best || abs(dSlip) > best.dSlip)) best = { a, b, dThr, dSlip: abs(dSlip) };
    }
  if (!best) return null;
  const { a, b, dThr } = best;
  return `Throttle ${dThr < 0 ? 'fell' : 'rose'} from ${pct(a.throttle)}% to ${pct(b.throttle)}% while sideslip ${abs(b.slip) > abs(a.slip) ? 'grew' : 'fell'} from ${r1(abs(a.slip))}° to ${r1(abs(b.slip))}° (${r1(a.t)}–${r1(b.t)} s).`;
}

// ------------------------------------------------------ 3. steering response
// Request = the mapped input sent to the game (stick_request, wheel) or the
// pad's stick (pad_x, controller); game = game_input; front = front_est_deg (a
// rack estimate, not both front wheel angles).
function steeringResponse(data) {
  const res = { label: 'Steering response', bands: [], notes: [], kind: 'request modeled; game input observed; front angle estimated' };
  const usable = data.filter(d => d.raw.steer_valid === 1 && !d.airborne);
  if (usable.length < 50) { res.unavailable = 'No rows with a valid game steering reading.'; return res; }
  const dts = usable.filter(d => !d.gap).map(d => d.dt);
  res.sampleMs = r1(median(dts) * 1000);
  const req = d => d.device ? d.raw.pad_x : d.raw.stick_request;
  const events = [];
  // A sustained change: the request moves by 0.15+ within 0.2 s and stays for 0.15 s.
  for (let i = 1; i < usable.length - 12; ++i) {
    const a = usable[i - 1], b = usable[i];
    if (b.gap || !fin(req(a)) || !fin(req(b))) continue;
    let j = i, moved = 0;
    while (j < usable.length - 1 && !usable[j + 1].gap && usable[j + 1].t - b.t <= 0.2) { ++j; moved = req(usable[j]) - req(a); if (abs(moved) >= 0.15) break; }
    if (abs(moved) < 0.15 || abs(req(b) - req(a)) < 0.02) continue;
    const dir = Math.sign(moved);
    // reject ambiguous: reverses within 0.4 s
    let ambiguous = false;
    for (let k = j; k < usable.length && usable[k].t - b.t <= 0.4; ++k) if (usable[k].gap || Math.sign(req(usable[k]) - req(usable[j])) === -dir && abs(req(usable[k]) - req(usable[j])) > 0.1) { ambiguous = true; break; }
    if (ambiguous) { i = j; continue; }
    const onset = (f, from, noise) => {
      const base = f(usable[from - 1]);
      for (let k = from; k < usable.length && usable[k].t - usable[from].t <= 1.0; ++k) {
        if (usable[k].gap) return NaN;
        const v = f(usable[k]);
        if (fin(v) && fin(base) && Math.sign(v - base) === dir && abs(v - base) > noise) return usable[k].t;
      }
      return NaN;
    };
    const tReq = b.t;
    const tGame = onset(d => d.raw.game_input, i, 0.03);
    const tFront = onset(d => d.raw.front_est_deg, i, 0.5);
    events.push({ t: tReq, device: b.device, kmh: b.kmh, toGame: tGame - tReq, gameToFront: tFront - tGame, ret: abs(req(usable[j])) < abs(req(a)) });
    i = j + 6;
  }
  for (const device of [0, 1]) for (const [name, lo, hi] of [['0–30 km/h', 0, 30], ['30–80 km/h', 30, 80], ['80+ km/h', 80, 1e9]]) {
    for (const ret of [false, true]) {
      const e = events.filter(x => x.device === device && x.kmh >= lo && x.kmh < hi && x.ret === ret);
      if (!e.length) continue;
      const g = e.map(x => x.toGame).filter(x => fin(x) && x >= 0), f = e.map(x => x.gameToFront).filter(x => fin(x) && x >= 0);
      res.bands.push({ device: device ? 'controller' : 'wheel', speed: name, kind: ret ? 'return to centre' : 'turn-in', changes: e.length,
        requestToGameMs: g.length ? Math.round(median(g) * 1000) : null, gameSamples: g.length,
        gameToFrontMs: f.length ? Math.round(median(f) * 1000) : null, frontSamples: f.length });
    }
  }
  res.notes.push(`Uncertainty is about one sample interval (≈${res.sampleMs} ms). Changes that reverse within 0.4 s are rejected as ambiguous. A centred stick alone does not show the wheels are straight.`);
  return res;
}

// --------------------------------------------------------- 4. self-alignment
function selfAlignment(data) {
  const res = { label: 'Self-alignment (force feedback)', notes: [], kind: 'target and requested force modeled (Wheel Bridge output, not measured motor torque); rim observed' };
  const ffb = data.filter(d => !d.gap && d.device === 0 && fin(d.raw.rim_target_deg) && fin(d.raw.rim_deg) && d.raw.limit >= 0);
  if (ffb.length < 50) { res.unavailable = 'No force-feedback rows (wheel driving with force feedback on).'; return res; }
  const time = ffb.reduce((s, d) => s + d.dt, 0);
  const clipT = ffb.filter(d => d.raw.limit === 1).reduce((s, d) => s + d.dt, 0);
  res.ffbSeconds = r1(time); res.clippingPct = r1(100 * clipT / time);
  const pre = ffb.filter(d => fin(d.raw.force_pre_limit));
  if (pre.length) res.preLimitOverPct = r1(100 * pre.filter(d => abs(d.raw.force_pre_limit) > abs(d.raw.force_request) + 0.02).length / pre.length);
  // Unwind episodes: the rim moves back toward the target from 20 deg or more of error.
  const episodes = [];
  let ep = null;
  for (let i = 1; i < ffb.length; ++i) {
    const d = ffb[i], p = ffb[i - 1];
    const err = d.raw.rim_target_deg - d.raw.rim_deg, perr = p.raw.rim_target_deg - p.raw.rim_deg;
    const vel = (d.raw.rim_deg - p.raw.rim_deg) / d.dt;
    if (!ep && abs(perr) >= 20 && Math.sign(vel) === Math.sign(perr) && abs(vel) > 60) ep = { start: p, err0: perr, flips: 0, peakOver: 0, half: NaN, grip: false };
    if (ep) {
      if (Math.sign(err) !== Math.sign(ep.err0) && abs(err) > 2) { ep.peakOver = Math.max(ep.peakOver, abs(err)); if (Math.sign(perr) === Math.sign(ep.err0)) ep.flips++; }
      if (Math.sign(err) === Math.sign(ep.err0) && Math.sign(perr) !== Math.sign(ep.err0) && abs(perr) > 2) ep.flips++;
      if (!fin(ep.half) && abs(err) <= abs(ep.err0) / 2) ep.half = d.t - ep.start.t;
      if (d.raw.front_use > 0.95) ep.grip = true;
      if (d.t - ep.start.t > 1.5) { episodes.push(ep); ep = null; }
    }
  }
  res.unwinds = episodes.length;
  res.halfTimeMs = episodes.length ? Math.round(median(episodes.map(e => e.half).filter(fin)) * 1000) : null;
  res.overshoots = episodes.filter(e => e.peakOver > 5).length;
  res.oscillations = episodes.filter(e => e.flips >= 2).length;
  res.slowUnwinds = episodes.filter(e => !(e.half <= 0.6)).length;
  res.atGripLimit = episodes.filter(e => e.grip).length;
  res.notes.push('Baseline only: this build does not change the force curve. Requested force is Wheel Bridge\'s output, not measured motor torque.');
  return res;
}

// ------------------------------------------------------------------ slides
// Same rules as the in-game meter (Drift2.h, scoring 2): enter at 10 deg and
// 20 km/h moving forward, hold down to 7 deg, a link needs 0.16 s at 12 deg
// the other way, ends 1.5 s after it stops; spins, impacts and gaps are
// separate outcomes.
function slides(data) {
  const res = { label: 'Slides', list: [], kind: 'sideslip estimated from observed velocity' };
  let run = null, dwell = 0;
  const finish = (how, d) => {
    if (run && run.held > 0.25) {
      const angles = run.rows.map(x => abs(x.slip)).filter(fin);
      const firstT = run.rows[0].t;
      const pre = data.filter(x => x.t >= firstT - 3 && x.t <= firstT && x.device === run.rows[0].device);
      res.list.push({
        start: r1(firstT), held: r1(run.held), device: run.rows[0].device ? 'controller' : 'wheel',
        entryKmh: Math.round(run.rows[0].kmh), exitKmh: Math.round(run.rows.at(-1).kmh),
        sustained: [Math.round(quantile(angles, .1)), Math.round(quantile(angles, .9))], peak: Math.round(Math.max(...angles)),
        transitions: run.links, corrections: run.corrections, outcome: how,
        donut: run.held > 4 && run.links === 0 && run.yawSum > 300 && run.rows[0].kmh < 45,
        evidence: evidenceLine(run.rows),
        lead: pre.filter((x, i) => i % 3 === 0).map(x => ({ t: r1(x.t - firstT), slip: r1(x.slip), thr: fin(x.throttle) ? pct(x.throttle) : null, steer: fin(x.steer) ? r1(x.steer * 100) : null })),
      });
    }
    run = null; dwell = 0;
  };
  for (const d of data) {
    if (d.gap || !fin(d.slip)) { if (run) finish('interrupted', d); continue; }
    if (d.impact) { if (run) finish('impact', d); continue; }
    const a = abs(d.slip);
    if (run && ((d.fwd < -2 && d.kmh > 20) || (a > 100 && d.kmh > 8) || (d.fwd < -0.5 && a > 60))) { run.rows.push(d); finish('spin', d); continue; }
    const sliding = d.fwd > 2 && d.kmh >= 20 && a >= (run && run.sliding ? 7 : 10) && a <= 90;
    if (!sliding) {
      if (run) {
        run.sliding = false; run.gap += d.dt;
        if (d.kmh < 12 && d.fwd < 2) finish('stopped', d);
        else if (run.gap >= 1.5) finish(run.peak > 60 ? 'recovered' : 'controlled exit', d);
      }
      continue;
    }
    const sign = Math.sign(d.slip);
    if (!run) run = { rows: [], held: 0, gap: 0, peak: 0, links: 0, dir: sign, sliding: true, corrections: 0, yawSum: 0, lastSteerDir: 0 };
    run.sliding = true; run.gap = 0;
    if (sign !== run.dir && a >= 12) { dwell += d.dt; if (dwell >= 0.16) { run.dir = sign; run.links++; dwell = 0; } } else dwell = 0;
    // steering corrections: changes of steering direction of 10% or more
    if (run.rows.length) {
      const ds = (fin(d.steer) ? d.steer : 0) - (fin(run.rows.at(-1).steer) ? run.rows.at(-1).steer : 0);
      if (abs(ds) > 0.02) { const sd = Math.sign(ds); if (run.lastSteerDir && sd !== run.lastSteerDir) run.corrections++; run.lastSteerDir = sd; }
    }
    if (fin(d.yaw)) run.yawSum += abs(d.yaw) * d.dt;
    run.peak = Math.max(run.peak, a); run.held += d.dt; run.rows.push(d);
  }
  if (run) finish('interrupted', null);
  return res;
}

// ------------------------------------------------------------- one session
function analyze(csv, name) {
  const { keys, rows } = parse(csv);
  const out = { name, rows: rows.length, schema: keys.includes('schema') ? rows.find(r => fin(r.schema))?.schema || 2 : 1 };
  if (!rows.length || !keys.includes('seconds')) return { ...out, error: 'Not a Wheel Bridge session recording.' };
  if (!has(keys, ['forward_ms', 'right_ms', 'motion_valid'])) return { ...out, error: 'This recording has no motion channels (record with Record drive).' };
  const data = prepare(rows, keys);
  out.seconds = r1(data.at(-1).t - data[0].t);
  out.devices = { wheel: data.filter(d => d.device === 0).length, controller: data.filter(d => d.device === 1).length };
  out.gaps = data.filter((d, i) => i && d.gap).length;
  out.dropped = rows.reduce((m, r) => Math.max(m, fin(r.dropped_rows) ? r.dropped_rows : 0), 0);
  out.sampleMs = r1(median(data.filter(d => !d.gap).map(d => d.dt)) * 1000);
  out.differential = differential(data);
  out.recovery = tyreRecovery(data);
  out.steering = steeringResponse(data);
  out.alignment = selfAlignment(data);
  out.slides = slides(data);
  return out;
}

// --------------------------------------------------------------- the report
const esc = s => String(s).replace(/[&<>]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' }[c]));
const v = x => x === null || x === undefined || (typeof x === 'number' && !fin(x)) ? '—' : esc(x);
function table(head, rows) {
  return `<table><tr>${head.map(h => `<th>${esc(h)}</th>`).join('')}</tr>${rows.map(r => `<tr>${r.map(c => `<td>${v(c)}</td>`).join('')}</tr>`).join('')}</table>`;
}
function spark(lead) {
  if (!lead || lead.length < 2) return '';
  const w = 220, h = 60, x = t => (t + 3) / 3 * w;
  const line = (f, scale, off) => lead.filter(p => fin(f(p))).map((p, i) => `${i ? 'L' : 'M'}${x(p.t).toFixed(1)},${(off - f(p) * scale).toFixed(1)}`).join(' ');
  return `<svg width="${w}" height="${h}" viewBox="0 0 ${w} ${h}"><path d="${line(p => p.slip, 0.25, 30)}" stroke="#ff7a3d" fill="none"/>` +
    `<path d="${line(p => p.thr, 0.25, 55)}" stroke="#2ee66b" fill="none"/><path d="${line(p => p.steer, 0.2, 30)}" stroke="#e8ecf2" fill="none" opacity=".7"/></svg>`;
}
function renderSession(s) {
  if (s.error) return `<section><h2>${esc(s.name)}</h2><p class="bad">${esc(s.error)}</p></section>`;
  let h = `<section><h2>${esc(s.name)}</h2><p>${v(s.seconds)} s, ${s.rows} rows (schema ${s.schema}), sample ≈${v(s.sampleMs)} ms. Wheel rows ${s.devices.wheel}, controller rows ${s.devices.controller}. Gaps ${s.gaps}. Dropped rows ${s.dropped}.</p>`;
  const sl = s.slides;
  h += `<h3>${esc(sl.label)} <span class="k">${esc(sl.kind)}</span></h3>`;
  h += sl.list.length ? table(['Start s', 'Device', 'Held s', 'Entry km/h', 'Exit km/h', 'Held angle °', 'Peak °', 'Transitions', 'Corrections', 'Outcome', 'Lead-up (3 s)'],
    sl.list.map(x => [x.start, x.device, x.held, x.entryKmh, x.exitKmh, `${x.sustained[0]}–${x.sustained[1]}`, x.peak, x.transitions, x.corrections, x.outcome + (x.donut ? ' (donut)' : ''), '']))
    .replace(/<td>—<\/td><\/tr>/g, () => '<td>__SPARK__</td></tr>') : '<p>No slides.</p>';
  sl.list.forEach(x => { h = h.replace('__SPARK__', spark(x.lead)); });
  const ev = sl.list.map(x => x.evidence).filter(Boolean);
  if (ev.length) h += `<ul>${ev.map(e => `<li>${esc(e)}</li>`).join('')}</ul>`;
  const rc = s.recovery;
  h += `<h3>${esc(rc.label)} <span class="k">${esc(rc.kind)}</span></h3>`;
  h += rc.events.length ? table(['Start s', 'Device', 'Seconds', 'Entry km/h', 'Peak slip °', 'Throttle', 'Wheelspin settles s', 'Body straightens s', 'Flags', 'Ended'],
    rc.events.map(e => [e.start, e.device, e.seconds, e.entryKmh, e.peakSlip, e.throttle, e.spinSettles, e.bodyStraightens, e.flags.join(', ') || 'none', e.ended])) : '<p>No events at 15° or more.</p>';
  h += rc.notes.map(n => `<p class="n">${esc(n)}</p>`).join('');
  const st = s.steering;
  h += `<h3>${esc(st.label)} <span class="k">${esc(st.kind)}</span></h3>`;
  h += st.unavailable ? `<p>${esc(st.unavailable)}</p>` : (st.bands.length ? table(['Device', 'Speed', 'Change', 'Changes', 'Request→game ms', 'n', 'Game→front ms', 'n'],
    st.bands.map(b => [b.device, b.speed, b.kind, b.changes, b.requestToGameMs, b.gameSamples, b.gameToFrontMs, b.frontSamples])) : '<p>No clear steering changes.</p>') + st.notes.map(n => `<p class="n">${esc(n)}</p>`).join('');
  const al = s.alignment;
  h += `<h3>${esc(al.label)} <span class="k">${esc(al.kind)}</span></h3>`;
  h += al.unavailable ? `<p>${esc(al.unavailable)}</p>` : table(['FFB s', 'Clipping %', 'Over the limit before clipping %', 'Unwinds', 'Half-way ms', 'Overshoot', 'Oscillation', 'Slow (>0.6 s)', 'At front grip limit'],
    [[al.ffbSeconds, al.clippingPct, al.preLimitOverPct, al.unwinds, al.halfTimeMs, al.overshoots, al.oscillations, al.slowUnwinds, al.atGripLimit]]) + al.notes.map(n => `<p class="n">${esc(n)}</p>`).join('');
  const df = s.differential;
  h += `<h3>${esc(df.label)} <span class="k">${esc(df.kind || '')}</span></h3>`;
  h += df.unavailable ? `<p>${esc(df.unavailable)}</p>` : table(['Axle', 'Rows', 'Drive R−L (raw, median)', 'IQR', 'Wheel speed R−L rad/s', 'r: wheel speed', 'r: steering', 'r: load', 'r: throttle'],
    Object.entries(df.axles).map(([k, a]) => [k, a.rows, a.driveDiffMedianRaw, `${a.driveDiffIqrRaw[0]} … ${a.driveDiffIqrRaw[1]}`, a.wheelSpeedDiffMedian, a.corrDriveVsWheelSpeed, a.corrDriveVsSteer, a.corrDriveVsLoad, a.corrDriveVsThrottle])) +
    (df.frontShare ? `<p>Front drive share on throttle: median ${df.frontShare.median}% (IQR ${df.frontShare.iqr[0]}–${df.frontShare.iqr[1]}%, ${df.frontShare.rows} rows).</p>` : '') + df.notes.map(n => `<p class="n">${esc(n)}</p>`).join('');
  return h + '</section>';
}
function renderReport(sessions) {
  return `<!doctype html><meta charset="utf-8"><title>Wheel Bridge drive report</title><style>
body{font:14px system-ui,sans-serif;background:#0e1116;color:#e8ecf2;margin:24px;max-width:1200px}h1{color:#ff9060}h2{border-bottom:1px solid #333;padding-bottom:4px}
h3{margin-top:22px}.k{font-size:11px;color:#8890a0;font-weight:normal;margin-left:8px}table{border-collapse:collapse;margin:6px 0}td,th{border:1px solid #2a2e36;padding:3px 7px;text-align:right}
th{background:#161b24;color:#b8c0d0}.n{color:#8890a0;font-size:12px;margin:3px 0}.bad{color:#ff6a6a}svg{background:#161b24;vertical-align:middle}</style>
<h1>Wheel Bridge drive report</h1><p class="n">Orange: sideslip, green: throttle, white: steering, over the 3 s before each slide. Labels: observed = read from the game; estimated = derived by Wheel Bridge; modeled = Wheel Bridge's own output.</p>
${sessions.map(renderSession).join('')}`;
}

const api = { parse, prepare, analyze, renderReport, slides, tyreRecovery, steeringResponse, selfAlignment, differential };
if (typeof module !== 'undefined' && module.exports) module.exports = api;
else root.DriveAnalysis = api;

if (typeof require !== 'undefined' && typeof module !== 'undefined' && require.main === module) {
  const fs = require('fs');
  const [outFile, ...inputs] = process.argv.slice(2);
  if (!outFile || !inputs.length) { console.log('node tools/drive-analysis.js report.html Name=session.csv [...]'); process.exit(1); }
  const sessions = inputs.map(a => { const [n, f] = a.includes('=') ? a.split('=') : [a, a]; return analyze(fs.readFileSync(f, 'utf8'), n); });
  fs.writeFileSync(outFile, renderReport(sessions));
  for (const s of sessions) console.log(JSON.stringify({ name: s.name, seconds: s.seconds, slides: s.slides?.list.map(x => [x.start, x.outcome, x.held, x.peak]), recovery: s.recovery?.events.length, steering: s.steering?.bands?.length, alignment: s.alignment && { clip: s.alignment.clippingPct, unwinds: s.alignment.unwinds } }));
}
})(typeof window !== 'undefined' ? window : globalThis);
