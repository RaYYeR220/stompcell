#!/usr/bin/env node
// Builds the Stompcell site into web/dist.
//
//   node web/build.mjs
//
// Every number on the site comes from here: the recorded QNX runs in results/
// (report.json, trace.csv, target.txt, compare.json), the engine's own constants
// read from the C sources, the comparison's thresholds read from
// scripts/compare.py, and the test count from tests/*.c. Pages are templates:
// {{key}} is replaced by a formatted value (HTML-escaped), {{{key}}} by
// generated HTML. An unknown key fails the build, so a number can never be
// typed by hand and silently drift.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const WEB = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(WEB, '..');
const SRC = path.join(WEB, 'src');
const DIST = process.argv[2] ? path.resolve(process.argv[2]) : path.join(WEB, 'dist'); // node web/build.mjs [out-dir]
const REPO = 'https://github.com/RaYYeR220/stompcell';
const BLOB = `${REPO}/blob/main`;
const STAGES = ['gate', 'amp', 'cab', 'delay', 'reverb'];
const H_NAMES = ['live', 'benched', 'down', 'recovering'];
const RUNS = {
  fault: path.join(ROOT, 'results', 'qnx-qemu-fault-run'),
  clean: path.join(ROOT, 'results', 'qnx-qemu-clean-run'),
};
// the same faults played with three fallbacks: the spine's warm copy, a dry bypass, nothing
const CMP_DIR = path.join(ROOT, 'results', 'qnx-qemu-compare');
const CMP = ['same', 'dry', 'mute'];

const fail = (msg) => { throw new Error(msg); };
const read = (p) => fs.readFileSync(p, 'utf8');
const rel = (p) => path.relative(ROOT, p).replace(/\\/g, '/');

// ---------------------------------------------------------------- engine constants (from the C sources)
function cdefine(file, name) {
  const m = read(path.join(ROOT, file)).match(new RegExp(`#define\\s+${name}\\s+([0-9.]+)`));
  return m ? Number(m[1]) : fail(`${name} not found in ${file}`);
}
function cfield(file, name) {
  const m = read(path.join(ROOT, file)).match(new RegExp(`\\.${name}\\s*=\\s*([0-9.]+)`));
  return m ? Number(m[1]) : fail(`.${name} not found in ${file}`);
}
const K = {
  rate: cdefine('include/stompcell/sc_types.h', 'SC_RATE'),
  block: cdefine('include/stompcell/sc_types.h', 'SC_BLOCK'),
  firTaps: cdefine('core/stages.c', 'FALLBACK_CAB_TAPS'),
  hangNs: cdefine('qnx/spine/rt.c', 'SC_HANG_NS'), // "20000000ull": the match stops at the suffix
  misses: cfield('core/fsm.c', 'max_consecutive_misses'),
  benchBlocks: cfield('core/fsm.c', 'bench_periods'),
  xfadeBlocks: cfield('core/fsm.c', 'recover_periods'),
  killAfter: cfield('core/fsm.c', 'kill_after_benches'),
};
{
  const m = read(path.join(ROOT, 'core/stages.c')).match(/BUDGET_NS\[SC_N_STAGES\]\s*=\s*\{([^}]*)\}/);
  if (!m) fail('BUDGET_NS not found in core/stages.c');
  K.budgetsUs = m[1].split(',').map((s) => Number(s.trim()) / 1000);
}
// parameter ranges: F("amp.input_db", amp_input_db, -40.0f, 40.0f)
const PARAM_RANGE = {};
for (const m of read(path.join(ROOT, 'core/preset.c')).matchAll(/F\("([a-z_.]+)",\s*[a-z_]+,\s*(-?[0-9.]+)f,\s*(-?[0-9.]+)f\)/g))
  PARAM_RANGE[m[1]] = [Number(m[2]), Number(m[3])];
function readPreset(name) {
  const p = path.join(ROOT, 'assets', 'presets', `${name}.preset`);
  const out = {};
  for (const line of read(p).split(/\r?\n/)) {
    const m = line.match(/^\s*([a-z_.]+)\s*=\s*(\S+)/);
    if (m) out[m[1]] = m[2];
  }
  return out;
}
const PERIOD_US = (K.block / K.rate) * 1e6;
const BPS = K.rate / K.block;

