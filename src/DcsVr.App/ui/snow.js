'use strict';
// Snow for the holidays, 1 December to 6 January: it falls over the interface and settles on a few buttons and cards and
// along the bottom of the window. A click on a button shakes its snow off. It costs nothing in flight: it stops while DCS
// runs, while the window is hidden, after two minutes without input, with Windows' animations off and with the switch
// under Help > Updates and notices off. Never in the offline checks and pictures, unless they ask (dcsSnow.preview).
(() => {
  const SETTLES = '.launch-pair,.home-notice,.banner,.home-card,#featureList .button,.button.primary', KEY = 'holidaySnow';
  const STEP = 4, FPS = 30, IDLE = 120000, FLAKES = 70;
  const inSeason = (d = new Date()) => d.getMonth() === 11 || (d.getMonth() === 0 && d.getDate() <= 6);
  const wanted = () => { try { return localStorage.getItem(KEY) !== 'off'; } catch { return true; } };
  const still = matchMedia('(prefers-reduced-motion:reduce)'), rand = (a, b) => a + Math.random() * (b - a);
  let forced = false, canvas = null, g = null, W = 0, H = 0, frame = 0, last = 0, lookedUp = 0, input = performance.now();
  let flakes = [], places = [];
  const piles = new WeakMap(), ground = {};   // the snow on each element: heights every STEP pixels, and their limits
  const allowed = () => (forced || (inSeason() && !window.offlineFixture)) && wanted() && (forced || !still.matches) && !document.hidden && !(typeof state === 'object' && state?.dcsRunning);

  const newFlake = (top = true) => { const near = Math.random(); return {x:rand(-20, W + 20), y:top ? rand(-40, -4) : rand(-20, H), r:.8 + near * 1.9, v:20 + near * 34, sway:rand(5, 16), turn:rand(0, 6.3), a:.28 + near * .5}; };
  /** The pile of an element this wide: kept while the width stays, started with a light dusting. */
  function pileFor(key, width, most) {
    let p = key === ground ? ground.pile : piles.get(key);
    const n = Math.max(2, Math.round(width / STEP) + 1);
    if (p && p.h.length === n) return p;
    const a = rand(0, 6.3), b = rand(0, 6.3);
    p = {h:new Float32Array(n), max:new Float32Array(n)};
    for (let i = 0; i < n; i++) {
      const x = i * STEP, edge = key === ground ? 1 : Math.sin(Math.min(1, Math.min(x, width - x) / 18) * Math.PI / 2);
      p.max[i] = Math.max(0, most * edge * (.72 + .18 * Math.sin(x / 47 + a) + .1 * Math.sin(x / 19 + b)));
      p.h[i] = p.max[i] * .45;
    }
    if (key === ground) ground.pile = p; else piles.set(key, p);
    return p;
  }
  function lookUp(now) {
    if (now - lookedUp > 400) { lookedUp = now; places = [...document.querySelectorAll(SETTLES)].filter(e => e.offsetParent && !e.closest('dialog')).slice(0, 16).map(el => ({el, inner:Boolean(el.closest('#scrollArea'))})); }
    const area = document.getElementById('scrollArea').getBoundingClientRect(), out = [{x:0, y:H, w:W, pile:pileFor(ground, W, 11)}];
    for (const {el, inner} of places) {
      const r = el.getBoundingClientRect(); if (r.width < 40 || (inner && (r.top < area.top + 8 || r.top > area.bottom - 12))) continue;
      out.push({el, x:r.left + 4, y:r.top + 1, w:r.width - 8, pile:pileFor(el, r.width - 8, r.width > 300 ? 6 : 5)});
    }
    return out;
  }
  function settle(p, x, amount) {
    const c = Math.round(x / STEP);
    for (let k = -3; k <= 3; k++) { const i = c + k; if (i >= 0 && i < p.h.length) p.h[i] = Math.min(p.max[i], p.h[i] + amount * (1 - Math.abs(k) * .24)); }
    // Loose snow slides: the steps around the flake level out.
    for (let i = Math.max(1, c - 6); i < Math.min(p.h.length - 1, c + 7); i++) p.h[i] = Math.min(p.max[i], p.h[i] * .5 + (p.h[i - 1] + p.h[i + 1]) * .25);
  }
  function draw(s) {
    const {h} = s.pile, n = h.length, dx = s.w / (n - 1);
    g.beginPath(); g.moveTo(s.x, s.y); g.lineTo(s.x, s.y - h[0]);
    for (let i = 1; i < n; i++) g.quadraticCurveTo(s.x + (i - 1) * dx, s.y - h[i - 1], s.x + (i - .5) * dx, s.y - (h[i - 1] + h[i]) / 2);
    g.lineTo(s.x + s.w, s.y - h[n - 1]); g.lineTo(s.x + s.w, s.y); g.closePath(); g.fill();
  }
  function step(now) {
    frame = 0;
    if (!allowed()) { stop(); return; }
    if (now - input > IDLE) return;             // the picture stays; the next movement of the mouse goes on
    frame = requestAnimationFrame(step);
    if (now - last < 1000 / FPS - 3) return;
    const dt = Math.min(.1, (now - last) / 1000); last = now;
    const on = lookUp(now);
    g.clearRect(0, 0, W, H);
    for (const f of flakes) {
      const before = f.y; f.turn += dt * .9; f.y += f.v * dt; f.x += Math.sin(f.turn) * f.sway * dt;
      if (f.puff) { f.x += f.vx * dt; f.v += 160 * dt; }
      const s = on.find(o => f.x >= o.x && f.x <= o.x + o.w && (t => before <= t && f.y >= t)(o.y - o.pile.h[Math.min(o.pile.h.length - 1, Math.round((f.x - o.x) / STEP))]));
      if (s) settle(s.pile, f.x - s.x, f.r * (s.el ? .55 : .8));
      if (s || f.y > H + 6) { if (f.puff) f.gone = true; else Object.assign(f, newFlake()); }
    }
    flakes = flakes.filter(f => !f.gone);
    for (const f of flakes) { g.globalAlpha = f.a; g.beginPath(); g.arc(f.x, f.y, f.r, 0, 6.3); g.fill(); }
    g.globalAlpha = .94; for (const s of on) draw(s);
  }
  function size() {
    if (!canvas) return;
    const d = Math.min(1.5, devicePixelRatio || 1); W = innerWidth; H = innerHeight;
    canvas.width = Math.round(W * d); canvas.height = Math.round(H * d); g.setTransform(d, 0, 0, d, 0, 0); g.fillStyle = '#eef4fb';
  }
  function stop() { cancelAnimationFrame(frame); frame = 0; canvas?.remove(); canvas = g = null; flakes = []; }
  function start() {
    const row = document.getElementById('snowRow'); if (row) row.hidden = !(forced || inSeason());
    if (!allowed()) { stop(); return; }
    if (!canvas) {
      canvas = document.createElement('canvas'); canvas.id = 'snow'; canvas.setAttribute('aria-hidden', 'true'); document.body.append(canvas);
      g = canvas.getContext('2d'); size(); flakes = Array.from({length:FLAKES}, () => newFlake(false));
    }
    if (!frame) { last = performance.now(); frame = requestAnimationFrame(step); }
  }
  /** A click on something snow lies on: most of it falls off. */
  function shake(e) {
    const el = canvas && e.target.closest?.(SETTLES), p = el && piles.get(el); if (!p) return;
    const r = el.getBoundingClientRect(), from = r.width > 300 ? e.clientX : null;
    for (let i = 0; i < p.h.length; i++) if (from === null || Math.abs(r.left + 4 + i * STEP - from) < 60) p.h[i] *= .15;
    for (let i = 0; i < 16; i++) flakes.push({...newFlake(), x:from === null ? rand(r.left, r.right) : from + rand(-50, 50), y:r.top + 2, r:rand(.8, 2), v:rand(-50, 0), vx:rand(-30, 30), sway:0, a:.85, puff:true});
  }
  const wake = () => { input = performance.now(); if (canvas && !frame) start(); };
  for (const type of ['pointermove', 'pointerdown', 'keydown', 'wheel']) addEventListener(type, wake, {passive:true, capture:true});
  addEventListener('pointerdown', shake, {passive:true, capture:true});
  addEventListener('resize', () => { size(); wake(); });
  document.addEventListener('visibilitychange', start); still.addEventListener('change', start);
  const box = document.getElementById('snowOn');
  if (box) { box.checked = wanted(); box.addEventListener('change', () => { try { localStorage.setItem(KEY, box.checked ? 'on' : 'off'); } catch { } start(); }); }
  setInterval(() => { if (!canvas || !allowed()) start(); }, 4000);
  start();
  window.dcsSnow = {inSeason, get running() { return Boolean(canvas); }, get flakes() { return flakes.length; },
    /** The offline checks and pictures: on or off whatever the date; `seconds` of snowfall at once. */
    preview(on, seconds = 0) { forced = on; stop(); start(); if (canvas) for (let t = 0; t < seconds * FPS; t++) { last -= 1000 / FPS; cancelAnimationFrame(frame); step(performance.now()); } }};
})();
