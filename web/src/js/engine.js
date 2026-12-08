// Stompcell hero engine: replays the block trace of a recorded QNX run.
// Nothing here is invented: states, gains and RMS come from the trace (packed by web/build.mjs);
// faults a visitor injects replay the run's own fault episodes; budgets, the chain deadline and
// the provenance line come from the same data.
const RUN = JSON.parse(document.getElementById('run-data').textContent);
const NB = RUN.N, BPS = RUN.bps, BS = 1 / BPS, LOOP_S = NB * BS;
const STG = ['gate', 'amp', 'cab', 'delay', 'reverb'];
const BUDGET = RUN.budgets, DEADLINE = RUN.deadlineUs, XF = RUN.xfade;
const FB = RUN.fb;
const u8 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
// packed byte per block and stage: h (0 live,1 benched,2 down,3 recovering) | res<<2 (0 ok,1 late,2 dead,3 garbage,4 skipped)
// | killed<<5 | cause<<6 (0 none,1 late,2 dead,3 garbage: what put the cell out, held until it is live again)
function expand(rle) {
  const PK = STG.map(() => new Uint8Array(NB)), G8 = STG.map(() => new Uint8Array(NB));
  STG.forEach((s, k) => {
    const r = rle[s]; let cause = 0;
    for (let i = 0; i < r.length; i++) {
      const [b0, h, res, g8, kil] = r[i], b1 = i + 1 < r.length ? r[i + 1][0] : NB;
      for (let b = b0; b < b1; b++) {
        if (res >= 1 && res <= 3) cause = res; else if (h === 0 && res === 0) cause = 0;
        PK[k][b] = h | (res << 2) | (kil << 5) | (cause << 6); G8[k][b] = g8;
      }
    }
  });
  return { PK, G8 };
}
const SETS = { A: { ...expand(RUN.rle), RMS: u8(RUN.rmsOut), RIN: u8(RUN.rmsIn), episodes: RUN.episodes, silent: RUN.silent } };
if (RUN.B) SETS.B = { ...expand(RUN.B.rle), RMS: u8(RUN.B.rmsOut), RIN: u8(RUN.B.rmsIn), episodes: RUN.B.episodes, silent: RUN.B.silent };
// C: the same faults recorded with the spine's copy switched off: a block the cell misses is played as nothing
if (RUN.C) SETS.C = { ...expand(RUN.C.rle), RMS: u8(RUN.C.rmsOut), RIN: SETS.A.RIN, episodes: RUN.C.episodes, silent: RUN.C.silent, gap: true };
let SET = SETS.A;
const H = p => p & 3, RES = p => (p >> 2) & 7, KIL = p => (p >> 5) & 1, CAUSE = p => p >> 6;
// gain of the cell in the mix: y = g*cell + (1-g)*fallback; any miss -> g = 0
const gain = (p, g8) => { const h = H(p), r = RES(p); if (h === 0 && r === 0) return 1; if (h === 3 && r === 0) return g8 / XF; return 0; };
// visitor faults replay the run's own episode of that kind (including its hand-back); a stall of the whole guest is not a fault.
// Each run with faults has its own templates, so a fault injected without the copy replays the recorded run without it.
function templates(S) {
  const t = {};
  for (const e of S.episodes) if (e.kind !== 'stall' && !t[e.kind]) {
    const k = STG.indexOf(e.stage), n = e.end - e.b0 + 1;
    t[e.kind] = { pk: S.PK[k].slice(e.b0, e.b0 + n), g8: S.G8[k].slice(e.b0, e.b0 + n), from: e };
  }
  return t;
}
const TPLS = { A: templates(SETS.A), B: {} };
if (SETS.C) TPLS.C = templates(SETS.C);
let TPL = TPLS.A;
const hash = a => { let x = (a | 0) * 2654435761 >>> 0; x ^= x >>> 15; x = Math.imul(x, 2246822519) >>> 0; x ^= x >>> 13; return (x >>> 0) / 4294967296; };
const bOf = A => ((A % NB) + NB) % NB;

