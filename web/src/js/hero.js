// Stompcell hero: five dot-matrix capsules (the cell processes) on an arc, the spine's warm copies
// beneath them, and the recorded run flowing through as one dot per block. Needs engine.js.
const $ = id => document.getElementById(id);
const cv = $('cv'), cx = cv.getContext('2d'), hero = $('hero'), tip = $('tip'), live = $('live');
const COL = { ink: [236, 238, 232], amber: [255, 176, 32], red: [255, 74, 28] };
const R = 660, CR = 40, GAP = 66, STEP = 6.3, SP = 92, LEAD = 540;
const LEN = BUDGET.map(b => 40 + b * 0.34);   // capsule length follows the stage's µs budget
const KIND = { kill: 'killed', hang: 'hung', garbage: 'garbage', stall: 'guest stall', slow: 'late', other: 'fault' };
const VERB = { kill: 'click to kill', hang: 'click to hang', garbage: 'click to inject garbage' };
const KEYV = { kill: 'Enter to kill', hang: 'Enter to hang', garbage: 'Enter to inject garbage' };
// ---------- the chain on an arc (arc length layout) ----------
const caps = []; let acc = 0;
LEN.forEach((L, k) => { const a0 = acc, a1 = acc + L + 2 * CR; caps.push({ k, L, a0, a1, ac: (a0 + a1) / 2 }); acc = a1 + GAP; });
const CHAIN = acc - GAP, MID = CHAIN / 2;
E.speed = 600; E.maxS = LEAD * 2 + CHAIN; E.sRef = LEAD + caps[1].ac;   // the playhead and the audio follow the amp
const phiOf = a => (a - MID) / R;
caps.forEach(c => {
  const P = []; const nR = Math.round(2 * Math.PI * CR / STEP); let ring = 0;
  for (let x = -c.L / 2; x <= c.L / 2 + 0.01; x += STEP, ring++) for (let j = 0; j < nR; j++) P.push(x, (j + (ring & 1) * .5) / nR * 6.2832, CR);
  for (let i = 1; i * STEP < CR * 1.5; i++) {
    const th = i * STEP / CR, rr = CR * Math.cos(th), xo = CR * Math.sin(th), n = Math.max(1, Math.round(2 * Math.PI * rr / STEP));
    for (const sgn of [-1, 1]) for (let j = 0; j < n; j++) P.push(sgn * (c.L / 2 + xo), (j + (i & 1) * .5) / n * 6.2832, rr);
  }
  c.P = new Float32Array(P); c.n = P.length / 3;
  c.rnd = new Float32Array(c.n * 3).map(() => Math.random());
  Object.assign(c, { e: 0, spin: 0, rate: 1, noise: 0, dim: 0, carry: 0, hov: 0, key: -1, lab: null, labC: -1, core: null });
  c.phi = phiOf(c.ac);
  const dry = c.k >= 3, nc = [60, 150, 100, 14, 14][c.k], rc = [8, 15, 11, 6, 6][c.k], Q = [];
  for (let i = 0; i < nc; i++) {
    if (dry) { const a = i / nc * 6.2832; Q.push(0, Math.cos(a) * rc, Math.sin(a) * rc); continue; }
    const y = 1 - 2 * (i + .5) / nc, rr = Math.sqrt(1 - y * y), a = i * 2.39996;
    Q.push(Math.cos(a) * rr * rc, y * rc, Math.sin(a) * rr * rc);
  }
  c.Q = new Float32Array(Q); c.nq = nc; c.rc = rc;
});
// ---------- view ----------
let W = 0, Hh = 0, dpr = 1, S = 1, CX = 0, CY = 0, F = 1150, D = 1500, mobile = false;
let yaw = 0, pitch = .3, mx = 0, my = 0, focus = 1, dragYaw = null, dragUntil = 0, userFocusUntil = 0, focusSev = 0, focusHold = 0;
let cyw = 1, syw = 0, cp = 1, sp = 0, dockTop = 0, copyBottom = 0;
const GC = 6; let GW = 0, GH = 0, OCC = null, TXT = [];
function resize() {
  dpr = Math.min(2, devicePixelRatio || 1); W = hero.clientWidth; Hh = hero.clientHeight;
  cv.width = Math.round(W * dpr); cv.height = Math.round(Hh * dpr); mobile = W < 760;
  // text blocks the labels must keep clear of: layout boxes via offsetTop, so the entrance transform is ignored
  const rel = el => { let x = 0, y = 0, e = el; while (e && e !== hero) { x += e.offsetLeft; y += e.offsetTop; e = e.offsetParent; } return { x0: x, y0: y, x1: x + el.offsetWidth, y1: y + el.offsetHeight }; };
  TXT = ['h1', '.sub', '.cta', '#srcline', '.dock .in2'].map(q => rel(document.querySelector(q)));
  dockTop = TXT[4].y0; copyBottom = TXT[3].y1;
  const avail = dockTop - copyBottom;
  S = mobile ? Math.min(.66, W / 560) : Math.max(.74, Math.min(1.34, Math.min(W / 1440, avail / 285)));
  GW = Math.ceil(W / GC); GH = Math.ceil(Hh / GC); OCC = new Uint8Array(GW * GH);
}
function setRot() { cyw = Math.cos(yaw); syw = Math.sin(yaw); cp = Math.cos(pitch); sp = Math.sin(pitch); }
let VX = 0, VY = 0, VK = 0, VZ = 0;
function proj(x, y, z) {
  const x1 = x * cyw - z * syw, z1 = x * syw + z * cyw;
  const y2 = y * cp - z1 * sp, z2 = y * sp + z1 * cp, k = F / (z2 + D);
  VX = CX + x1 * k * S; VY = CY + y2 * k * S; VK = k; VZ = z2;
}
// dots go into colour/alpha buckets; every visible dot also marks the occupancy grid used to place labels
const NL = 14, BK = []; for (let i = 0; i < 3 * NL; i++) BK.push([]);
const CN = ['ink', 'amber', 'red'];
function dot(ci, a, x, y, s) {
  if (a <= .02) return; if (a > 1) a = 1;
  BK[ci * NL + Math.min(NL - 1, Math.floor(a * NL))].push(x, y, s);
  if (a > .06) { const gx = (x / GC) | 0, gy = (y / GC) | 0; if (gx >= 0 && gy >= 0 && gx < GW && gy < GH) OCC[gy * GW + gx] = 1; }
}
function flush() {
  for (let ci = 0; ci < 3; ci++) { const c = COL[CN[ci]];
    for (let l = 0; l < NL; l++) { const b = BK[ci * NL + l]; if (!b.length) continue;
      cx.fillStyle = `rgba(${c[0]},${c[1]},${c[2]},${((l + .5) / NL).toFixed(3)})`;
      for (let i = 0; i < b.length; i += 3) { const s = b[i + 2]; cx.fillRect(b[i] - s / 2, b[i + 1] - s / 2, s, s); }
      b.length = 0; } }
}
const smooth = t => t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t);
function prof(c, a) {
  if (a < c.a0 - GAP || a > c.a1 + GAP) return 0;
  if (a < c.a0) return smooth((a - (c.a0 - GAP)) / GAP);
  if (a > c.a1) return smooth(1 - (a - c.a1) / GAP);
  return 1;
}
// ---------- cell state from the block passing through it ----------
function readCells(dt) {
  caps.forEach(c => {
    const i = E.at(LEAD + c.ac); if (i < 0) return;
    const p = E.rP[i * 5 + c.k], g8 = E.rG[i * 5 + c.k], g = gain(p, g8), h = H(p);
    const out = h === 2 || KIL(p) === 1;
    let eT = out ? 1 : (h === 3 ? 1 - g8 / XF : 0);
    if (h === 3 && RES(p) !== 0) eT = 1;
    c.e += (eT - c.e) * (1 - Math.exp(-dt * (eT > c.e ? 4.2 : 5.5)));
    const hung = (CAUSE(p) === 1 && !out && h !== 0 && h !== 3) || (RES(p) === 1 && h === 0);
    c.rate += ((hung ? 0 : 1) - c.rate) * (1 - Math.exp(-dt * 6));
    const noisy = CAUSE(p) === 3 && !out && h !== 3; c.noise += ((noisy ? 1 : 0) - c.noise) * (1 - Math.exp(-dt * 8));
    c.dim += ((h === 1 && !out ? .55 : 0) - c.dim) * (1 - Math.exp(-dt * 5));
    c.carry += ((1 - g) - c.carry) * (1 - Math.exp(-dt * 7));
    c.hov += ((hoverK === c.k || focusK === c.k ? 1 : 0) - c.hov) * (1 - Math.exp(-dt * 12));
    const key = h | (KIL(p) << 2) | (CAUSE(p) << 3) | (h === 3 && RES(p) === 0 ? 32 : 0);
    if (key !== c.key) {
      const wasOut = c.key > 0; c.key = key;
      const txt = captionFor(c.k, p, E.rA[i], E.userAt(c.k, E.rA[i]));
      // on a phone the camera turns to the cell in trouble; a dead or killed cell outranks a benched one for a moment
      const sev = out ? 3 : CAUSE(p) === 3 ? 2 : h === 1 ? 1 : .5, now = performance.now();
      if (txt) { say(txt); if (now > userFocusUntil && (sev >= focusSev || now > focusHold)) { focus = c.k; focusSev = sev; focusHold = now + 2500; } }
      else if (wasOut) say(`cell-${STG[c.k]} live again${E.gap ? '' : ' · the sound never dropped'}`);
    }
  });
}
function say(t) { if (live.textContent !== t) live.textContent = t; }
// ---------- label placement: try spots around the capsule, take the one with no dots and no text under it ----------
function score(x, y, w, h, taken) {
  let s = 0; const gx0 = Math.max(0, ((x - w / 2 - 3) / GC) | 0), gx1 = Math.min(GW - 1, ((x + w / 2 + 3) / GC) | 0), gy0 = Math.max(0, ((y - h / 2 - 3) / GC) | 0), gy1 = Math.min(GH - 1, ((y + h / 2 + 3) / GC) | 0);
  for (let gy = gy0; gy <= gy1; gy++) for (let gx = gx0; gx <= gx1; gx++) s += OCC[gy * GW + gx];
  for (const t of TXT.concat(taken)) if (x + w / 2 > t.x0 - 6 && x - w / 2 < t.x1 + 6 && y + h / 2 > t.y0 - 4 && y - h / 2 < t.y1 + 4) s += 400;
  if (x - w / 2 < 6 || x + w / 2 > W - 6 || y - h / 2 < 4) s += 1000;
  return s;
}
function place(obj, cands, w, h, taken, dt) {
  let best = -1, bs = 1e9;
  cands.forEach((c, i) => { const s = score(c[0], c[1], w, h, taken) + i * .5; if (s < bs) { bs = s; best = i; } });
  if (obj.labC >= 0 && obj.labC < cands.length) { const cur = score(cands[obj.labC][0], cands[obj.labC][1], w, h, taken) + obj.labC * .5; if (cur <= bs + 1.5) best = obj.labC; }
  obj.labC = best; const t = cands[best];
  if (!obj.lab) obj.lab = [t[0], t[1]];
  const k = 1 - Math.exp(-dt * 9); obj.lab[0] += (t[0] - obj.lab[0]) * k; obj.lab[1] += (t[1] - obj.lab[1]) * k;
  const r = { x0: obj.lab[0] - w / 2, x1: obj.lab[0] + w / 2, y0: obj.lab[1] - h / 2, y1: obj.lab[1] + h / 2 };
  taken.push(r); return obj.lab;
}
// ---------- draw ----------
let tPrev = performance.now(), hoverK = -1, focusK = -1, slowVis = 0, runUntil = 0;
function frame(now) {
  const dt = Math.min(.05, (now - tPrev) / 1000); tPrev = now;
  if (!scrubbing) E.step(dt);
  readCells(dt); draw(dt, now / 1000); ui();
  if (!RM || E.audio || now < runUntil) requestAnimationFrame(frame); else looping = false;
}
let looping = false;
function kick(sec) { runUntil = performance.now() + sec * 1000; if (!looping) { looping = true; tPrev = performance.now(); requestAnimationFrame(frame); } }
function camera(dt) {
  if (mobile) {
    const auto = -caps[focus].phi * .92;
    const target = dragYaw !== null ? dragYaw : (performance.now() < dragUntil ? yaw : auto);
    yaw += (target - yaw) * (dragYaw !== null ? 1 : 1 - Math.exp(-dt * 2.2)); pitch += (.34 - pitch) * (1 - Math.exp(-dt * 2.2));
  } else {
    const k = 1 - Math.exp(-dt * 3.2); yaw += (mx * .11 - yaw) * k; pitch += (.29 + my * .07 - pitch) * k;
  }
  setRot();
  // put the front of the spine just above the controls
  const zf = SP * sp - R * cp, kf = F / (zf + D), drop = (SP * cp + R * sp) * kf * S;
  CX = W / 2; CY = dockTop - (mobile ? 30 : 34) - drop;
}
function draw(dt, t) {
  camera(dt);
  cx.setTransform(dpr, 0, 0, dpr, 0, 0); cx.clearRect(0, 0, W, Hh); OCC.fill(0);
  const ds = Math.max(1, S) * (dpr > 1 ? 1.05 : 1.25);
  // spine hairline + fallback cores
  for (let a = -LEAD * .55; a <= CHAIN + LEAD * .55; a += 7) {
    const ph = phiOf(a); proj(R * Math.sin(ph), SP, -R * Math.cos(ph));
    const fade = smooth((a + LEAD * .55) / 260) * smooth((CHAIN + LEAD * .55 - a) / 260);
    dot(0, (VK - .45) * .22 * fade, VX, VY, ds * .9);
  }
  const ip = E.at(E.sRef), puls = ip < 0 ? 0 : E.rR[ip] / 255;
  caps.forEach(c => {
    const ph = c.phi, s1 = Math.sin(ph), c1 = Math.cos(ph), ox = R * s1, oz = -R * c1, sc = E.gap ? 1 : 1 + c.carry * .35 + puls * .12;
    for (let i = 0; i < c.nq; i++) {
      const qx = c.Q[i * 3] * sc, qy = c.Q[i * 3 + 1] * sc, qz = c.Q[i * 3 + 2] * sc;
      proj(ox + qx * c1 - qz * s1, SP + qy, oz + qx * s1 + qz * c1);
      // without the copy the slot in the spine is empty: a faint outline that never lights up
      if (E.gap) dot(0, .09 * Math.min(1, VK), VX, VY, ds * .8);
      else dot(1, ((.16 + puls * .14) * (1 - c.carry) + c.carry * .95) * Math.min(1, VK), VX, VY, ds * (c.k >= 3 ? 1.1 : .95));
    }
    proj(ox, SP, oz); c.core = [VX, VY, VK];
  });
  // capsules
  caps.forEach(c => {
    c.spin += dt * .32 * c.rate;
    const ph = c.phi, tx = Math.cos(ph), tz = Math.sin(ph), nx = -Math.sin(ph), nz = Math.cos(ph);
    const ox = R * Math.sin(ph), oz = -R * Math.cos(ph);
    proj(ox, 0, oz); const zc = VZ;
    // screen geometry for the button, the tooltip and the labels (home shape, not the burst)
    proj(ox - (c.L / 2 + CR) * tx, 0, oz - (c.L / 2 + CR) * tz); const ax = VX, ay = VY;
    proj(ox + (c.L / 2 + CR) * tx, 0, oz + (c.L / 2 + CR) * tz); const bx = VX, by = VY;
    proj(ox, 0, oz); const rS = CR * VK * S;
    c.scr = { cx: VX, cy: VY, ax, ay, bx, by, r: rS, x0: Math.min(ax, bx) - rS, x1: Math.max(ax, bx) + rS, y0: Math.min(ay, by) - rS, y1: Math.max(ay, by) + rS };
    const e = c.e, ee = 1 - Math.pow(1 - e, 2), P = c.P, rn = c.rnd, sp0 = c.spin;
    const baseA = (1 - .8 * ee) * (1 - c.dim) * (1 + .4 * c.hov);
    for (let i = 0; i < c.n; i++) {
      const lx = P[i * 3], ang = P[i * 3 + 1] + sp0, rr = P[i * 3 + 2];
      let ly = Math.cos(ang) * rr, lz = Math.sin(ang) * rr, lxx = lx;
      if (ee > .001) { const d = ee * (14 + 46 * rn[i * 3]) / Math.max(rr, 1); ly += ly * d * (ly < 0 ? .55 : 1); lz += lz * d; lxx += ee * (rn[i * 3 + 1] - .5) * 64; ly += ee * (rn[i * 3 + 2] - .25) * 26; }
      let red = false;
      if (c.noise > .02) { const j = c.noise * 6; ly += (Math.random() - .5) * j; lz += (Math.random() - .5) * j; lxx += (Math.random() - .5) * j; red = rn[i * 3 + 2] < .45 * c.noise; }
      proj(ox + lxx * tx + lz * nx, ly, oz + lxx * tz + lz * nz);
      const facing = (zc - VZ) / CR;
      const a = baseA * (.5 + .5 * Math.max(-1, Math.min(1, facing))) * Math.min(1, (VK - .38) * 1.25);
      dot(red ? 2 : 0, a * (red ? 1 : .92), VX, VY, ds * (.85 + .35 * Math.max(0, facing) + .25 * c.hov));
    }
  });
  // the stream: one dot per block, thickness = the block's output RMS
  const n = E.n, capm = E.cap - 1; let lx0 = null, ly0 = 0, lx1 = null, ly1 = 0; slowVis = 0;
  const segI = [], segA = [];
  for (let m = 0; m < n; m++) {
    const i = (E.tail + m) & capm, A = E.rA[i], s = (E.W - E.rW[i]) * E.speed, a = s - LEAD, h1 = hash(A), h2 = hash(A + 7919);
    let dipFull = 0, amber = 0, rec = -1, gRec = 1, big = false, lost = 0;
    for (let k = 0; k < 5; k++) {
      const p = E.rP[i * 5 + k], g = gain(p, E.rG[i * 5 + k]);
      if (H(p) === 3) big = true;
      if (g >= 1) continue;
      const c = caps[k];
      // no copy: the block fades out inside the cell that missed it and leaves a dark gap downstream
      if (E.gap) { lost = Math.max(lost, (1 - g) * smooth((a - c.a0 + GAP * .3) / (GAP * .9))); continue; }
      if (g <= 0) { dipFull = Math.max(dipFull, prof(c, a)); if (a > c.a0 - GAP * .5) amber = 1; }
      else { rec = k; gRec = g; if (a > c.a0 - GAP * .5) amber = Math.max(amber, 1 - g); }
    }
    const prev = m > 0 ? (E.tail + m - 1) & capm : -1, sparse = prev >= 0 && (E.rW[i] - E.rW[prev]) > .02;
    const fade = smooth(s / 300) * smooth((E.maxS - s) / 300);
    const ph = phiOf(a), sx = Math.sin(ph), cz = -Math.cos(ph);
    const rms = E.rR[i] / 255, rho = big || sparse ? 0 : (2.5 + rms * CR * .62) * (.25 + .75 * h1), an = h2 * 6.2832;
    const oy = Math.cos(an) * rho, on = Math.sin(an) * rho, sz = big ? ds * 3.6 : ds * 1.05, ab = big ? 1 : .82;
    if ((big || sparse) && E.rS[i] > 1 && a > -GAP && a < CHAIN + GAP) slowVis = Math.max(slowVis, E.rS[i]);
    const put = (dip, w, col) => { proj(R * sx - on * sx, oy + dip * SP, R * cz - on * cz); const al = ab * w * fade * Math.min(1, (VK - .36) * 1.5); dot(col, al, VX, VY, sz); return al; };
    let p0x, p0y, p1x, p1y, al0;
    if (E.gap) { al0 = put(0, 1 - lost, 0); p0x = p1x = VX; p0y = p1y = VY; }
    else if (rec < 0) { al0 = put(dipFull, 1, amber > .5 ? 1 : 0); p0x = p1x = VX; p0y = p1y = VY; }
    else { al0 = put(dipFull, gRec, dipFull > 0 ? 1 : 0); p0x = VX; p0y = VY; put(Math.max(dipFull, prof(caps[rec], a)), 1 - gRec, 1); p1x = VX; p1y = VY; }
    if (lx0 !== null && (big || sparse)) { segI.push(lx0, ly0, p0x, p0y, (E.gap ? al0 : Math.max(al0, .25)) * fade); segA.push(lx1, ly1, p1x, p1y, (rec >= 0 ? 1 - gRec : (amber > .5 ? 1 : 0)) * fade); }
    lx0 = p0x; ly0 = p0y; lx1 = p1x; ly1 = p1y;
  }
  cx.lineWidth = 1;
  for (let j = 0; j < segI.length; j += 5) { cx.strokeStyle = `rgba(236,238,232,${(segI[j + 4] * .4).toFixed(3)})`; cx.beginPath(); cx.moveTo(segI[j], segI[j + 1]); cx.lineTo(segI[j + 2], segI[j + 3]); cx.stroke(); }
  for (let j = 0; j < segA.length; j += 5) { if (segA[j + 4] < .05) continue; cx.strokeStyle = `rgba(255,176,32,${(segA[j + 4] * .55).toFixed(3)})`; cx.beginPath(); cx.moveTo(segA[j], segA[j + 1]); cx.lineTo(segA[j + 2], segA[j + 3]); cx.stroke(); }
  flush();
  labels(dt);
}
function labels(dt) {
  const taken = [], fs = mobile ? 12 : 13, fm = mobile ? 10.5 : 11;
  cx.textAlign = 'center'; cx.textBaseline = 'middle';
  caps.forEach(c => {
    const g = c.scr, h = 30, w = Math.max(44, String(BUDGET[c.k]).length * 7 + 30), out = g.cx < CX ? -1 : 1, my_ = (g.y0 + g.y1) / 2;
    const cands = [[g.cx, g.y0 - 8 - h / 2], [g.cx + out * w * .6, g.y0 - 8 - h / 2], [out < 0 ? g.x0 - 10 - w / 2 : g.x1 + 10 + w / 2, my_], [g.cx, g.y0 - 34 - h / 2], [g.cx, g.y1 + 8 + h / 2], [out < 0 ? g.x0 - 10 - w / 2 : g.x1 + 10 + w / 2, g.y0 - 4]];
    const [lx, ly] = place(c, cands, w, h, taken, dt);
    const hi = c.hov > .5;
    cx.font = `500 ${fs}px Geist, system-ui`; cx.fillStyle = hi ? '#ffffff' : 'rgba(236,238,232,.9)'; cx.fillText(STG[c.k], lx, ly - 7);
    cx.font = `400 ${fm}px "Geist Mono", ui-monospace`; cx.fillStyle = hi ? '#c9cdc2' : '#9ba095'; cx.fillText(`${fmtN(BUDGET[c.k])} µs`, lx, ly + 8);
  });
  caps.forEach(c => {
    if (c.carry < .04 || !c.core) return;
    cx.font = `400 ${fm}px "Geist Mono", ui-monospace`;
    const name = E.gap ? 'no copy · silence' : FB[c.k];
    const txt = mobile ? name.split(' · ')[E.gap ? 1 : 0] : name, w = cx.measureText(txt).width + 8, h = 16, [qx, qy, qk] = c.core, r = c.rc * qk * S + 8;
    const o = { lab: c.clab, labC: c.clabC };
    const [lx, ly] = place(o, [[qx, qy + r + 8], [qx, qy + r + 22], [qx, qy - r - 10], [qx + r + w / 2, qy + r], [qx - r - w / 2, qy + r]], w, h, taken, dt);
    c.clab = o.lab; c.clabC = o.labC;
    const al = Math.min(1, c.carry * 1.3).toFixed(3);
    cx.fillStyle = E.gap ? `rgba(169,174,162,${al})` : `rgba(255,176,32,${al})`; cx.fillText(txt, lx, ly);
  });
}
// ---------- DOM ui: capsule buttons, tooltip, timeline ----------
const cellsEl = $('cells');
caps.forEach(c => {
  const b = document.createElement('button'); b.className = 'cellbtn';
  b.setAttribute('aria-label', `cell-${STG[c.k]}, own process, ${fmtN(BUDGET[c.k])} µs budget`);
  b.addEventListener('mouseenter', () => { hoverK = c.k; showTip(c, false); });
  b.addEventListener('mouseleave', () => { if (hoverK === c.k) hoverK = -1; hideTip(); });
  b.addEventListener('focus', () => { focusK = c.k; if (b.matches(':focus-visible')) showTip(c, true); });
  b.addEventListener('blur', () => { if (focusK === c.k) focusK = -1; hideTip(); });
  b.addEventListener('click', ev => { if (suppressClick) { suppressClick = false; return; } inject(c.k, ev.detail === 0); });
  cellsEl.appendChild(b); c.btn = b;
});
let fault = 'kill', tipC = null, tipMsg = '', tipUntil = 0;
function tipText(c, kb) {
  if (E.setName === 'B') return `cell-${STG[c.k]} · own process · <em>switch to “With crash” to inject</em>`;
  return `cell-${STG[c.k]} · own process · ${kb ? KEYV[fault] : VERB[fault]}${E.gap ? ' · no copy' : ''}`;
}
function showTip(c, kb) { tipC = c; tipMsg = tipText(c, kb); tip.innerHTML = tipMsg; tip.classList.add('on'); posTip(); }
function hideTip() { if (performance.now() < tipUntil) return; tipC = null; tip.classList.remove('on'); }
function posTip() {
  if (!tipC || !tipC.scr) return;
  const g = tipC.scr, w = tip.offsetWidth, h = tip.offsetHeight, top = tipC.lab ? Math.min(g.y0, tipC.lab[1] - 16) : g.y0;
  // first spot that keeps clear of the headline, buttons, provenance line and the controls
  const cands = [[g.cx - w / 2, top - h - 10], [g.cx - w / 2, g.y1 + 12], [g.x1 + 12, g.cy - h / 2], [g.x0 - 12 - w, g.cy - h / 2]];
  const hit = (x, y) => TXT.some(t => x < t.x1 + 4 && x + w > t.x0 - 4 && y < t.y1 + 4 && y + h > t.y0 - 4) || y < 70 || x < 6 || x + w > W - 6;
  let [x, y] = cands.find(c => !hit(Math.max(8, Math.min(W - w - 8, c[0])), c[1])) || cands[1];
  x = Math.max(8, Math.min(W - w - 8, x));
  tip.style.transform = `translate(${x.toFixed(1)}px,${y.toFixed(1)}px)`;
}
const DONE = { kill: 'killed', hang: 'hung', garbage: 'garbage into' };
function inject(k, kb) {
  const c = caps[k];
  if (E.setName === 'B') { showTip(c, kb); return; }
  if (E.audio) stopAudio();
  const ok = E.inject(k, fault, LEAD + c.a0);
  const T = TPL[fault] && TPL[fault].from;
  const what = E.gap ? '<b>no copy</b>: its blocks drop out' : `<em>${FB[k]}</em> carries`;
  tipMsg = ok ? `${DONE[fault]} cell-${STG[k]} · ${what} · replay of the recorded ${T.stage} ${fault}` : `cell-${STG[k]} is still recovering · try again in a moment`;
  tipC = c; tip.innerHTML = tipMsg; tip.classList.add('on'); tipUntil = performance.now() + 2600; posTip();
  say(ok ? `Injected ${fault} into cell-${STG[k]}. ${E.gap ? 'No copy in the spine: its blocks drop out.' : `${FB[k]} carries the sound.`}` : `cell-${STG[k]} is still recovering.`);
  focus = k; userFocusUntil = performance.now() + 6000; kick(5);
  setTimeout(() => { if (performance.now() >= tipUntil) { if (hoverK === k || focusK === k) showTip(c, focusK === k); else hideTip(); } }, 2700);
}
$('faults').addEventListener('click', ev => {
  const b = ev.target.closest('button'); if (!b || b.disabled) return; fault = b.dataset.f;
  $('faults').querySelectorAll('button').forEach(x => x.setAttribute('aria-pressed', x === b));
  if (tipC) showTip(tipC, focusK === tipC.k);
});
// a fault kind the shown run does not have cannot be replayed; the clean run leaves the picker alone (its cells explain)
function syncFaults() {
  $('faults').querySelectorAll('button').forEach(b => {
    const off = E.setName !== 'B' && !TPL[b.dataset.f];
    b.disabled = off; if (off) b.title = 'not in this run'; else b.removeAttribute('title');
  });
}
syncFaults();
function placeButtons() {
  caps.forEach(c => {
    const g = c.scr; if (!g) return;
    const len = Math.hypot(g.bx - g.ax, g.by - g.ay) + 2 * g.r, ang = Math.atan2(g.by - g.ay, g.bx - g.ax), hh = 2 * g.r;
    const s = c.btn.style; s.width = len.toFixed(1) + 'px'; s.height = hh.toFixed(1) + 'px';
    s.transform = `translate(${(g.cx - len / 2).toFixed(1)}px,${(g.cy - hh / 2).toFixed(1)}px) rotate(${ang.toFixed(3)}rad)`;
  });
}
// timeline: amber spans = where the spine's copy carried a stage in this run (dashed = a stall of the whole guest);
// without the copy the same spans are hollow: the sound dropped there. playhead = the block at the amp
const tl = $('tl'), ph = $('ph'), spansEl = $('spans'), timeEl = $('time');
let marks = [];
function buildTimeline() {
  spansEl.innerHTML = ''; marks = [];
  const eps = SETS[E.setName].episodes;
  tl.classList.toggle('off', !eps.length);
  tl.classList.toggle('gap', E.gap);   // no copy: the spans are where the sound dropped, drawn hollow
  eps.forEach(e => {
    const stall = e.kind === 'stall';
    const sp = document.createElement('span'); sp.className = stall ? 'span stall' : 'span';
    sp.style.left = (e.b0 / NB * 100) + '%'; sp.style.width = Math.max(.4, (e.end - e.b0) / NB * 100) + '%';
    const mk = document.createElement('span'); mk.className = stall ? 'mk up' : 'mk'; mk.style.left = (e.b0 / NB * 100) + '%';
    const t = (e.b0 / BPS).toFixed(1);
    mk.innerHTML = stall ? (mobile ? 'stall' : `guest stall · ${t} s`) : (mobile ? `${e.stage}<br>${e.kind}` : `${e.stage} ${KIND[e.kind]} · ${t} s`);
    if (stall) sp.title = mk.title = `${t} s: the VM stalled; ${e.stages.join(', ')} late ${RUN.misses} blocks running, benched, ${E.gap ? 'no copy: those blocks dropped out' : 'carried by the spine'}`;
    spansEl.append(sp, mk); marks.push({ e, sp, mk });
  });
  requestAnimationFrame(() => {
    // keep labels inside the bar; labels that then run into each other drop their time (the playhead shows it)
    const tr = tl.getBoundingClientRect();
    const clamp = () => marks.forEach(m => { m.mk.style.transform = ''; const r = m.mk.getBoundingClientRect(); if (r.right > tr.right) m.mk.style.transform = `translateX(${(tr.right - r.right).toFixed(0)}px)`; });
    clamp();
    if (mobile) return;
    let short = false;
    for (const up of [false, true]) {
      const row = marks.filter(m => (m.e.kind === 'stall') === up).sort((a, b) => a.e.b0 - b.e.b0);
      const rs = row.map(m => m.mk.getBoundingClientRect());
      if (rs.some((r, i) => i && r.left < rs[i - 1].right + 8)) { short = true; row.forEach(m => { m.mk.textContent = up ? 'guest stall' : `${m.e.stage} ${KIND[m.e.kind]}`; }); }
    }
    if (short) clamp();
  });
}
let lastTL = -1;
function ui() {
  placeButtons(); if (tipC) posTip();
  const t = scrubbing ? scrubT : E.playhead();
  if (Math.abs(t - lastTL) > 1e-4) {
    lastTL = t; ph.style.left = (t / LOOP_S * 100) + '%';
    tl.setAttribute('aria-valuenow', t.toFixed(1)); tl.setAttribute('aria-valuetext', `${t.toFixed(1)} s`);
    const b = t * BPS; marks.forEach(m => { const on = b >= m.e.b0 && b < m.e.end; m.sp.classList.toggle('on', on); m.mk.classList.toggle('on', on); });
  }
  timeEl.innerHTML = `${t.toFixed(3)} s${slowVis && !E.audio ? `<em>×${slowVis}</em>` : ''}`;
}
let scrubbing = false, scrubT = 0;
function tAt(clientX) { const r = tl.getBoundingClientRect(); return Math.max(0, Math.min(LOOP_S - BS, (clientX - r.left) / r.width * LOOP_S)); }
tl.addEventListener('pointerdown', ev => { scrubbing = true; tl.setPointerCapture(ev.pointerId); scrubT = tAt(ev.clientX); E.seek(scrubT); kick(3); });
tl.addEventListener('pointermove', ev => { if (!scrubbing) return; scrubT = tAt(ev.clientX); E.seek(scrubT); kick(3); });
const endScrub = () => { if (!scrubbing) return; scrubbing = false; kick(4); };
tl.addEventListener('pointerup', endScrub); tl.addEventListener('pointercancel', endScrub);
tl.addEventListener('keydown', ev => {
  const d = { ArrowLeft: -.5, ArrowRight: .5, PageDown: -2, PageUp: 2 }[ev.key];
  let t = E.playhead();
  if (d != null) t += d; else if (ev.key === 'Home') t = 0; else if (ev.key === 'End') t = LOOP_S - 1; else return;
  ev.preventDefault(); E.seek(Math.max(0, Math.min(LOOP_S - BS, t))); kick(4);
});
// ---------- audio: plays from the playhead, A/B keeps position ----------
const aud = { A: $('audA'), B: $('audB'), C: $('audC') }, playB = $('play');
const playLabel = () => ({ A: 'Hear the crash', B: 'Hear it clean', C: 'Hear the dropouts' })[E.setName];
function stopAudio() { Object.values(aud).forEach(a => a.pause()); E.stopAudio(); playB.classList.remove('on'); playB.querySelector('span').textContent = playLabel(); }
playB.addEventListener('click', () => {
  if (E.audio) { stopAudio(); return; }
  const el = aud[E.setName]; let t = E.playhead(); if (t > LOOP_S - .6) t = 0;
  el.currentTime = t;
  el.play().then(() => { E.playAudio(el, t); playB.classList.add('on'); playB.querySelector('span').textContent = 'Pause'; kick(1); }).catch(() => {});
});
Object.values(aud).forEach(a => a.addEventListener('ended', () => { if (E.audio === a) stopAudio(); }));
// another player on the page started: this one stops
document.addEventListener('play', ev => { if (E.audio && ev.target !== E.audio) stopAudio(); }, true);
const stallsB = SETS.B ? SETS.B.episodes.filter(e => e.kind === 'stall') : [];
// what the provenance line and the legend say for each run (silent blocks are counted by the spine, in each report)
const srcSilent = $('srcSilent'), lgCopy = $('lgCopy'), lgCopyTxt = lgCopy.innerHTML;
const srcEl = $('src'), srcTxt = srcEl.textContent;
function showSet() {
  // the run without the copy is a comparison, not Stompcell: say so on the provenance line
  srcEl.textContent = E.gap ? srcTxt + ' · copy switched off for comparison ' : srcTxt;
  srcSilent.textContent = fmtN(SETS[E.setName].silent);
  srcSilent.classList.toggle('bad', SETS[E.setName].silent > 0);
  lgCopy.innerHTML = E.gap ? '<i class="g"></i>dark gap = no copy: a block the cell misses plays nothing' : lgCopyTxt;
  syncFaults();
}
$('ab').addEventListener('click', ev => {
  const b = ev.target.closest('button'); if (!b || b.dataset.s === E.setName) return;
  $('ab').querySelectorAll('button').forEach(x => x.setAttribute('aria-pressed', x === b));
  const was = E.audio, t = was ? was.currentTime : 0;
  E.useSet(b.dataset.s);
  // keep the position: the new run's audio starts where the old one was
  if (was) { const el = aud[E.setName]; E.audio = el; was.pause(); el.currentTime = t; el.play().catch(() => stopAudio()); }
  else {
    playB.querySelector('span').textContent = playLabel();
    // silent view of the run without the copy: start just before its next fault, so the gap shows within a second or two
    if (E.gap) {
      const now = E.playhead(), fx = SETS.C.episodes.filter(e => e.kind !== 'stall');
      const next = fx.find(e => e.b0 * BS > now + .05) || fx[0];
      if (next) E.reset(E.loopBase() + next.b0 * BS - .05);
    }
  }
  buildTimeline(); showSet(); lastTL = -1; kick(3);
  say(E.setName === 'A' ? 'With crash: the recorded fault run. The spine\'s copy plays every block a cell misses.'
    : E.setName === 'C' ? `Crash, no copy: the same faults recorded with the spine's copy switched off. A block the cell misses plays nothing: ${fmtN(SETS.C.silent)} silent blocks.`
    : `No crash: the same riff with no faults injected.${stallsB.length ? ` The guest stalled ${stallsB.length === 1 ? 'once' : stallsB.length + ' times'}; the spine's copies carried it.` : ''}`);
});
// ---------- pointer: tilt on desktop, drag to turn the arc on touch ----------
let suppressClick = false, drag0 = null;
addEventListener('pointermove', ev => { if (mobile) return; const r = cv.getBoundingClientRect(); mx = (ev.clientX - r.left) / r.width * 2 - 1; my = (ev.clientY - r.top) / r.height * 2 - 1; }, { passive: true });
hero.addEventListener('pointerdown', ev => { if (!mobile || ev.target.closest('.dock,a,.btn,nav')) return; drag0 = { x: ev.clientX, yaw, moved: false }; });
addEventListener('pointermove', ev => { if (!drag0) return; const dx = ev.clientX - drag0.x; if (Math.abs(dx) > 8) { drag0.moved = true; dragYaw = drag0.yaw + dx * .004; kick(2); } }, { passive: true });
addEventListener('pointerup', () => {
  if (!drag0) return;
  if (drag0.moved) { suppressClick = true; setTimeout(() => suppressClick = false, 50); let best = 0; caps.forEach(c => { if (Math.abs(-c.phi * .92 - yaw) < Math.abs(-caps[best].phi * .92 - yaw)) best = c.k; }); focus = best; dragUntil = performance.now() + 1500; userFocusUntil = performance.now() + 8000; }
  dragYaw = null; drag0 = null;
});
// ---------- go ----------
// start just before the recorded kill is emitted, so it reaches the amp a moment after the page settles
function layout() { resize(); buildTimeline(); camera(1); }
addEventListener('resize', () => { layout(); kick(.5); });
layout();
const killEp = SETS.A.episodes.find(e => e.kind === 'kill');
const T0 = +((location.hash.match(/t=([\d.]+)/) || [])[1] || (killEp ? killEp.b0 * BS - .05 : 2.3));
if (RM) { E.reset((killEp ? killEp.b0 * BS + .012 : T0) + E.lead()); for (let i = 0; i < 40; i++) readCells(.05); draw(1, 0); ui(); document.fonts && document.fonts.ready.then(() => { layout(); draw(1, 0); ui(); }); }
else { E.reset(T0); looping = true; requestAnimationFrame(frame);
  addEventListener('load', () => { if (!E.audio && !E.ov.some(Boolean)) E.reset(T0); });
  document.fonts && document.fonts.ready.then(() => layout()); }
