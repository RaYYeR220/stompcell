// Stompcell: what the warm copy is worth. The same riff and the same faults recorded on QNX with three
// fallbacks, one row each: a level strip with its dropouts marked, and its audio on one shared position,
// so switching rows while one plays continues at the same moment. Everything drawn comes from the
// strip data web/build.mjs packs from the runs' traces; the figures beside the strips are in the page.
(() => {
  const D = JSON.parse(document.getElementById('cmp-data').textContent);
  const root = document.getElementById('cmp'), tip = document.getElementById('cmpTip');
  const SEC = D.seconds, PER = D.per;
  const u8 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
  const REF = u8(D.ref), COLS = REF.length;

  const rows = [...root.querySelectorAll('.cmp-row')].map(el => {
    const r = D.runs[el.dataset.run];
    const audio = document.createElement('audio');
    audio.preload = 'none'; audio.src = r.audio; root.append(audio);
    const btn = el.querySelector('.cmp-play');
    return {
      el, btn, audio, label: btn.getAttribute('aria-label').replace(/^Play /, ''),
      name: el.querySelector('.cmp-name b').textContent.trim(),
      cv: el.querySelector('canvas'), strip: el.querySelector('.cmp-strip'), layer: document.createElement('canvas'),
      env: u8(r.env), car: u8(r.carried), drop: u8(r.drop), copy: r.fallback === 'same',
    };
  });
  let cur = null, t = 0, hoverT = -1, raf = 0;

  // ---------- the strips: fault windows, the fault-free level behind, this run's level, dropouts in a lane below
  function paintLayer(R) {
    const dpr = Math.min(2, devicePixelRatio || 1), w = R.cv.clientWidth, h = R.cv.clientHeight;
    const W = Math.max(1, Math.round(w * dpr)), H = Math.max(1, Math.round(h * dpr));
    R.cv.width = R.layer.width = W; R.cv.height = R.layer.height = H;
    const g = R.layer.getContext('2d');
    g.clearRect(0, 0, W, H);
    g.fillStyle = 'rgba(236,238,232,.06)';
    for (const [a, b] of D.windows) { const x0 = Math.round(a / SEC * W); g.fillRect(x0, 0, Math.round(b / SEC * W) - x0, H); }
    const lane = Math.round(7 * dpr), pad = Math.round(6 * dpr), mid = pad + (H - lane - 2 * pad) / 2, amp = mid - pad;
    const hpx = Math.max(1, Math.round(.5 * dpr));
    for (let X = 0; X < W; X++) {
      const i0 = Math.floor(X / W * COLS), i1 = Math.min(COLS, Math.max(i0 + 1, Math.floor((X + 1) / W * COLS)));
      let ref = 0, env = 0, car = 0, drop = 0;
      for (let i = i0; i < i1; i++) { if (REF[i] > ref) ref = REF[i]; if (R.env[i] > env) env = R.env[i]; car += R.car[i]; drop += R.drop[i]; }
      const ra = Math.pow(ref / 255, .75) * amp, ea = Math.pow(env / 255, .75) * amp;
      g.fillStyle = 'rgba(236,238,232,.2)'; g.fillRect(X, mid - ra, 1, 2 * ra);
      g.fillStyle = R.copy && car ? 'rgba(255,176,32,.95)' : 'rgba(236,238,232,.72)';
      g.fillRect(X, mid - ea, 1, Math.max(hpx, 2 * ea));
      if (drop) {
        g.fillStyle = `rgba(255,74,28,${(.6 + .4 * Math.min(1, drop / ((i1 - i0) * PER))).toFixed(3)})`;
        g.fillRect(X, H - lane - Math.round(2 * dpr), 1, lane);
      }
    }
  }
  function draw(R) {
    const g = R.cv.getContext('2d'), W = R.cv.width, H = R.cv.height, dpr = W / Math.max(1, R.cv.clientWidth);
    g.clearRect(0, 0, W, H); g.drawImage(R.layer, 0, 0);
    if (hoverT >= 0) { g.fillStyle = 'rgba(236,238,232,.5)'; g.fillRect(Math.round(hoverT / SEC * W), 0, Math.max(1, Math.round(dpr)), H); }
    if (cur) {
      const x = Math.round(t / SEC * W), lw = Math.max(1, Math.round(1.5 * dpr));
      g.fillStyle = cur === R ? '#eceee8' : 'rgba(236,238,232,.45)'; g.fillRect(x - (lw >> 1), 0, lw, H);
    }
  }
  const drawAll = () => rows.forEach(draw);
  const layout = () => { rows.forEach(paintLayer); drawAll(); };

  // ---------- audio: one row plays at a time; switching rows keeps the position
  const playing = () => cur && !cur.audio.paused;
  function setUi() {
    rows.forEach(R => {
      const on = R === cur, p = on && !R.audio.paused;
      R.el.classList.toggle('on', on); R.el.classList.toggle('playing', p);
      R.btn.setAttribute('aria-label', `${p ? 'Pause' : 'Play'} ${R.label}`);
    });
  }
  function loop() {
    raf = 0;
    if (playing()) t = cur.audio.currentTime;
    drawAll();
    if (playing()) raf = requestAnimationFrame(loop);
  }
  function seekAudio(a, s) {
    if (a.readyState >= 1) a.currentTime = s;
    else { a.currentTime = s; a.addEventListener('loadedmetadata', () => { if (Math.abs(a.currentTime - s) > .05) a.currentTime = s; }, { once: true }); }
  }
  function play(R, at) {
    if (at == null) at = playing() ? cur.audio.currentTime : t;
    if (at >= SEC - .05) at = 0;
    rows.forEach(x => { if (x !== R && !x.audio.paused) x.audio.pause(); });
    cur = R; t = at;
    seekAudio(R.audio, at);
    R.audio.play().then(() => { setUi(); if (!raf) raf = requestAnimationFrame(loop); }).catch(() => setUi());
    setUi(); drawAll();
  }
  function pause() { if (cur) { t = cur.audio.currentTime; cur.audio.pause(); } setUi(); drawAll(); }
  rows.forEach(R => {
    R.btn.addEventListener('click', () => { if (R === cur && playing()) pause(); else play(R); });
    R.audio.addEventListener('ended', () => { if (R === cur) { t = 0; setUi(); drawAll(); } });
    R.audio.addEventListener('pause', () => { if (R === cur) { setUi(); drawAll(); } });
    const tAt = ev => { const r = R.strip.getBoundingClientRect(); return Math.max(0, Math.min(SEC, (ev.clientX - r.left) / r.width * SEC)); };
    R.strip.addEventListener('click', ev => play(R, tAt(ev)));
    R.strip.addEventListener('pointermove', ev => { if (ev.pointerType === 'touch') return; hoverT = tAt(ev); showTip(R, ev); if (!raf) drawAll(); });
    R.strip.addEventListener('pointerleave', () => { hoverT = -1; tip.classList.remove('on'); if (!raf) drawAll(); });
  });
  // another player on the page started (the hero): stop here
  document.addEventListener('play', ev => { if (cur && ev.target !== cur.audio && !rows.some(R => R.audio === ev.target)) pause(); }, true);

  // ---------- crosshair readout: the time, and what each run did there
  function showTip(R, ev) {
    const c = Math.min(COLS - 1, Math.floor(hoverT / SEC * COLS)), span = Math.max(1, Math.round(COLS / Math.max(1, R.cv.clientWidth)));
    const at = (arr) => { let v = 0; for (let i = Math.max(0, c - span); i <= Math.min(COLS - 1, c + span); i++) v += arr[i]; return v; };
    const head = document.createElement('b'); head.textContent = `${hoverT.toFixed(2)} s`;
    const lines = rows.map(x => {
      const p = document.createElement('p'), a = document.createElement('span'), b = document.createElement('span');
      a.textContent = x.name;
      b.textContent = at(x.drop) ? 'dropout' : (x.copy && at(x.car)) ? 'copy carried' : 'ok';
      p.append(a, b); return p;
    });
    tip.replaceChildren(head, ...lines); tip.classList.add('on');
    const rr = root.getBoundingClientRect(), sr = R.strip.getBoundingClientRect(), w = tip.offsetWidth, h = tip.offsetHeight;
    const x = Math.max(0, Math.min(rr.width - w, ev.clientX - rr.left + 14)), y = sr.top - rr.top - h - 8;
    tip.style.transform = `translate(${x.toFixed(0)}px,${y.toFixed(0)}px)`;
  }

  // ---------- go: draw now, fetch the audio once the section is near
  layout();
  addEventListener('resize', layout);
  if (document.fonts) document.fonts.ready.then(layout);
  if ('IntersectionObserver' in window) {
    const io = new IntersectionObserver(es => { if (es.some(e => e.isIntersecting)) { rows.forEach(R => { R.audio.preload = 'auto'; }); io.disconnect(); } }, { rootMargin: '600px 0px' });
    io.observe(root);
  }
})();
