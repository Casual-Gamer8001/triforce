/* ((Triforce, 12-05) The seasonal layer over the launcher's look (season.css): the launcher names the season in its hello
   (launcher/Logic/Season.cs: Christmas from December 1 to January 6 by the PC's date, TRIFORCE_SEASON=christmas|off over
   it); <html> gets the class season-xmas and this file draws the season's light on one canvas over the pages (under the
   bar, the sound panel, the details drawer and every sheet). All of it is light, nothing is a picture of a thing:

   - snow at three depths: many small dim flakes far off, fewer brighter ones nearer, and a few large soft out-of-focus ones
     close by; they fall slowly with a sway and a wind that rises and falls;
   - snow settling along the bottom edge (a soft white glow, drifts made of overlapping light, growing in over the first
     minute) and a light dusting along the top edge;
   - holiday lights along the top edge: soft glows in red, gold, green and warm white hung in shallow swags, each twinkling
     slowly on its own; and a few large warm out-of-focus lights in the upper corners;
   - now and then a glint of light runs onto the gold trim of the page (the picture's frame, Play, the rule, a framed box).

   Drawn with requestAnimationFrame only while the window is shown. Nothing while the game runs or over the benchmark; no
   snow over the Character page's model (its colors are being judged), its lights stay. With prefers-reduced-motion nothing
   moves: no snow, and the lights, the drift and the dusting are drawn once, still. */