// ---------------------------------------------------------------- runs
function readTrace(file) {
  const lines = read(file).trim().split(/\r?\n/);
  const hdr = lines[0].split(',');
  const col = (name) => { const i = hdr.indexOf(name); if (i < 0) fail(`${rel(file)}: no column ${name}`); return i; };
  const n = lines.length - 1;
  const ix = {
    block: col('block'), spine: col('spine_us'), wake: col('wake_us'), rin: col('rms_in'), rout: col('rms_out'),
    r: STAGES.map((s) => col('r_' + s)), h: STAGES.map((s) => col('h_' + s)),
    rtt: STAGES.map((s) => col('rtt_' + s)), g: STAGES.map((s) => col('g_' + s)),
  };
  const t = {
    n, spine: new Uint16Array(n), wake: new Uint16Array(n), rin: new Float64Array(n), rout: new Float64Array(n),
    r: STAGES.map(() => new Uint8Array(n)), h: STAGES.map(() => new Uint8Array(n)),
    rtt: STAGES.map(() => new Uint16Array(n)), g8: STAGES.map(() => new Uint8Array(n)),
  };
  for (let b = 0; b < n; b++) {
    const v = lines[b + 1].split(',');
    if (Number(v[ix.block]) !== b) fail(`${rel(file)}: row ${b} has block ${v[ix.block]}`);
    t.spine[b] = Number(v[ix.spine]); t.wake[b] = Number(v[ix.wake]);
    t.rin[b] = Number(v[ix.rin]); t.rout[b] = Number(v[ix.rout]);
    for (let k = 0; k < 5; k++) {
      t.r[k][b] = Number(v[ix.r[k]]); t.h[k][b] = Number(v[ix.h[k]]);
      t.rtt[k][b] = Number(v[ix.rtt[k]]); t.g8[k][b] = Math.round(Number(v[ix.g[k]]) * K.xfadeBlocks);
    }
  }
  return t;
}

function loadRun(dir) {
  const report = JSON.parse(read(path.join(dir, 'report.json')));
  const trace = readTrace(path.join(dir, 'trace.csv'));
  if (report.blocks !== trace.n) fail(`${rel(dir)}: report says ${report.blocks} blocks, trace has ${trace.n}`);
  STAGES.forEach((s, k) => {
    if (report.stages[s].budget_us !== K.budgetsUs[k]) fail(`${rel(dir)}: ${s} budget ${report.stages[s].budget_us} != core/stages.c ${K.budgetsUs[k]}`);
  });
  const target = fs.existsSync(path.join(dir, 'target.txt')) ? read(path.join(dir, 'target.txt')) : null;
  return { dir, report, trace, target, episodes: classify(trace, report), derived: derive(trace, report) };
}

// Contiguous stretches where a stage is not live-and-ok. Faults are matched to
// the report's injected faults; any other stretch with a bench is a stall of
// the whole guest (several cells benched together for being late).
function stageEpisodes(t, k) {
  const eps = []; let cur = null, ph = -1;
  for (let b = 0; b < t.n; b++) {
    const h = t.h[k][b], r = t.r[k][b], ok = h === 0 && r === 0;
    if (!ok && !cur) cur = { stage: STAGES[k], k, b0: b, res: new Set(), benches: 0, carried: 0, killedAt: -1 };
    if (cur) {
      if (ok) { cur.end = b; eps.push(cur); cur = null; }
      else {
        cur.res.add(r);
        if (h === 1 && ph !== 1) { cur.benches++; if (cur.benches >= K.killAfter && cur.killedAt < 0) cur.killedAt = b; }
        if (t.g8[k][b] === 0) cur.carried++;
      }
    }
    ph = h;
  }
  if (cur) { cur.end = t.n; eps.push(cur); }
  return eps;
}
function classify(t, report) {
  const per = STAGES.map((_, k) => stageEpisodes(t, k));
  const faults = (report.faults || []).map((f) => {
    const k = STAGES.indexOf(f.stage), fb = Math.round(f.at * BPS);
    const ep = per[k].find((e) => e.b0 >= fb - 1 && e.b0 <= fb + 40) || fail(`no episode for fault ${f.stage} ${f.kind} at ${f.at}`);
    ep.fault = true;
    return { stage: f.stage, kind: f.kind, b0: ep.b0, end: ep.end, fb, carried: ep.carried, pid: f.pid, at: f.at,
      killedAt: ep.killedAt, handbackUs: (ep.end - fb) * PERIOD_US };
  });
  const benched = per.flat().filter((e) => !e.fault && e.benches > 0).sort((a, b) => a.b0 - b.b0);
  const stalls = [];
  for (const e of benched) {
    const g = stalls[stalls.length - 1];
    if (g && e.b0 <= g.end + 40) { g.end = Math.max(g.end, e.end); g.b0 = Math.min(g.b0, e.b0); g.stages.add(e.stage); g.carried = Math.max(g.carried, e.carried); }
    else stalls.push({ stage: 'all', kind: 'stall', b0: e.b0, end: e.end, stages: new Set([e.stage]), carried: e.carried });
  }
  const kills = per.flat().filter((e) => e.killedAt >= 0).map((e) => ({ stage: e.stage, block: e.killedAt }));
  return { faults, stalls: stalls.map((s) => ({ ...s, stages: STAGES.filter((x) => s.stages.has(x)) })), kills };
}