const E = {
  T: 0, A: -1, W: 0, speed: 500, maxS: 2000, slowOn: true, slow: false, sRef: 0,
  cap: 1 << 14, tail: 0, n: 0, ov: [null, null, null, null, null], audio: null, aT0: 0, setName: 'A', gap: false,
};
E.rA = new Int32Array(E.cap); E.rW = new Float64Array(E.cap); E.rP = new Uint8Array(E.cap * 5); E.rG = new Uint8Array(E.cap * 5);
E.rR = new Uint8Array(E.cap); E.rS = new Uint8Array(E.cap);
E.lead = () => E.sRef / E.speed;           // wall seconds from emission to the reference cell
E.state = (k, A) => {
  const o = E.ov[k];
  if (o) {
    const i = A - o.A0;
    if (i >= 0 && i < o.pk.length) return [o.pk[i], o.g8[i]];
    if (A >= o.A0 && A < o.until) return [0, XF];
    if (A >= o.until) E.ov[k] = null;
  }
  const b = bOf(A); return [SET.PK[k][b], SET.G8[k][b]];
};
// slow motion while a cell is down (x50) or being crossfaded back (x100): those blocks last a few ms in real time
E.slowFactor = A => {
  let f = 1;
  for (let k = 0; k < 5; k++) {
    const h = H(E.state(k, A)[0]), hp = H(E.state(k, A - 1)[0]);
    if (h === 3 || hp === 3) f = 100; else if (h === 2 && f < 50) f = 50;
  }
  return f;
};
E.fill = (i, A) => { for (let k = 0; k < 5; k++) { const s = E.state(k, A); E.rP[i * 5 + k] = s[0]; E.rG[i * 5 + k] = s[1]; } E.rR[i] = SET.RMS[bOf(A)]; };
E.emit = (A, w, f = 1) => {
  if (E.n === E.cap) { E.tail = (E.tail + 1) & (E.cap - 1); E.n--; }
  const i = (E.tail + E.n) & (E.cap - 1); E.n++;
  E.rA[i] = A; E.rW[i] = w; E.rS[i] = f; E.fill(i, A); E.A = A;
};
E.reset = (Tstart) => { // fill the path as if the run had been playing at real speed up to Tstart
  E.tail = 0; E.n = 0; E.T = Tstart;
  const Afirst = Math.ceil((Tstart - E.maxS / E.speed) / BS), Alast = Math.floor(Tstart / BS);
  for (let A = Afirst; A <= Alast; A++) E.emit(A, E.W - (Tstart - A * BS));
  E.A = Alast;
};
E.step = dt => {
  let rem = Math.min(Math.max(dt, 0), 0.05); let w = E.W; E.W += rem;
  if (E.audio) {
    const Tt = E.aT0 + E.audio.currentTime + E.lead();
    if (Tt < E.T - .25) E.reset(Tt);       // audio jumped back (scrub): refill the path
    while ((E.A + 1) * BS <= Tt) { const A = E.A + 1; E.emit(A, E.W - (Tt - A * BS)); }
    E.T = Math.max(E.T, Tt); E.slow = false;
  } else {
    while (rem > 1e-9) {
      const nA = E.A + 1, f = E.slowOn ? E.slowFactor(nA) : 1, rate = 1 / f;
      E.slow = f > 1;
      const need = (nA * BS - E.T) / rate;
      if (need <= rem) { w += need; rem -= need; E.T = nA * BS; E.emit(nA, w, f); }
      else { E.T += rem * rate; w += rem; rem = 0; }
    }
  }
  while (E.n && (E.W - E.rW[E.tail]) * E.speed > E.maxS) { E.tail = (E.tail + 1) & (E.cap - 1); E.n--; }
};
// newest particle that has already travelled at least s along the path
E.at = s => {
  const wt = E.W - s / E.speed; let lo = 0, hi = E.n - 1, r = -1;
  while (lo <= hi) { const m = (lo + hi) >> 1; if (E.rW[(E.tail + m) & (E.cap - 1)] <= wt) { r = m; lo = m + 1; } else hi = m - 1; }
  return r < 0 ? -1 : (E.tail + r) & (E.cap - 1);
};
// playhead = time in the run of the block passing the reference cell
E.playhead = () => { const i = E.at(E.sRef); return i < 0 ? 0 : bOf(E.rA[i]) * BS; };
E.loopBase = () => Math.floor((E.T - E.lead()) / LOOP_S) * LOOP_S;
E.seek = t => { const base = E.loopBase(); E.ov = [null, null, null, null, null]; E.reset(base + t + E.lead()); if (E.audio) { E.audio.currentTime = t; E.aT0 = base; } };
// inject a fault into stage k starting with the first block that has not yet reached path position sReach:
// blocks already in flight upstream of the cell are rewritten, later blocks are emitted with the template
E.inject = (k, kind, sReach = 0) => {
  const t = TPL[kind]; if (!t) return false;
  if (E.ov[k] && E.A < E.ov[k].A0 + E.ov[k].pk.length) return false;
  const j = E.at(sReach), m0 = j < 0 ? 0 : ((j - E.tail) & (E.cap - 1)) + 1;
  const A0 = m0 < E.n ? E.rA[(E.tail + m0) & (E.cap - 1)] : E.A + 1, end = A0 + t.pk.length;
  for (let m = m0; m < E.n; m++) {
    const i = (E.tail + m) & (E.cap - 1), d = E.rA[i] - A0;
    if (d >= 0 && d < t.pk.length) { E.rP[i * 5 + k] = t.pk[d]; E.rG[i * 5 + k] = t.g8[d]; }
  }
  E.ov[k] = { A0, pk: t.pk, g8: t.g8, kind, until: (Math.floor(end / NB) + 1) * NB };
  return true;
};
E.userAt = (k, A) => { const o = E.ov[k]; return !!(o && A >= o.A0 && A < o.A0 + o.pk.length); };
// A/B: swap the data set in place; blocks in flight are re-read so the switch is immediate and keeps position
E.useSet = name => {
  if (!SETS[name] || E.setName === name) return;
  E.setName = name; SET = SETS[name]; TPL = TPLS[name] || {}; E.gap = !!SET.gap; E.ov = [null, null, null, null, null];
  for (let m = 0; m < E.n; m++) { const i = (E.tail + m) & (E.cap - 1); E.fill(i, E.rA[i]); }
};
E.playAudio = (el, t) => { E.aT0 = E.loopBase(); E.audio = el; el.currentTime = t; E.reset(E.aT0 + t + E.lead()); };
E.stopAudio = () => { E.audio = null; };