'use strict';
(function () {
  const W = 1280, H = 800;
  const cv = document.getElementById('snow'); if (!cv) return;
  const g = cv.getContext('2d', { alpha: true });
  const still = matchMedia('(prefers-reduced-motion: reduce)');
  const QUIET = ['playing', 'brun'];   // (nothing drawn: the game is running, the benchmark)
  const NO_SNOW = ['char'];            // (no flakes over the model's colors)
  const MIN_MS = 1000 / 60 - 2;        // (the least time between two drawings: a 60 Hz screen still draws every refresh)
  let on = false, raf = 0, idle = 0, lastT = 0, since = 0, ratio = 0, cleared = true;
  let flakes = null, sp = null, lights = null, corners = null, glint = null;

  let seed = 0x2F6E2B1;
  const rnd = () => (seed = (seed * 1664525 + 1013904223) >>> 0) / 4294967296;
  const pick = ([a, b]) => a + (b - a) * rnd();
  const canvas = (w, h) => { const c = document.createElement('canvas'); c.width = w; c.height = h; return c; };
  /* a round soft light, white to clear: stops [at, alpha] */
  function disc(size, rgb, stops) {
    const c = canvas(size, size), x = c.getContext('2d'), r = x.createRadialGradient(size / 2, size / 2, 0, size / 2, size / 2, size / 2);
    for (const [at, a] of stops) r.addColorStop(at, `rgba(${rgb},${a})`);
    x.fillStyle = r; x.fillRect(0, 0, size, size);
    return c;
  }
  /* a band of soft mounds of light (the drift at the bottom, the dusting at the top): ellipses of light, overlapping */
  function band(h, top, count, rx, ry) {
    const c = canvas(W, h), x = c.getContext('2d');
    for (let i = 0; i < count; i++) {
      const cx = -60 + (W + 120) * (i + rnd() * 0.8) / count, ex = pick(rx), ey = pick(ry), cy = top ? -ey * 0.25 : h + ey * 0.2;
      x.save(); x.translate(cx, cy); x.scale(ex / 64, ey / 64);
      const r = x.createRadialGradient(0, 0, 0, 0, 0, 64);
      r.addColorStop(0, 'rgba(240,245,255,.5)'); r.addColorStop(0.45, 'rgba(236,242,255,.26)'); r.addColorStop(0.75, 'rgba(230,238,255,.07)'); r.addColorStop(1, 'rgba(230,238,255,0)');
      x.fillStyle = r; x.beginPath(); x.arc(0, 0, 64, 0, 6.2832); x.fill(); x.restore();
    }
    return c;
  }
  function makeSprites() {
    const LIGHT = { red: '255,72,84', gold: '255,198,96', green: '96,226,132', warm: '255,232,190' };
    const s = {
      flake: disc(64, '248,250,255', [[0, 1], [0.28, 0.78], [0.55, 0.26], [0.8, 0.06], [1, 0]]),
      // (out of focus: a flatter disc with a soft rim)
      bokeh: disc(64, '240,246,255', [[0, 0.55], [0.55, 0.5], [0.78, 0.32], [0.92, 0.1], [1, 0]]),
      drift: band(64, false, 30, [70, 140], [18, 40]),
      dust: band(14, true, 46, [24, 70], [5, 11]),
      glint: canvas(64, 64), glow: {}, core: {},
    };
    for (const k in LIGHT) {
      s.glow[k] = disc(64, LIGHT[k], [[0, 0.9], [0.16, 0.62], [0.42, 0.2], [0.72, 0.05], [1, 0]]);
      s.core[k] = disc(16, k === 'warm' ? '255,250,236' : LIGHT[k].split(',').map(v => Math.min(255, +v + 70)).join(','), [[0, 1], [0.5, 0.85], [1, 0]]);
    }
    const x = s.glint.getContext('2d');   // (a glint: a small hot point with a thin flare across and a shorter one up)
    x.drawImage(disc(64, '255,244,204', [[0, 1], [0.12, 0.6], [0.3, 0.08], [1, 0]]), 0, 0);
    for (const [w, h] of [[64, 2], [2, 40]]) {
      const lg = w > h ? x.createLinearGradient(0, 0, 64, 0) : x.createLinearGradient(0, 12, 0, 52);
      lg.addColorStop(0, 'rgba(255,244,204,0)'); lg.addColorStop(0.5, 'rgba(255,248,220,.9)'); lg.addColorStop(1, 'rgba(255,244,204,0)');
      x.fillStyle = lg; x.fillRect(32 - w / 2, 32 - h / 2, w, h);
    }
    return s;
  }

  /* the flakes: [share, radius, fall px/s, alpha, sway px, sprite] by depth (far, near, close by and out of focus) */
  const DEPTHS = [[0.66, [0.9, 1.7], [7, 12], [0.32, 0.56], [3, 8], 'flake'], [0.27, [1.9, 3.0], [12, 20], [0.42, 0.68], [6, 14], 'flake'],
    [0.07, [9, 15], [24, 36], [0.08, 0.15], [14, 26], 'bokeh']];
  const COUNT = 120;
  function spawn(f, top) {
    let u = rnd(), d = 0;
    while (d < DEPTHS.length - 1 && u > DEPTHS[d][0]) { u -= DEPTHS[d][0]; d++; }
    const D = DEPTHS[d];
    f.d = d; f.r = pick(D[1]); f.v = pick(D[2]); f.a = pick(D[3]); f.sw = pick(D[4]); f.s = D[5];
    f.x = -40 + rnd() * (W + 80); f.y = top ? -f.r * 2 - rnd() * 60 : rnd() * H;
    f.p = rnd() * 6.283; f.w = 0.25 + rnd() * 0.35;   // (the sway's phase and pace, rad/s)
    return f;
  }
  /* the lights along the top: shallow swags between points just above the window's edge, from beside the crest's greeting to
     the window's own buttons (the corners keep their larger warm lights) */
  function makeLights() {
    const out = [], kinds = ['red', 'gold', 'green', 'warm'], anchors = [236, 540, 845, 1150];
    let n = 0;
    for (let i = 0; i + 1 < anchors.length; i++) {
      const a = anchors[i], b = anchors[i + 1], sag = 11 + rnd() * 4, count = Math.round((b - a) / 42);
      for (let j = 1; j < count; j++) {
        const t = j / count, x = a + (b - a) * t + (rnd() - 0.5) * 6;
        out.push({ x, y: -1 + 4 * sag * t * (1 - t), k: kinds[n++ % 4], r: 11 + rnd() * 4, per: 2.8 + rnd() * 3, ph: rnd() * 6.283, base: 0.5 + rnd() * 0.15 });
      }
    }
    return out;
  }
  const CORNERS = [[70, 38, 78, 'gold', 0.10], [168, 86, 40, 'red', 0.08], [26, 120, 46, 'warm', 0.07], [1206, 44, 86, 'warm', 0.08],
    [1110, 104, 42, 'green', 0.07], [1262, 140, 50, 'gold', 0.07]];

  /* the gold trim a glint may run onto, on the page shown: points on its edges, in the design's pixels */
  const TRIM = '.frame .edge, .play:not(.off), .rule, .fbox, .portal, .gline, .sc.on .p, .f.on, .evilhd, .ehpack';
  function trimPoint() {
    const page = typeof screen === 'string' && document.getElementById('s-' + screen), win = document.getElementById('win');
    if (!page || !win) return null;
    const wr = win.getBoundingClientRect(), k = wr.width / W;
    const els = [...page.querySelectorAll(TRIM)].map(e => e.getBoundingClientRect()).filter(r => r.width > 20 && r.height > 1 && r.bottom > wr.top && r.top < wr.bottom);
    if (!els.length || !k) return null;
    const r = els[Math.floor(rnd() * els.length)], side = rnd();
    const x = side < 0.8 ? r.left + r.width * (0.12 + 0.76 * rnd()) : side < 0.9 ? r.left : r.right;
    const y = side < 0.4 ? r.top : side < 0.8 ? r.bottom : r.top + r.height * (0.2 + 0.6 * rnd());
    return { x: (x - wr.left) / k, y: (y - wr.top) / k };
  }

  function size() {
    // (the canvas at the window's own pixels, up to twice the design's: soft light needs no more)
    const k = Math.min(innerWidth / W, innerHeight / H) * (window.devicePixelRatio || 1), r = Math.max(1, Math.min(2, k));
    if (Math.abs(r - ratio) < 0.01) return;
    ratio = r; cv.width = Math.round(W * r); cv.height = Math.round(H * r); cleared = true;
  }
  function clear() { g.setTransform(1, 0, 0, 1, 0, 0); g.clearRect(0, 0, cv.width, cv.height); cleared = true; }
  function frame(t) {
    raf = 0;
    if (!on) return;
    const quiet = typeof screen === 'string' && QUIET.includes(screen);   // (app.js's page now)
    if (quiet || document.hidden) {
      if (!cleared) clear();
      lastT = 0;
      if (!document.hidden) idle = setTimeout(() => { idle = 0; request(); }, 400);
      return;
    }
    request();
    // ((Triforce, 12-06) at most about 60 drawings a second: on a 144 to 360 Hz screen every refresh redrew the whole canvas
    // for snow that moves a few pixels a second)
    if (lastT && t - lastT < MIN_MS) return;
    const dt = lastT ? Math.min(0.1, (t - lastT) / 1000) : 0; lastT = t; since += dt;
    g.setTransform(ratio, 0, 0, ratio, 0, 0);
    g.clearRect(0, 0, W, H);
    cleared = false;
    // the snow settled at the bottom (growing in over the first minute) and the dusting along the top
    g.globalAlpha = 0.75 + 0.25 * Math.min(1, since / 60);
    g.drawImage(sp.drift, 0, H - sp.drift.height);
    g.globalAlpha = 0.85;
    g.drawImage(sp.dust, 0, 0);
    // the warm lights in the upper corners, breathing slowly
    for (const [x, y, r, k, a] of corners) {
      g.globalAlpha = a * (0.8 + 0.2 * Math.sin(t / 2600 + x));
      g.drawImage(sp.glow[k], x - r, y - r, r * 2, r * 2);
    }
    // the falling snow
    if (!(typeof screen === 'string' && NO_SNOW.includes(screen))) {
      const wind = 4 + 4 * Math.sin(t / 8000) + 2 * Math.sin(t / 2700);
      for (const f of flakes) {
        f.y += f.v * dt; f.x += wind * (0.45 + f.d * 0.4) * dt;
        if (f.y > H + f.r * 2 || f.x > W + 40) spawn(f, true);
        const x = f.x + Math.sin(f.p + t / 1000 * f.w) * f.sw;
        // (in from the top softly; the near ones fade before the bottom, the far ones settle into the drift)
        const fade = Math.min(1, (f.y + 30) / 90) * Math.max(0, Math.min(1, (H * (f.d === 2 ? 0.9 : 1.0) - f.y) / (H * 0.18)));
        if (fade <= 0) continue;
        g.globalAlpha = f.a * fade;
        const s = f.r * 2;
        g.drawImage(sp[f.s], x - s, f.y - s, s * 2, s * 2);
      }
    }
    // the lights along the top, each twinkling on its own
    for (const l of lights) {
      const tw = l.base + (1 - l.base) * (0.5 + 0.5 * Math.sin(t / 1000 * 6.283 / l.per + l.ph));
      g.globalAlpha = 0.85 * tw;
      g.drawImage(sp.glow[l.k], l.x - l.r * 1.6, l.y - l.r * 1.6, l.r * 3.2, l.r * 3.2);
      g.globalAlpha = Math.min(1, 0.55 + 0.45 * tw);
      g.drawImage(sp.core[l.k], l.x - 3.5, l.y - 3.5, 7, 7);
    }
    // a glint on the gold trim now and then
    if (!glint || t > glint.end + glint.wait) {
      const p = trimPoint();
      glint = p ? { ...p, start: t, end: t + 900, wait: 1400 + rnd() * 2200, s: 22 + rnd() * 12 } : { start: t, end: t, wait: 1500 };
    }
    if (glint.x !== undefined && t < glint.end) {
      const u = (t - glint.start) / (glint.end - glint.start), a = Math.pow(Math.sin(Math.PI * u), 2), s = glint.s * (0.65 + 0.35 * a);
      g.globalAlpha = 0.9 * a;
      g.drawImage(sp.glint, glint.x - s, glint.y - s, s * 2, s * 2);
    }
    g.globalAlpha = 1;
  }
  function request() { if (!raf && on) raf = requestAnimationFrame(frame); }
  function stop() {
    if (raf) cancelAnimationFrame(raf); raf = 0;
    if (idle) clearTimeout(idle); idle = 0;
    clear(); lastT = 0;
  }
  /* the still look (prefers-reduced-motion): the settled snow, the dusting, the lights at rest; drawn once */
  function drawStill() {
    size(); clear();
    g.setTransform(ratio, 0, 0, ratio, 0, 0);
    g.globalAlpha = 1; g.drawImage(sp.drift, 0, H - sp.drift.height);
    g.globalAlpha = 0.85; g.drawImage(sp.dust, 0, 0);
    for (const [x, y, r, k, a] of corners) { g.globalAlpha = a * 0.9; g.drawImage(sp.glow[k], x - r, y - r, r * 2, r * 2); }
    for (const l of lights) {
      g.globalAlpha = 0.85 * (l.base + 0.2); g.drawImage(sp.glow[l.k], l.x - l.r * 1.6, l.y - l.r * 1.6, l.r * 3.2, l.r * 3.2);
      g.globalAlpha = 0.85; g.drawImage(sp.core[l.k], l.x - 3, l.y - 3, 6, 6);
    }
    g.globalAlpha = 1; cleared = false;
  }
  function update() {
    // ((12-08) the light look (lite.css, Linux): still, as with less motion asked for)
    const season = document.documentElement.classList.contains('season-xmas');
    const want = season && !still.matches && !document.documentElement.classList.contains('lite');
    if (season && !sp) { sp = makeSprites(); lights = makeLights(); corners = CORNERS; flakes = Array.from({ length: COUNT }, () => spawn({}, false)); }
    if (want !== on) { on = want; if (on) { since = 0; size(); request(); } else stop(); }
    if (season && !want) drawStill();
  }
  /* the launcher's word: app.js calls this with the hello's season (the browser preview's stand-in, demo.js, sends one too) */
  window.seasonSet = function (season) {
    document.documentElement.classList.toggle('season-xmas', season === 'christmas');
    update();
  };
  addEventListener('resize', () => { if (on) size(); else if (sp && document.documentElement.classList.contains('season-xmas')) drawStill(); });
  document.addEventListener('visibilitychange', () => { if (!document.hidden) { lastT = 0; request(); } });
  if (still.addEventListener) still.addEventListener('change', update);
})();