// late results count as "near" a spine overrun within this window, either side
const NEAR_MS = 50;
const pct = (arr, p) => { const v = Array.from(arr).sort((a, b) => a - b); return v.length ? v[Math.min(v.length - 1, Math.floor(p * v.length))] : 0; };
function derive(t, report) {
  const over = Array.from(t.spine, (x) => x > PERIOD_US);
  const W = Math.round((NEAR_MS / 1000) * BPS);
  const nearOver = new Uint8Array(t.n);
  over.forEach((o, b) => { if (o) for (let j = Math.max(0, b - W); j <= Math.min(t.n - 1, b + W); j++) nearOver[j] = 1; });
  let late = 0, lateNear = 0;
  for (let k = 0; k < 5; k++) for (let b = 0; b < t.n; b++) if (t.r[k][b] === 1) { late++; if (nearOver[b]) lateNear++; }
  const stages = STAGES.map((s, k) => {
    const rtt = Array.from(t.rtt[k]).filter((x) => x > 0);
    let ok = 0, lt = 0, dead = 0, garb = 0, skip = 0, benched = 0, recovered = 0, carried = 0;
    for (let b = 0; b < t.n; b++) {
      const r = t.r[k][b], h = t.h[k][b], ph = b ? t.h[k][b - 1] : 2;
      if (r === 0) ok++; else if (r === 1) lt++; else if (r === 2) dead++; else if (r === 3) garb++; else skip++;
      if (h === 1 && ph !== 1) benched++;
      if (h === 0 && ph === 3) recovered++;
      if (t.g8[k][b] === 0) carried++;
    }
    const rep = report.stages[s];
    // the trace and the report are written by the same run: they must agree
    for (const [name, a, b] of [['ok', ok, rep.ok], ['late', lt, rep.late], ['dead', dead, rep.dead], ['garbage', garb, rep.garbage],
      ['skipped', skip, rep.skipped], ['benched', benched, rep.benched], ['recovered', recovered, rep.recovered]])
      if (a !== b) fail(`${s}.${name}: trace ${a} != report ${b}`);
    return { stage: s, rttP50: pct(rtt, 0.5), rttP99: pct(rtt, 0.99), rttMax: rtt.length ? Math.max(...rtt) : 0, carried };
  });
  let anyCarried = 0, silent = 0;
  for (let b = 0; b < t.n; b++) {
    if (STAGES.some((_, k) => t.g8[k][b] === 0)) anyCarried++;
    if (t.rout[b] === 0 && t.rin[b] > 1e-4) silent++;
  }
  // The report counts blocks of exact zeros. The trace prints rms_out to 6 decimals, so with a dry or muted
  // fallback a block of faint delay tails also reads 0 there; with the warm copy both counts must agree.
  const muted = report.fallback && report.fallback !== 'same';
  if (muted ? silent < report.silent_blocks : silent !== report.silent_blocks)
    fail(`silent blocks: trace ${silent} != report ${report.silent_blocks}`);
  return {
    spineP50: pct(t.spine, 0.5), spineP99: pct(t.spine, 0.99), spineMax: Math.max(...t.spine),
    wakeP50: pct(t.wake, 0.5), wakeMax: Math.max(...t.wake),
    overruns: over.filter(Boolean).length,
    overrunsByWake: over.filter((o, b) => o && t.spine[b] - t.wake[b] <= PERIOD_US).length,
    late, lateNear, anyCarried, stages,
  };
}

const fault = loadRun(RUNS.fault);
const clean = loadRun(RUNS.clean);
if (fault.report.preset !== clean.report.preset) fail('the two runs use different presets');
for (let b = 0; b < fault.trace.n; b++) if (fault.trace.rin[b] !== clean.trace.rin[b]) fail('the two runs have different input');
if (fault.report.silent_blocks !== 0) fail('the headline says zero dropouts, but the fault run has silent blocks');
if (fault.derived.overruns !== fault.report.spine_overruns) fail('overruns: trace and report disagree');
const qnxVersion = (fault.target && fault.target.match(/QNX \S+ (\d+\.\d+)/)) ? fault.target.match(/QNX \S+ (\d+\.\d+)/)[1] : fail('no QNX version in target.txt');
const tickHz = (fault.target && fault.target.match(/clock_freq:(\d+)/)) ? Number(fault.target.match(/clock_freq:(\d+)/)[1]) : fail('no clock_freq in target.txt');