const fmtT = A => (bOf(A) / BPS).toFixed(3);
const fmtN = n => Math.round(n).toLocaleString('en-US');
// what the screen reader hears as a block passes a cell (the same states the canvas draws)
function captionFor(k, p, A, user) {
  const n = STG[k], h = H(p), r = RES(p), c = CAUSE(p), t = user ? '' : `t ${fmtT(A)} s · `, fb = FB[k];
  if (h === 0 && r === 0) return null;
  if (E.gap) {   // no copy: whatever put the cell out, its blocks are lost until it is back
    if (h === 3 && r === 0) return `${t}cell-${n} back · its sound returns over ${XF} blocks`;
    if (KIL(p)) return `${t}cell-${n} still stuck · the spine kills it and starts a new process · no copy, silence`;
    if (h === 2) return `${t}cell-${n} gone · no copy in the spine · its blocks drop out`;
    if (c === 3) return `${t}cell-${n} returns garbage · benched · no copy, silence`;
    if (c === 1) return `${t}cell-${n} late · no copy in the spine · the block drops out`;
    return null;
  }
  if (h === 3 && r === 0) return `${t}cell-${n} back · mixed in over ${XF} blocks`;
  if (h === 3) return `${t}cell-${n} answers again · ${fb} still carries`;
  if (KIL(p)) return `${t}cell-${n} still stuck after its bench · the spine kills it and starts a new process · ${fb} carries`;
  if (h === 2) return `${t}cell-${n} gone · _PULSE_CODE_DISCONNECT · ${fb} carries the note`;
  if (c === 3) return `${t}cell-${n} returns garbage · benched · ${fb} carries`;
  if (c === 1 && h === 1) return `${t}cell-${n} late ${RUN.misses} blocks running · benched · ${fb} carries`;
  if (c === 1) return `${t}cell-${n} misses its slot in the ${fmtN(DEADLINE)} µs chain · ${fb} covers the block`;
  return null;
}
const RM = matchMedia('(prefers-reduced-motion: reduce)').matches;
