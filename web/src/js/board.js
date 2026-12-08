// Stompcell board.
// LIVE when a bridge answers /api/status (same origin, or ?bridge=http://localhost:8080): the status
// stream drives the view, buttons and sliders write to /dev/stompcell through the bridge, audio is the
// engine's live output. REPLAY otherwise: the same view, driven block by block by a recorded QNX run.
(() => {
  const META = JSON.parse(document.getElementById('board-meta').textContent);
  const STG = META.stages, BPS = META.bps, PERIOD = META.periodUs, BUDGET = META.budgets, FB = META.fb, XF = META.xfade;
  const H_NAMES = META.healthNames;
  const $ = id => document.getElementById(id);
  const fmtN = n => Math.round(n).toLocaleString('en-US');
  const fmtUs = us => us >= 10000 ? `${(us / 1000).toFixed(1)} ms` : `${fmtN(us)} µs`;
  const fmtT = b => `${(b / BPS).toFixed(3)} s`;
  const qs = new URLSearchParams(location.search);
  const BASE = (qs.get('bridge') || '').replace(/\/+$/, '');
  const CROSS = !!BASE && !BASE.startsWith(location.origin);
  const set = (el, txt) => { if (el.textContent !== txt) el.textContent = txt; };
  const attr = (el, k, v) => { if (el.getAttribute(k) !== v) el.setAttribute(k, v); };
  const el = (tag, cls, html) => { const e = document.createElement(tag); if (cls) e.className = cls; if (html != null) e.innerHTML = html; return e; };
  const esc = s => String(s).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  let MODE = 'wait';

  // ---------------------------------------------------------------- lanes: a tile per cell, its warm copy below
  const CMDS = ['kill', 'hang', 'garbage', 'heal'];
  const lanes = STG.map((s, k) => {
    const lane = el('div', 'lane');
    const tile = el('article', 'tile');
    tile.dataset.h = 'live';
    tile.innerHTML = `<header><h3>${s}</h3><span class="pill"><i></i><b>…</b></span></header>
      <p class="proc"><span class="pid">pid …</span><span class="pn">process …</span></p>
      <p class="inc">no incidents yet</p>
      <div class="budget"><div class="bar"><i class="fill"></i><i class="max"></i><i class="cap"></i></div>
        <p><span><b class="last">…</b> <span class="lk"></span></span><span>/ ${fmtN(BUDGET[k])} µs</span></p></div>
      <dl class="ctr">${['ok', 'late', 'dead', 'garbage', 'benched', 'kills'].map(n => `<div><dt>${n}</dt><dd data-n="${n}">…</dd></div>`).join('')}</dl>
      <div class="acts" role="group" aria-label="Faults for the ${s} cell">${CMDS.map(c => `<button data-c="${c}" disabled>${c[0].toUpperCase() + c.slice(1)}</button>`).join('')}</div>`;
    const slot = el('div', 'slot', `<span class="sl">spine · warm copy</span><b>${esc(FB[k])}</b><div class="row"><span class="st">standing by</span><div class="mix"><i></i></div></div>`);
    slot.dataset.on = '0';
    lane.append(tile, slot); $('lanes').append(lane);
    const q = sel => tile.querySelector(sel);
    const r = {
      tile, slot, pill: q('.pill b'), pid: q('.pid'), pn: q('.pn'), inc: q('.inc'), fill: q('.fill'), max: q('.max'), last: q('.last'), lk: q('.lk'),
      dd: Object.fromEntries([...tile.querySelectorAll('dd')].map(d => [d.dataset.n, d])),
      btn: Object.fromEntries([...tile.querySelectorAll('.acts button')].map(b => [b.dataset.c, b])),
      st: slot.querySelector('.st'), mix: slot.querySelector('.mix i'),
    };
    Object.values(r.btn).forEach(b => b.addEventListener('click', () => onCellButton(k, b.dataset.c, b)));
    return r;
  });

  // ---------------------------------------------------------------- render one view (live status or a replayed block)
  const S = { mode: $('sMode'), block: $('sBlock'), silent: $('sSilent'), over: $('sOver'), max: $('sMax'), pid: $('sPid'), preset: $('sPreset') };
  function render(v) {
    set(S.mode, v.mode); set(S.block, fmtN(v.block)); set(S.silent, fmtN(v.silent));
    set(S.over, fmtN(v.overruns)); set(S.max, fmtUs(v.spineMax)); set(S.pid, v.spinePid ? String(v.spinePid) : '—'); set(S.preset, v.preset || '—');
    v.cells.forEach((c, k) => {
      const r = lanes[k];
      if (r.tile.dataset.h !== c.health) r.tile.dataset.h = c.health;
      set(r.pill, c.health);
      set(r.pid, c.pid ? `pid ${c.pid}` : c.pidNote || 'pid —');
      set(r.pn, `process ${fmtN(c.processes)}`);
      const inc = c.incident;
      set(r.inc, inc ? inc.text : 'no incidents yet');
      const rec = inc && inc.recent ? inc.worst : '';
      if ((r.tile.dataset.recent || '') !== rec) r.tile.dataset.recent = rec;
      const b = BUDGET[k];
      if (c.lastUs == null) { r.fill.style.width = '0%'; set(r.last, '—'); set(r.lk, c.lastNone || 'not asked'); r.fill.classList.remove('over'); }
      else {
        const w = Math.min(100, c.lastUs / b * 100).toFixed(1) + '%';
        if (r.fill.style.width !== w) r.fill.style.width = w;
        r.fill.classList.toggle('over', c.lastUs > b);
        set(r.last, fmtN(c.lastUs)); set(r.lk, `µs ${c.lastLabel}`);
      }
      const mw = Math.min(100, (c.maxUs || 0) / b * 100).toFixed(1) + '%';
      if (r.max.style.left !== mw) r.max.style.left = mw;
      attr(r.max, 'title', `max ${fmtUs(c.maxUs || 0)}`);
      for (const n of ['ok', 'late', 'dead', 'garbage', 'benched', 'kills']) {
        const d = r.dd[n], val = c[n] || 0; set(d, fmtN(val));
        const cls = val === 0 ? 'z' : (n !== 'ok' && c.hot && c.hot[n]) ? 'hot' : '';
        if (d.className !== cls) d.className = cls;
      }
      const on = c.health !== 'live' || (c.carry || 0) > 0;
      if (r.slot.dataset.on !== (on ? '1' : '0')) r.slot.dataset.on = on ? '1' : '0';
      set(r.st, c.carryText || (on ? 'carrying' : 'standing by'));
      const mw2 = `${Math.round((c.carry == null ? .5 : c.carry) * 100)}%`;
      if (r.mix.style.width !== mw2) r.mix.style.width = mw2;
    });
  }

  // ---------------------------------------------------------------- event log
  const logEl = $('log');
  function logLine(t, stage, html, cls, flash) {
    const li = el('li', (cls || '') + (flash ? ' new' : ''), `<span class="t">${esc(t)}</span><span class="s">${esc(stage)}</span><span class="x">${html}</span>`);
    logEl.prepend(li);
    while (logEl.children.length > 80) logEl.lastChild.remove();
    const empty = logEl.querySelector('.empty'); if (empty) empty.remove();
  }
  function transitionHtml(from, to) {
    const w = n => n === 'down' ? `<strong>${esc(n)}</strong>` : (n === 'benched' || n === 'recovering') ? `<em>${esc(n)}</em>` : esc(n);
    return `${w(from)} → ${w(to)}`;
  }
  function logEmpty(txt) { logEl.innerHTML = ''; logEl.append(el('li', 'empty', esc(txt))); }

  // ---------------------------------------------------------------- incidents: a cell leaving "live" until it is back.
  // A kill is over in a few dozen milliseconds, faster than the status stream samples, so each tile keeps
  // its last incident (from the health events) on screen: what happened, when, and how long until it was back.
  const SEV = { live: 0, recovering: 1, benched: 2, down: 3 };
  function lastIncident(events, b) {
    let cur = null;
    for (const e of events) {
      if (e.block > b) break;
      if (e.from === 'live' && e.to !== 'live') cur = { b0: e.block, worst: e.to, b1: null, last: e.block };
      else if (cur && cur.b1 == null) { if (SEV[e.to] > SEV[cur.worst]) cur.worst = e.to; cur.last = e.block; if (e.to === 'live') cur.b1 = e.block; }
    }
    if (!cur) return null;
    const ms = n => fmtN(n / BPS * 1000);
    return {
      worst: cur.worst,
      text: cur.b1 != null ? `${cur.worst} at ${fmtT(cur.b0)}\nlive again ${ms(cur.b1 - cur.b0)} ms later` : `${cur.worst} since ${fmtT(cur.b0)}\nthe spine's copy carries it`,
      recent: cur.b1 == null || b - cur.b1 < 1.5 * BPS,
    };
  }

  // ---------------------------------------------------------------- parameters
  const params = META.params.map(p => {
    const step = p.max - p.min > 10 ? 0.5 : 0.01;
    const wrap = el('div', 'param');
    const id = 'p-' + p.key.replace('.', '-');
    wrap.innerHTML = `<label for="${id}"><span>${p.key}</span><output for="${id}">${p.value}</output></label><input type="range" id="${id}" min="${p.min}" max="${p.max}" step="${step}" value="${p.value}" disabled>`;
    $('params').append(wrap);
    const input = wrap.querySelector('input'), out = wrap.querySelector('output');
    const paint = () => { input.style.setProperty('--p', ((input.value - p.min) / (p.max - p.min) * 100).toFixed(1) + '%'); set(out, (+input.value).toFixed(step < 0.1 ? 2 : 1)); };
    paint();
    let timer = 0;
    input.addEventListener('input', () => { paint(); clearTimeout(timer); timer = setTimeout(() => sendParam(p.key, input.value), 120); });
    return { ...p, input, paint };
  });
  const pnote = el('p', 'pnote'); $('params').append(pnote);

  // ---------------------------------------------------------------- output scope: level envelope + live waveform
  const scope = $('scope'), sc = scope.getContext('2d');
  let actx = null, analyser = null, wave = null;
  function ensureAnalyser(audio) {
    if (analyser) return;
    try {
      actx = new (window.AudioContext || window.webkitAudioContext)();
      const src = actx.createMediaElementSource(audio);
      analyser = actx.createAnalyser(); analyser.fftSize = 2048; wave = new Float32Array(analyser.fftSize);
      src.connect(analyser); analyser.connect(actx.destination);
    } catch (e) { analyser = null; }
  }
  // env: { rms: Uint8Array-like (0..255), carried: Uint8Array-like (0/1), n } newest last
  function drawScope(env) {
    const dpr = Math.min(2, devicePixelRatio || 1), w = scope.clientWidth, h = scope.clientHeight;
    if (scope.width !== Math.round(w * dpr) || scope.height !== Math.round(h * dpr)) { scope.width = Math.round(w * dpr); scope.height = Math.round(h * dpr); }
    sc.setTransform(dpr, 0, 0, dpr, 0, 0); sc.clearRect(0, 0, w, h);
    const mid = h / 2, amp = mid - 10;
    sc.fillStyle = 'rgba(236,238,232,.08)'; sc.fillRect(0, mid - .5, w, 1);
    for (let i = 1; i < 6; i++) sc.fillRect(Math.round(w * i / 6), 8, 1, h - 16);
    if (env && env.n) {
      const cols = Math.max(1, Math.floor(w)), per = env.n / cols;
      for (let x = 0; x < cols; x++) {
        const i0 = Math.floor(x * per), i1 = Math.max(i0 + 1, Math.floor((x + 1) * per));
        let m = 0, car = 0;
        for (let i = i0; i < i1 && i < env.n; i++) { if (env.rms[i] > m) m = env.rms[i]; if (env.carried[i]) car = 1; }
        const a = Math.pow(m / 255, .75) * amp;
        sc.fillStyle = car ? 'rgba(255,176,32,.85)' : 'rgba(236,238,232,.32)';
        sc.fillRect(x, mid - a, 1, Math.max(1, 2 * a));
      }
      sc.fillStyle = 'rgba(236,238,232,.9)'; sc.fillRect(w - 1.5, 6, 1.5, h - 12);
    }
    if (analyser && audioOn) {
      analyser.getFloatTimeDomainData(wave);
      let peak = 0.05; for (let i = 0; i < wave.length; i++) peak = Math.max(peak, Math.abs(wave[i]));
      sc.strokeStyle = 'rgba(236,238,232,.95)'; sc.lineWidth = 1.25; sc.beginPath();
      for (let i = 0; i < wave.length; i++) { const x = i / (wave.length - 1) * w, y = mid - wave[i] / peak * amp * .9; i ? sc.lineTo(x, y) : sc.moveTo(x, y); }
      sc.stroke();
    }
  }

  // ---------------------------------------------------------------- audio
  const audio = $('baud'), playB = $('bplay');
  let audioOn = false;
  function setPlayUi(on, label) { audioOn = on; playB.classList.toggle('on', on); set(playB.querySelector('span'), on ? 'Pause' : label); }

  // ================================================================= LIVE
  let live = null; // { es, status, seen:Set, trace }
  async function probe() {
    if (qs.has('replay')) return null;
    try {
      const ctl = new AbortController(), to = setTimeout(() => ctl.abort(), 2500);
      const r = await fetch(BASE + '/api/status', { cache: 'no-store', signal: ctl.signal });
      clearTimeout(to);
      if (!r.ok) { if (r.body) r.body.cancel(); return null; }
      const j = await r.json();
      return j && Array.isArray(j.cells) && j.cells.length === STG.length ? j : null;
    } catch (e) { return null; }
  }
  function liveView(s) {
    return {
      mode: s.mode, block: s.block, silent: s.silent_blocks, overruns: s.overruns, spineMax: s.spine_max_us, spinePid: s.spine_pid, preset: s.preset,
      cells: s.cells.map((c, k) => ({
        incident: lastIncident(live.events[k], s.block),
        stage: c.stage, health: c.health, pid: c.pid > 0 ? c.pid : null, pidNote: c.pid > 0 ? '' : 'no process', processes: c.processes,
        ok: c.ok, late: c.late, dead: c.dead, garbage: c.garbage, benched: c.benched, recovered: c.recovered, kills: c.kills,
        lastUs: c.last_us > 0 ? c.last_us : null, lastLabel: 'cell time', lastNone: 'no block yet', maxUs: c.max_us,
        carry: c.health === 'live' ? 0 : c.health === 'recovering' ? null : 1,
        carryText: c.health === 'live' ? 'standing by' : c.health === 'recovering' ? 'handing back' : 'carrying',
        hot: { late: c.health !== 'live', dead: c.health === 'down', garbage: c.health === 'benched', benched: c.health === 'benched', kills: c.health === 'down' },
      })),
    };
  }
  function onStatus(s) {
    live.status = s;
    const fresh = [];
    for (const e of s.events || []) {
      const key = `${e.block}|${e.stage}|${e.from}|${e.to}`;
      if (live.seen.has(key)) continue;
      live.seen.add(key); fresh.push(e);
    }
    fresh.sort((a, b) => a.block - b.block).forEach(e => {
      const k = STG.indexOf(e.stage);
      if (k >= 0) { live.events[k].push(e); if (live.events[k].length > 200) live.events[k].shift(); }
      logLine(fmtT(e.block), e.stage, transitionHtml(e.from, e.to), '', live.primed);
    });
    live.primed = true;
    render(liveView(s));
  }
  function setMode(m, txt) { MODE = m; const b = $('mode'); b.dataset.mode = m; set($('modeTxt'), txt); }
  async function startLive(first) {
    document.body.classList.add('board-live');
    const host = BASE ? BASE.replace(/^https?:\/\//, '') : location.host;
    setMode('live', `Live · QNX engine at ${host}`);
    set($('bsub'), `${STG.length} cell processes and the spine, live from the engine.`);
    $('hint').innerHTML = `Buttons write to <code>/dev/stompcell/cell/&lt;stage&gt;</code>: kill sends SIGKILL; hang, garbage and heal flip the cell's fault switch.`;
    set($('logNote'), 'health changes, newest first');
    set($('scopeNote'), 'last 1 s from /dev/stompcell/trace · amber where the spine carried a stage');
    live = { seen: new Set(), primed: false, status: first, trace: null, events: STG.map(() => []) };
    logEmpty('Connected. Health changes will appear here.');
    onStatus(first);
    lanes.forEach(r => Object.values(r.btn).forEach(b => { b.disabled = false; b.title = `echo ${b.dataset.c} > /dev/stompcell/cell/${r.tile.querySelector('h3').textContent}`; }));
    // parameters: current values from the preset file
    try {
      const txt = await (await fetch(BASE + '/api/preset', { cache: 'no-store' })).text();
      const vals = {}; txt.split(/\r?\n/).forEach(l => { const m = l.match(/^\s*([a-z_.]+)\s*=\s*(\S+)/); if (m) vals[m[1]] = m[2]; });
      params.forEach(p => { if (vals[p.key] != null) p.input.value = vals[p.key]; p.input.disabled = false; p.paint(); });
      set(pnote, `Writes /dev/stompcell/param/<key>. The cells apply a change at their next block.`);
    } catch (e) { params.forEach(p => { p.input.disabled = false; }); set(pnote, 'Could not read the preset; sliders start from the recorded values.'); }
    set($('paramNote'), first.preset ? `preset ${first.preset}` : '');
    // status stream
    const es = new EventSource(BASE + '/api/stream');
    live.es = es;
    es.onmessage = ev => { try { onStatus(JSON.parse(ev.data)); if (MODE !== 'live') setMode('live', `Live · QNX engine at ${host}`); } catch (e) { /* a partial frame: wait for the next */ } };
    es.onerror = () => setMode('lost', `Reconnecting to ${host}…`);
    // level envelope from the spine's trace file
    const pollTrace = async () => {
      try {
        const r = await fetch(BASE + '/api/trace', { cache: 'no-store' });
        if (r.ok) {
          const lines = (await r.text()).trim().split(/\r?\n/).slice(1);
          const n = lines.length, rms = new Float32Array(n), car = new Uint8Array(n);
          lines.forEach((l, i) => { const v = l.split(','); rms[i] = +v[2]; car[i] = v.slice(3, 8).some(x => +x !== 0) ? 1 : 0; });
          live.peak = Math.max(live.peak || 0.02, ...rms);
          live.trace = { n, rms: Uint8Array.from(rms, x => Math.min(255, x / live.peak * 255)), carried: car };
        }
      } catch (e) { /* keep the last envelope */ }
      setTimeout(pollTrace, 200);
    };
    pollTrace();
    // audio: the engine's output as an endless WAV
    if (CROSS) audio.crossOrigin = 'anonymous';
    setPlayUi(false, 'Listen live');
    playB.onclick = () => {
      if (audioOn) { audio.pause(); audio.removeAttribute('src'); audio.load(); setPlayUi(false, 'Listen live'); return; }
      audio.src = BASE + '/api/audio.wav?t=' + Date.now();
      ensureAnalyser(audio); if (actx && actx.state === 'suspended') actx.resume();
      set(playB.querySelector('span'), 'Buffering…');
      audio.play().then(() => setPlayUi(true)).catch(() => setPlayUi(false, 'Listen live'));
    };
    set($('btime'), 'engine output, live');
    const loop = () => { drawScope(live.trace); requestAnimationFrame(loop); };
    loop();
  }
  async function post(path, body) {
    const r = await fetch(BASE + path, { method: 'POST', body: String(body), headers: { 'Content-Type': 'text/plain' } });
    let j = null; try { j = await r.json(); } catch (e) { /* not JSON */ }
    if (!r.ok) throw new Error((j && j.error) || `HTTP ${r.status}`);
    return j;
  }
  async function sendParam(key, value) {
    if (MODE !== 'live' && MODE !== 'lost') return;
    try { await post(`/api/param/${key}`, value); logLine('now', 'param', `${esc(key)} = ${esc(value)}`, 'me', true); }
    catch (e) { logLine('now', 'param', `<strong>${esc(key)} rejected</strong> · ${esc(e.message)}`, 'me', true); }
  }

  // ================================================================= REPLAY
  const RP = { cache: {}, d: null, name: 'fault', t: 0, last: -1, playing: true };
  const b64u8 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
  const b64u16 = s => new Uint16Array(b64u8(s).buffer);
  function decode(d) {
    const N = d.N;
    const spine = b64u16(d.spine), rms = b64u8(d.rms);
    const overCum = new Int32Array(N + 1), spineMax = new Uint16Array(N), silentCum = new Int32Array(N + 1);
    const silentSet = new Set(d.silentBlocks);
    for (let b = 0; b < N; b++) {
      overCum[b + 1] = overCum[b] + (spine[b] > PERIOD ? 1 : 0);
      spineMax[b] = Math.max(b ? spineMax[b - 1] : 0, spine[b]);
      silentCum[b + 1] = silentCum[b] + (silentSet.has(b) ? 1 : 0);
    }
    const carried = new Uint8Array(N);
    const cells = d.cells.map((c, k) => {
      const rh = b64u8(c.rh), g8 = b64u8(c.g8), rtt = b64u16(c.rtt);
      const cum = { ok: new Int32Array(N + 1), late: new Int32Array(N + 1), dead: new Int32Array(N + 1), garbage: new Int32Array(N + 1),
        benched: new Int32Array(N + 1), recovered: new Int32Array(N + 1), restarts: new Int32Array(N + 1), kills: new Int32Array(N + 1) };
      const killAt = new Set(d.kills.filter(x => x.stage === c.stage).map(x => x.block));
      const rttMax = new Uint16Array(N);
      for (let b = 0; b < N; b++) {
        const r = rh[b] & 7, h = rh[b] >> 3, ph = b ? rh[b - 1] >> 3 : h;
        for (const n in cum) cum[n][b + 1] = cum[n][b];
        if (r === 0) cum.ok[b + 1]++; else if (r === 1) cum.late[b + 1]++; else if (r === 2) cum.dead[b + 1]++; else if (r === 3) cum.garbage[b + 1]++;
        if (b && h === 1 && ph !== 1) cum.benched[b + 1]++;
        if (b && h === 0 && ph === 3) cum.recovered[b + 1]++;
        if (b && h === 3 && ph === 2) cum.restarts[b + 1]++;   // a new process registered after the old one was gone
        if (killAt.has(b)) cum.kills[b + 1]++;
        rttMax[b] = Math.max(b ? rttMax[b - 1] : 0, rtt[b]);
        if (g8[b] < XF) carried[b] = 1;
      }
      const events = d.events.filter(e => e.stage === c.stage).sort((a, b) => a.block - b.block);
      return { stage: c.stage, rh, g8, rtt, rttMax, cum, events, pid0: d.pids[c.stage] || null };
    });
    const log = [
      ...d.events.map(e => ({ block: e.block, stage: e.stage, html: transitionHtml(e.from, e.to) })),
      ...d.faults.map(f => ({ block: f.block, stage: f.stage, html: f.kind === 'kill' ? `<strong>fault: SIGKILL</strong> to pid ${f.pid}` : `<em>fault: ${esc(f.kind)}</em> switched on in pid ${f.pid}`, first: true })),
      ...d.kills.map(x => ({ block: x.block, stage: x.stage, html: `<strong>still stuck: the spine kills it</strong>, a new process starts` })),
    ].sort((a, b) => a.block - b.block || (b.first ? 1 : 0) - (a.first ? 1 : 0));
    return { ...d, spine, rms, overCum, spineMax, silentCum, cells, carried, log };
  }
  async function loadRun(name) {
    if (!RP.cache[name]) RP.cache[name] = fetch(`/data/replay-${name}.json`).then(r => { if (!r.ok) throw new Error(`replay data ${r.status}`); return r.json(); }).then(decode);
    return RP.cache[name];
  }
  function replayView(b) {
    const d = RP.d;
    return {
      mode: `replay · ${d.mode}`, block: b, silent: d.silentCum[b + 1], overruns: d.overCum[b + 1], spineMax: d.spineMax[b], spinePid: null, preset: d.preset,
      cells: d.cells.map((c, k) => {
        const rh = c.rh[b], r = rh & 7, h = rh >> 3, g = c.g8[b] / XF, cu = n => c.cum[n][b + 1];
        const restarts = cu('restarts') + cu('kills');
        const carry = (h === 0 && r === 0) ? 0 : (h === 3 && r === 0) ? 1 - g : 1;
        return {
          incident: lastIncident(c.events, b),
          stage: c.stage, health: H_NAMES[h], pid: restarts ? null : c.pid0, pidNote: restarts ? 'new process' : 'pid —',
          processes: 1 + restarts, ok: cu('ok'), late: cu('late'), dead: cu('dead'), garbage: cu('garbage'), benched: cu('benched'), recovered: cu('recovered'), kills: cu('kills'),
          lastUs: c.rtt[b] > 0 ? c.rtt[b] : null, lastLabel: 'round trip', lastNone: h === 1 ? 'benched' : h === 2 ? 'gone' : r === 1 ? 'late' : r === 3 ? 'garbage' : 'not asked',
          maxUs: c.rttMax[b], carry,
          carryText: carry === 0 ? 'standing by' : carry === 1 ? 'carrying' : `handing back · ${Math.round(carry * 100)}%`,
          hot: { late: r === 1, dead: r === 2, garbage: r === 3, benched: h === 1, kills: h === 1 && cu('kills') > 0 },
        };
      }),
    };
  }
  function replayLog(b, flash) {
    const d = RP.d;
    if (b < RP.logB || RP.logI < 0) { logEl.innerHTML = ''; RP.logI = 0; }
    let added = 0;
    while (RP.logI < d.log.length && d.log[RP.logI].block <= b) {
      const e = d.log[RP.logI++]; logLine(fmtT(e.block), e.stage, e.html, '', flash && added < 6); added++;
    }
    if (!logEl.children.length) logEmpty('Nothing has happened yet in this run.');
    RP.logB = b;
  }
  function replayEnvelope(b) {
    const d = RP.d, n = Math.round(1.5 * BPS), N = d.N;
    if (!RP.env || RP.env.n !== n) RP.env = { n, rms: new Uint8Array(n), carried: new Uint8Array(n) };
    for (let i = 0; i < n; i++) { const j = ((b - n + 1 + i) % N + N) % N; RP.env.rms[i] = d.rms[j]; RP.env.carried[i] = d.carried[j]; }
    return RP.env;
  }
  // mini timeline
  const btl = $('btl'), bph = $('bph');
  function buildReplayTimeline() {
    const d = RP.d, sp = $('bspans'); sp.innerHTML = '';
    d.episodes.forEach(e => {
      const s = el('span', e.kind === 'stall' ? 'span stall' : 'span');
      s.style.left = (e.b0 / d.N * 100) + '%'; s.style.width = Math.max(.5, (e.end - e.b0) / d.N * 100) + '%';
      s.title = e.kind === 'stall' ? `${(e.b0 / BPS).toFixed(1)} s · the VM stalled; ${e.stages.join(', ')} benched together` : `${(e.b0 / BPS).toFixed(1)} s · ${e.stage} ${e.kind}`;
      sp.append(s);
    });
    btl.setAttribute('aria-valuemax', (d.N / BPS).toFixed(1));
  }
  function seek(t, play) {
    const L = RP.d.N / BPS; RP.t = ((t % L) + L) % L;
    if (audioOn) audio.currentTime = RP.t;
    if (play) RP.playing = true;
    RP.force = true;
  }
  const tAt = x => { const r = btl.getBoundingClientRect(); return Math.max(0, Math.min(1, (x - r.left) / r.width)) * RP.d.N / BPS; };
  let scrub = false;
  btl.addEventListener('pointerdown', e => { if (MODE !== 'replay') return; scrub = true; btl.setPointerCapture(e.pointerId); seek(tAt(e.clientX)); });
  btl.addEventListener('pointermove', e => { if (scrub) seek(tAt(e.clientX)); });
  btl.addEventListener('pointerup', () => { scrub = false; });
  btl.addEventListener('pointercancel', () => { scrub = false; });
  btl.addEventListener('keydown', e => {
    const dd = { ArrowLeft: -.5, ArrowRight: .5, PageDown: -2, PageUp: 2 }[e.key];
    if (dd == null || MODE !== 'replay') return; e.preventDefault(); seek(RP.t + dd);
  });
  function replayButtons() {
    const d = RP.d;
    lanes.forEach((r, k) => {
      const s = STG[k];
      CMDS.forEach(c => {
        const b = r.btn[c];
        const f = c === 'heal' ? d.faults.find(x => x.stage === s) : d.faults.find(x => x.stage === s && x.kind === c);
        const ep = f && d.episodes.find(e => e.stage === s && e.kind === f.kind);
        b.disabled = !f; b.classList.toggle('rec', !!f);
        b.dataset.jump = f ? (c === 'heal' && ep ? Math.max(0, ep.end - XF - 30) : Math.max(0, f.block - Math.round(.3 * BPS))) : '';
        b.title = !f ? 'Not in this recording. Connect a running engine to inject it.'
          : c === 'heal' ? `Recorded: ${s} handed back at ${ep ? (ep.end / BPS).toFixed(2) : '?'} s. Jump there.`
            : `Recorded: ${s} ${c} at ${(f.block / BPS).toFixed(1)} s. Jump there.`;
      });
    });
    const n = d.faults.length;
    $('hint').innerHTML = n
      ? `Replay. <b>Amber</b> buttons jump to the ${n} faults injected in this run; connect a running engine to inject your own.`
      : 'Replay of the clean run: no faults were injected. The dashed span is a stall of the virtual machine.';
  }
  async function useRun(name) {
    RP.d = await loadRun(name); RP.name = name; RP.force = true; RP.logI = -1; RP.logB = 0;
    $('brun').querySelectorAll('button').forEach(b => b.setAttribute('aria-pressed', String(b.dataset.run === name)));
    set($('bsub'), RP.d.label + '.');
    buildReplayTimeline(); replayButtons();
    const was = audioOn, t = RP.t;
    audio.src = RP.d.audio; audio.loop = true;
    if (was) { audio.currentTime = t; audio.play().catch(() => setPlayUi(false, 'Listen')); }
  }
  async function startReplay() {
    setMode('replay', 'Replay of a recorded QNX run');
    set($('logNote'), 'from the run report');
    params.forEach(p => { p.input.disabled = true; p.paint(); });
    set(pnote, `Recorded with preset ${META.preset}. The sliders write to a running engine when the board is connected to one.`);
    set($('paramNote'), `preset ${META.preset}`);
    setPlayUi(false, 'Listen');
    try { await useRun(qs.get('run') === 'clean' ? 'clean' : 'fault'); }
    catch (e) { set($('modeTxt'), 'Recorded run unavailable'); logEmpty(String(e.message || e)); return; }
    seek(+(qs.get('t') || 0));
    $('brun').addEventListener('click', ev => { const b = ev.target.closest('button'); if (b && b.dataset.run !== RP.name) useRun(b.dataset.run); });
    playB.onclick = () => {
      if (audioOn) { audio.pause(); setPlayUi(false, 'Listen'); return; }
      ensureAnalyser(audio); if (actx && actx.state === 'suspended') actx.resume();
      audio.currentTime = RP.t;
      audio.play().then(() => { setPlayUi(true); RP.playing = true; }).catch(() => setPlayUi(false, 'Listen'));
    };
    let prev = performance.now();
    const loop = now => {
      const dt = Math.min(.1, (now - prev) / 1000); prev = now;
      const L = RP.d.N / BPS;
      if (audioOn && !audio.paused) RP.t = audio.currentTime % L;
      else if (RP.playing && !scrub) RP.t = (RP.t + dt) % L;
      const b = Math.min(RP.d.N - 1, Math.floor(RP.t * BPS));
      if (b !== RP.last || RP.force) {
        render(replayView(b)); replayLog(b, !RP.force && b > RP.last && b - RP.last < BPS / 2);
        RP.force = false;
        bph.style.left = (RP.t / L * 100) + '%'; btl.setAttribute('aria-valuenow', RP.t.toFixed(1));
        set($('btime'), `${RP.t.toFixed(3)} s`);
        RP.last = b;
      }
      drawScope(replayEnvelope(b));
      requestAnimationFrame(loop);
    };
    requestAnimationFrame(loop);
  }

  // ---------------------------------------------------------------- cell buttons (both modes)
  async function onCellButton(k, cmd, b) {
    if (MODE === 'replay') { if (b.dataset.jump !== '') seek(+b.dataset.jump / BPS, true); return; }
    b.classList.add('busy');
    try { await post(`/api/cell/${STG[k]}`, cmd); logLine('now', STG[k], `you: ${esc(cmd)}`, 'me', true); }
    catch (e) { logLine('now', STG[k], `<strong>${esc(cmd)} failed</strong> · ${esc(e.message)}`, 'me', true); }
    finally { setTimeout(() => b.classList.remove('busy'), 250); }
  }

  // ---------------------------------------------------------------- go
  (async () => {
    const first = await probe();
    if (first) startLive(first); else startReplay();
  })();
})();