// ---------------------------------------------------------------- the fallback comparison (results/qnx-qemu-compare)
// compare.json is written by scripts/compare.py; the thresholds its numbers rest on are read from that
// script, the way the engine's constants are read from the C sources.
const cmpPy = read(path.join(ROOT, 'scripts', 'compare.py'));
const pyNum = (re, what) => { const m = cmpPy.match(re); return m ? Number(m[1]) : fail(`${what} not found in scripts/compare.py`); };
const CK = {
  block: pyNum(/^BLOCK\s*=\s*(\d+)/m, 'BLOCK'),
  rate: pyNum(/^RATE\s*=\s*(\d+)/m, 'RATE'),
  dropDb: -pyNum(/xb\s*<\s*rb\s*\*\s*10\s*\*\*\s*\((-\d+)\s*\/\s*10\)/, 'the dropout threshold'),
  loudDb: pyNum(/loud\s*=\s*rb\s*>\s*10\s*\*\*\s*\((-\d+)\s*\/\s*10\)/, 'the level floor for dropouts'),
  dipSamples: pyNum(/w\s*=\s*(\d+)\s*\/\/\s*BLOCK/, 'the worst-dip window'),
  afterS: pyNum(/\(b\s*\+\s*([0-9.]+)\)\s*\*\s*RATE/, 'the fault window tail'),
};
if (CK.block !== K.block || CK.rate !== K.rate) fail('scripts/compare.py: BLOCK or RATE differs from sc_types.h');
const cmpJson = JSON.parse(read(path.join(CMP_DIR, 'compare.json')));
const cmp = Object.fromEntries(CMP.map((n) => [n, loadRun(path.join(CMP_DIR, n))]));
// "amp:kill@3.0 cab:hang@7.0 reverb:garbage@9.5-10.0"
const cmpFaults = String(cmpJson.faults || '').trim().split(/\s+/).map((f) => {
  const m = f.match(/^([a-z]+):([a-z]+)@([0-9.]+)(?:-([0-9.]+))?$/) || fail(`compare.json: cannot read the fault "${f}"`);
  return { stage: m[1], kind: m[2], a: Number(m[3]), b: m[4] ? Number(m[4]) : Number(m[3]) };
});
{
  const sig = (faults) => (faults || []).map((f) => `${f.stage}:${f.kind}@${f.at}`).join(' ');
  const want = cmpFaults.map((f) => `${f.stage}:${f.kind}@${f.a}`).join(' ');
  // the hero plays the fault run and the muted run on one timeline: same faults at the same times
  if (sig(fault.report.faults) !== want) fail(`compare.json faults "${want}" != the fault run's "${sig(fault.report.faults)}"`);
  for (const n of CMP) {
    const run = cmp[n], r = run.report, where = rel(run.dir);
    if (!cmpJson.runs || !cmpJson.runs[n]) fail(`compare.json has no run "${n}"`);
    if (r.fallback !== n) fail(`${where}/report.json: fallback is "${r.fallback}", the folder says "${n}"`);
    if (r.preset !== fault.report.preset) fail(`${where}: preset ${r.preset}, the fault run used ${fault.report.preset}`);
    if (r.blocks !== fault.report.blocks || r.seconds !== fault.report.seconds) fail(`${where}: ${r.blocks} blocks, the fault run has ${fault.report.blocks}`);
    if (sig(r.faults) !== want) fail(`${where}: faults "${sig(r.faults)}" != compare.json "${want}"`);
    // same clip: the per-block input level is identical to the clean run's
    for (let b = 0; b < run.trace.n; b++) if (run.trace.rin[b] !== clean.trace.rin[b]) fail(`${where}: input differs from the clean run at block ${b}`);
  }
  const same = cmpJson.runs.same;
  if (same.dropouts !== 0 || same.dropouts_in_fault_windows !== 0 || same.dropouts_elsewhere !== 0)
    fail(`the site says the warm copy gives zero dropouts, but compare.json counts ${same.dropouts}`);
  if (cmp.same.report.silent_blocks !== 0) fail('the warm-copy comparison run has silent blocks');
  const cmpTarget = read(path.join(CMP_DIR, 'target.txt')).match(/QNX \S+ (\d+\.\d+)/);
  if (!cmpTarget || cmpTarget[1] !== qnxVersion) fail('results/qnx-qemu-compare/target.txt: not the QNX version of the fault run');
}
// Dropouts block by block, for the strips: each run's output level against the recorded fault-free run
// (the clean run), with compare.py's thresholds. compare.py measured against a fault-free render, so the
// counts must agree with compare.json; a few blocks either side of a threshold are tolerated.
const N_CMP = fault.trace.n;
const inWindow = new Uint8Array(N_CMP);
for (const f of cmpFaults) {
  const s0 = Math.floor(f.a * CK.rate), s1 = Math.min(N_CMP * K.block, Math.floor((f.b + CK.afterS) * CK.rate));
  for (let b = Math.floor(s0 / K.block); b <= Math.floor((s1 - 1) / K.block); b++) inWindow[b] = 1;
}
const dropsOf = (t) => {
  const ref = clean.trace.rout, loud = 10 ** (CK.loudDb / 10), k = 10 ** (-CK.dropDb / 10), d = new Uint8Array(t.n);
  for (let b = 0; b < t.n; b++) { const rb = ref[b] ** 2; if (rb > loud && t.rout[b] ** 2 < rb * k) d[b] = 1; }
  return d;
};
const cmpDrops = {};
for (const n of CMP) {
  const d = dropsOf(cmp[n].trace), m = cmpJson.runs[n];
  let inW = 0, all = 0;
  d.forEach((x, b) => { if (x) { all++; if (inWindow[b]) inW++; } });
  const off = Math.max(Math.abs(all - m.dropouts), Math.abs(inW - m.dropouts_in_fault_windows));
  if ((n === 'same' && all) || off > Math.max(2, 0.01 * m.dropouts))
    fail(`${n}: ${all} dropouts (${inW} in the fault windows) from the traces, compare.json says ${m.dropouts} (${m.dropouts_in_fault_windows})`);
  if (off) console.log(`note: ${n}: the traces mark ${all} dropouts, compare.json counts ${m.dropouts}`);
  cmpDrops[n] = d;
}

// tests: every SC_TEST( in tests/*.c; the same tests are built for the host and for the QNX target
const nTests = fs.readdirSync(path.join(ROOT, 'tests')).filter((f) => f.endsWith('.c'))
  .reduce((a, f) => a + (read(path.join(ROOT, 'tests', f)).match(/^\s*SC_TEST\(/gm) || []).length, 0);
if (!nTests) fail('no SC_TEST( found in tests/*.c');

// ---------------------------------------------------------------- data for the hero (port of the design's prep step)
const b64 = (u8) => Buffer.from(u8.buffer, u8.byteOffset, u8.byteLength).toString('base64');
const u8scale = (vals, m) => b64(Uint8Array.from(vals, (v) => Math.min(255, Math.max(0, Math.round((v / (m || 1)) * 255)))));
function rle(t) {
  const out = {};
  STAGES.forEach((s, k) => {
    const seq = []; let prev = '', ph = -1, killed = 0;
    for (let b = 0; b < t.n; b++) {
      const h = t.h[k][b], res = t.r[k][b], g8 = t.g8[k][b];
      if (ph === 3 && h === 1) killed = 1;          // benched again before it was live: the spine kills it
      if (h === 0 || (h === 3 && res === 0)) killed = 0;
      ph = h;
      const key = `${h},${res},${g8},${killed}`;
      if (key !== prev) { seq.push([b, h, res, g8, killed]); prev = key; }
    }
    out[s] = seq;
  });
  return out;
}
const heroEpisodes = (run) => [...run.episodes.faults.map((e) => ({ stage: e.stage, kind: e.kind, b0: e.b0, end: e.end, carried: e.carried })),
  ...run.episodes.stalls.map((e) => ({ stage: 'all', kind: 'stall', b0: e.b0, end: e.end, carried: e.carried, stages: e.stages }))]
  .sort((a, b) => a.b0 - b.b0);
const numWord = (n) => ['zero', 'one', 'two', 'three', 'four', 'five', 'six', 'seven', 'eight', 'nine'][n] || String(n);
const fmt = (n, d = 0) => Number(n).toLocaleString('en-US', { minimumFractionDigits: d, maximumFractionDigits: d });
const seconds = fault.report.seconds;
const rOutMax = Math.max(...fault.trace.rout, ...clean.trace.rout, ...cmp.mute.trace.rout);
const hero = {
  N: fault.trace.n, bps: BPS, periodUs: PERIOD_US, budgets: K.budgetsUs, deadlineUs: K.budgetsUs.reduce((a, b) => a + b, 0),
  xfade: K.xfadeBlocks, misses: K.misses,
  fb: ['same gate', 'A2-Lite · same capture', `FIR ${K.firTaps} taps · same IR`, 'dry', 'dry'],
  source: `QNX ${qnxVersion} in QEMU · ${numWord(STAGES.length)} cell processes + spine · real ${fmt(seconds)} s run`,
  rmsOut: u8scale(fault.trace.rout, rOutMax), rmsIn: u8scale(fault.trace.rin, Math.max(...fault.trace.rin)),
  rle: rle(fault.trace), episodes: heroEpisodes(fault), silent: fault.report.silent_blocks,
  B: { rmsOut: u8scale(clean.trace.rout, rOutMax), rmsIn: u8scale(clean.trace.rin, Math.max(...clean.trace.rin)),
    rle: rle(clean.trace), episodes: heroEpisodes(clean), silent: clean.report.silent_blocks },
  // the same crash with no warm copy: a stage that misses its block plays nothing
  // (its input is the fault run's, checked above, so rmsIn is not repeated)
  C: { rmsOut: u8scale(cmp.mute.trace.rout, rOutMax), rle: rle(cmp.mute.trace), episodes: heroEpisodes(cmp.mute), silent: cmp.mute.report.silent_blocks, fallback: cmp.mute.report.fallback },
};

// ---------------------------------------------------------------- data for the board's replay mode
function replayData(run, name, label) {
  const t = run.trace, rep = run.report;
  const rh = STAGES.map((_, k) => Uint8Array.from(t.r[k], (r, b) => r | (t.h[k][b] << 3)));
  const pids = {};
  for (const f of rep.faults || []) pids[f.stage] = f.pid;
  const silentBlocks = [];
  for (let b = 0; b < t.n; b++) if (t.rout[b] === 0 && t.rin[b] > 1e-4) silentBlocks.push(b);
  return {
    run: name, label, N: t.n, bps: BPS, periodUs: PERIOD_US, stages: STAGES, budgets: K.budgetsUs, preset: rep.preset,
    mode: rep.mode, xfade: K.xfadeBlocks, silentBlocks,
    audio: `/audio/${name}-run.mp3`,
    spine: b64(t.spine), wake: b64(t.wake), rms: u8scale(t.rout, rOutMax), rmsMax: rOutMax,
    cells: STAGES.map((s, k) => ({ stage: s, rh: b64(rh[k]), g8: b64(t.g8[k]), rtt: b64(t.rtt[k]) })),
    kills: run.episodes.kills,
    events: rep.events.map((e) => ({ block: Math.round(e.t * BPS), stage: e.stage, from: e.from, to: e.to })),
    faults: (rep.faults || []).map((f) => ({ stage: f.stage, kind: f.kind, block: Math.round(f.at * BPS), pid: f.pid })),
    episodes: heroEpisodes(run),
    pids,
    totals: { silent: rep.silent_blocks, overruns: rep.spine_overruns, spineMaxUs: rep.spine_max_us,
      stages: Object.fromEntries(STAGES.map((s) => [s, rep.stages[s]])) },
  };
}
const presetValues = readPreset(fault.report.preset);
const BOARD_PARAMS = ['amp.input_db', 'delay.mix', 'reverb.mix', 'out.db'].map((key) => {
  const r = PARAM_RANGE[key] || fail(`no range for ${key} in core/preset.c`);
  return { key, min: r[0], max: r[1], value: Number(presetValues[key] ?? fail(`${key} missing in preset`)) };
});
const meta = {
  qnx: qnxVersion, tickHz, periodUs: PERIOD_US, bps: BPS, block: K.block, rate: K.rate, stages: STAGES, budgets: K.budgetsUs,
  fb: hero.fb, params: BOARD_PARAMS, preset: fault.report.preset, healthNames: H_NAMES, xfade: K.xfadeBlocks, misses: K.misses,
  runs: { fault: { label: 'Fault run', seconds: fault.report.seconds }, clean: { label: 'Clean run', seconds: clean.report.seconds } },
};

// ---------------------------------------------------------------- data for the comparison strips
// One column per CMP_PER blocks: the loudest block's output level (scaled to 0..255 across the four runs),
// how many of its blocks had a stage carried by the fallback, and how many were dropouts.
const CMP_PER = 5, cmpCols = Math.ceil(N_CMP / CMP_PER);
const cmpMax = Math.max(...clean.trace.rout, ...CMP.flatMap((n) => Array.from(cmp[n].trace.rout)));
const colsOf = (fn) => {
  const out = new Uint8Array(cmpCols);
  for (let c = 0; c < cmpCols; c++) { let v = 0; for (let b = c * CMP_PER; b < Math.min(N_CMP, (c + 1) * CMP_PER); b++) v = fn(b, v); out[c] = Math.min(255, Math.round(v)); }
  return b64(out);
};
const envOf = (t) => colsOf((b, v) => Math.max(v, (t.rout[b] / cmpMax) * 255));
const cmpData = {
  N: N_CMP, bps: BPS, per: CMP_PER, seconds: cmp.same.report.seconds,
  windows: cmpFaults.map((f) => [f.a, Math.min(cmp.same.report.seconds, f.b + CK.afterS)]),
  faults: cmpFaults,
  ref: envOf(clean.trace),
  runs: Object.fromEntries(CMP.map((n) => {
    const t = cmp[n].trace;
    return [n, {
      fallback: n, audio: `/audio/compare-${n}.mp3`, dropouts: cmpJson.runs[n].dropouts,
      env: envOf(t),
      carried: colsOf((b, v) => v + (STAGES.some((_, k) => t.g8[k][b] < K.xfadeBlocks) ? 1 : 0)),
      drop: colsOf((b, v) => v + cmpDrops[n][b]),
    }];
  })),
};

// ---------------------------------------------------------------- template values
const T = {};
const put = (k, v) => { T[k] = String(v); };
put('qnx', qnxVersion);
put('k.block', K.block); put('k.rateKHz', fmt(K.rate / 1000)); put('k.periodUs', fmt(PERIOD_US)); put('k.periodMs', fmt(PERIOD_US / 1000, 2));
put('k.bps', fmt(BPS)); put('k.firTaps', K.firTaps); put('k.xfade', K.xfadeBlocks); put('k.misses', K.misses);
put('k.bench', fmt(K.benchBlocks)); put('k.benchMs', fmt((K.benchBlocks * PERIOD_US) / 1000)); put('k.hangMs', fmt(K.hangNs / 1e6));
put('k.deadlineUs', fmt(hero.deadlineUs)); put('k.nearMs', fmt(NEAR_MS));
put('k.tickKHz', fmt(tickHz / 1000)); put('k.tickHz', String(tickHz));
{ // the port the image's bridge serves the site and the API on
  const m = read(path.join(ROOT, 'image', 'slm.custom')).match(/stompcell_bridge\S*\s[^<]*--port\s+(\d+)/);
  put('k.port', m ? m[1] : fail('no bridge --port in image/slm.custom'));
}
put('k.stages', numWord(STAGES.length)); put('k.Stages', numWord(STAGES.length).replace(/^./, (c) => c.toUpperCase()));
STAGES.forEach((s, k) => put(`budget.${s}`, fmt(K.budgetsUs[k])));
put('src', hero.source);
for (const [name, run] of [['run', fault], ['clean', clean]]) {
  const r = run.report, d = run.derived;
  put(`${name}.blocks`, fmt(r.blocks)); put(`${name}.seconds`, fmt(r.seconds)); put(`${name}.silent`, fmt(r.silent_blocks));
  put(`${name}.faults`, fmt((r.faults || []).length)); put(`${name}.overruns`, fmt(r.spine_overruns));
  put(`${name}.spineP50`, fmt(d.spineP50)); put(`${name}.spineP99`, fmt(d.spineP99)); put(`${name}.spineMaxMs`, fmt(r.spine_max_us / 1000, 1));
  put(`${name}.wakeP50`, fmt(d.wakeP50)); put(`${name}.wakeMaxMs`, fmt(d.wakeMax / 1000, 1));
  put(`${name}.overrunsByWake`, fmt(d.overrunsByWake)); put(`${name}.stalls`, fmt(run.episodes.stalls.length));
  put(`${name}.stallsWord`, numWord(run.episodes.stalls.length)); put(`${name}.stallsNoun`, run.episodes.stalls.length === 1 ? 'stall' : 'stalls');
  put(`${name}.anyCarried`, fmt(d.anyCarried)); put(`${name}.lateNearPct`, fmt((100 * d.lateNear) / Math.max(1, d.late)));
  put(`${name}.kills`, fmt(STAGES.reduce((a, s) => a + r.stages[s].kills, 0)));
}
const handedBack = fault.episodes.faults.filter((f) => f.end < fault.trace.n);
put('run.handedBack', fmt(handedBack.length));
for (const f of fault.episodes.faults) {
  put(`fault.${f.kind}.stage`, f.stage); put(`fault.${f.kind}.at`, fmt(f.at, 1));
  put(`fault.${f.kind}.handbackMs`, fmt(f.handbackUs / 1000)); put(`fault.${f.kind}.carried`, fmt(f.carried));
}
// the comparison: thresholds from scripts/compare.py, figures from compare.json, silent blocks from the reports
const dBtxt = (v) => (v <= -100 ? 'silence' : `${v < 0 ? '−' : v > 0 ? '+' : ''}${fmt(Math.abs(v), 1)} dB`);
put('cmp.seconds', fmt(cmp.same.report.seconds)); put('cmp.windowS', fmt(cmpJson.window_seconds, 1));
put('cmp.dropDb', fmt(CK.dropDb)); put('cmp.afterS', fmt(CK.afterS)); put('cmp.dipMs', fmt((CK.dipSamples / CK.rate) * 1000));
for (const n of CMP) {
  const m = cmpJson.runs[n];
  put(`cmp.${n}.in`, fmt(m.dropouts_in_fault_windows)); put(`cmp.${n}.else`, fmt(m.dropouts_elsewhere)); put(`cmp.${n}.all`, fmt(m.dropouts));
  put(`cmp.${n}.dip`, dBtxt(m.worst_dip_db)); put(`cmp.${n}.match`, m.match_db == null ? 'exact' : `${fmt(m.match_db, 1)} dB`);
  put(`cmp.${n}.silent`, fmt(cmp[n].report.silent_blocks));
}
const CMP_KIND = { kill: 'killed', hang: 'hung', garbage: 'returning garbage' };
put('cmp.faults', cmpFaults.map((f) => `${f.stage} ${CMP_KIND[f.kind] || f.kind} ${f.b > f.a ? `from ${fmt(f.a, 1)} to ${fmt(f.b, 1)} s` : `at ${fmt(f.a, 1)} s`}`)
  .join(', ').replace(/, ([^,]*)$/, ' and $1'));
put('tests.count', fmt(nTests));
put('repo', REPO); put('blob', BLOB);
put('pr.jamman', 'http://www.qnx.com/news/pr_4305_4.html');
put('src.studer', 'https://www.reeltoreel.nl/studer/Public/Vista/4_SCore_Live_OperatingInstructions/SCore_Live_Op_0805.pdf');

// the per-cell table under "the numbers"
const esc = (s) => String(s).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
T['table.rows'] = STAGES.map((s, k) => {
  const st = fault.report.stages[s], d = fault.derived.stages[k];
  const cells = [fmt(st.budget_us), fmt(st.ok), fmt(st.late), fmt(st.dead), fmt(st.garbage), fmt(st.benched), fmt(st.kills),
    fmt(st.processes), `${fmt(d.rttP50)} · ${fmt(d.rttP99)}`, fmt(d.carried)];
  return `<tr><th scope="row">${esc(s)}</th>${cells.map((c) => `<td>${esc(c)}</td>`).join('')}</tr>`;
}).join('\n');
// the fault list under "the numbers"
const KIND_TXT = { kill: 'killed (SIGKILL)', hang: 'hung', garbage: 'returned garbage' };
T['faults.list'] = fault.episodes.faults.map((f) =>
  `<li><b>${esc(f.stage)}</b> ${esc(KIND_TXT[f.kind] || f.kind)} at ${esc(fmt(f.at, 1))} s<span>back in ${esc(fmt(f.handbackUs / 1000))} ms · ${esc(fmt(f.carried))} blocks carried by the spine</span></li>`).join('\n');

// the time axis over the comparison strips: seconds, and where each fault starts
{
  const secs = cmp.same.report.seconds, step = secs > 20 ? 5 : 2, pos = (s) => ((s / secs) * 100).toFixed(3);
  const MARK = { kill: 'killed', hang: 'hung', garbage: 'garbage' };
  const ticks = [];
  for (let s = 0; s <= secs + 1e-9; s += step) { const end = s + step > secs + 1e-9; ticks.push(`<span class="tk${end ? ' end' : ''}" style="left:${pos(s)}%">${esc(fmt(s))}${end ? '&nbsp;s' : ''}</span>`); }
  T['cmp.axis'] = ticks.concat(cmpFaults.map((f) =>
    `<span class="fm" style="left:${pos(f.a)}%"><b>${esc(f.stage)}</b><span> ${esc(MARK[f.kind] || f.kind)}</span></span>`)).join('');
}

function render(file, extra = {}) {
  const vals = { ...T, ...extra };
  return read(file).replace(/\{\{\{([a-zA-Z0-9_.]+)\}\}\}|\{\{([a-zA-Z0-9_.]+)\}\}/g, (_, raw, key) => {
    const k = raw || key;
    if (!(k in vals)) fail(`${rel(file)}: unknown template key {{${k}}}`);
    return raw ? vals[k] : esc(vals[k]);
  });
}

// ---------------------------------------------------------------- write dist
fs.rmSync(DIST, { recursive: true, force: true });
const mk = (p) => fs.mkdirSync(p, { recursive: true });
const out = (p, data) => { mk(path.dirname(path.join(DIST, p))); fs.writeFileSync(path.join(DIST, p), data); };
const json = (o) => JSON.stringify(o);

out('index.html', render(path.join(SRC, 'index.html'), {
  'hero.data': json(hero).replace(/</g, '\\u003c'), 'cmp.data': json(cmpData).replace(/</g, '\\u003c') }));
out('board/index.html', render(path.join(SRC, 'board.html'), { 'board.meta': json(meta).replace(/</g, '\\u003c') }));
for (const dir of ['css', 'js']) for (const f of fs.readdirSync(path.join(SRC, dir))) out(`${dir}/${f}`, fs.readFileSync(path.join(SRC, dir, f)));
out('favicon.svg', fs.readFileSync(path.join(SRC, 'favicon.svg')));
// static hosting config travels with the build: `vercel deploy web/dist`
out('vercel.json', fs.readFileSync(path.join(path.dirname(SRC), 'vercel.json')));
out('audio/fault-run.mp3', fs.readFileSync(path.join(RUNS.fault, 'output.mp3')));
out('audio/clean-run.mp3', fs.readFileSync(path.join(RUNS.clean, 'output.mp3')));
for (const n of CMP) out(`audio/compare-${n}.mp3`, fs.readFileSync(path.join(CMP_DIR, n, 'output.mp3')));
// On a static host there is no engine: /api/status answers with this (no cells), so the board
// switches to replay without a failed request. The bridge serves its own /api/status first.
out('api/status', json({ mode: 'replay', engine: null, cells: null }));
out('data/hero.json', json(hero));
out('data/compare.json', json({ ...cmpData, figures: cmpJson.runs, thresholds: CK, silent: Object.fromEntries(CMP.map((n) => [n, cmp[n].report.silent_blocks])) }));
out('data/meta.json', json(meta));
out('data/replay-fault.json', json(replayData(fault, 'fault', 'Fault run: amp killed, cab hung, reverb garbage')));
out('data/replay-clean.json', json(replayData(clean, 'clean', 'Clean run: same riff, no faults injected')));
out('data/stats.json', json({
  qnx: qnxVersion, tickHz, periodUs: PERIOD_US, budgetsUs: K.budgetsUs,
  runs: Object.fromEntries([['fault', fault], ['clean', clean]].map(([n, r]) => [n, {
    blocks: r.report.blocks, seconds: r.report.seconds, silent: r.report.silent_blocks, overruns: r.report.spine_overruns,
    spineMaxUs: r.report.spine_max_us, ...Object.fromEntries(Object.entries(r.derived).filter(([k]) => k !== 'stages')),
    stages: r.derived.stages, faults: r.episodes.faults, stalls: r.episodes.stalls,
  }])),
}, null, 1));

const size = (p) => fs.statSync(path.join(DIST, p)).size;
console.log(`built ${rel(DIST)}: index.html ${fmt(size('index.html'))} B, board ${fmt(size('board/index.html'))} B, replay ${fmt(size('data/replay-fault.json'))} B`);
console.log(`fault run: ${fault.episodes.faults.map((f) => `${f.stage} ${f.kind} @${f.at}s back in ${fmt(f.handbackUs / 1000)} ms`).join('; ')}; ${fault.episodes.stalls.length} stalls`);
console.log(`clean run: ${clean.episodes.stalls.length} stalls; spine p50/p99 ${clean.derived.spineP50}/${clean.derived.spineP99} us`);
console.log(`fallbacks: ${CMP.map((n) => `${n} ${cmpJson.runs[n].dropouts_in_fault_windows}+${cmpJson.runs[n].dropouts_elsewhere} dropouts, ${cmp[n].report.silent_blocks} silent`).join('; ')}; ${nTests} tests`);
