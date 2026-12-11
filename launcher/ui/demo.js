/* The stand-in for the launcher when this page is opened in a plain browser (a design preview): it answers the page's
   messages with made-up data and sped-up timings. Inside the launcher this file does nothing. Its pictures and sounds
   (img/save*.jpg, img/game/*, audio/*) are only there in a lab copy, never in the repo or the exe. */
'use strict';
// ((Triforce, 12-06) the VR tab's stand-in state
const VROLD = { sha: '02da17029e7f8c5b0f4e7a3cdb1d2e9a6b7c8d90', short: '02da170', date: '2026-12-06T03:09:49Z', message: 'Merge upstream Triforce v0.9.3' };
const VRNEW = { sha: '97710a14905b9f147e21b7ac4f3189fba05ddc2b', short: '97710a1', date: '2026-12-06T17:48:47Z', message: 'Merge pull request #29 from Casual-Gamer8001/hos-watch-vbs' };
const VR = { installed: null, latest: null, checked: null, checking: false, checkError: '', update: false, busy: false, step: '', frac: 0, failure: '', running: false, folder: 'C:\\Users\\you\\Games\\Triforce VR', mainReady: true, repo: 'ParchmentWolf/triforce', branch: 'vr-support' };
(function () {
  if (window.chrome && window.chrome.webview || window.external && typeof window.external.sendMessage === 'function') return;
  let out = null;
  const emit = m => setTimeout(() => out && out(m), 0);
  const FILES = [
    { slot: 4, label: 'File 4', place: 'Castle Town Market', when: 'yesterday', meta: '12 h 40 min played · Saved yesterday, 21:40', time: '12 h 40 min played', pic: 'img/save3.jpg', last: true },
    { slot: 2, label: 'File 2', place: 'Castle grounds', when: '16 Nov', meta: '9 h 05 min played · Saved 16 Nov', time: '9 h 05 min played', pic: 'img/save1.jpg' },
    { slot: 1, label: 'File 1', place: 'Lake Hylia', when: '15 Nov', meta: '7 h 31 min played · Saved 15 Nov', time: '7 h 31 min played', pic: 'img/save0.jpg' },
    { slot: 3, label: 'File 3', place: 'Kokiri Forest', when: '12 Nov', meta: '0 h 48 min played · Saved 12 Nov', time: '0 h 48 min played', pic: 'img/save2.jpg' },
    { slot: 5, label: 'File 5', place: 'Hyrule Field', when: '11 Nov', meta: '3 h 12 min played · Saved 11 Nov', time: '3 h 12 min played', pic: 'img/save4.jpg' },
    { slot: 6, label: 'File 6', place: 'Hyrule Castle', when: '9 Nov', meta: '5 h 50 min played · Saved 9 Nov', time: '5 h 50 min played', pic: 'img/save5.jpg' },
  ];
  const NEWS = { title: 'New in 0.5.2', items: [{ b: 'Battle music', p: 'ends again after the last enemy.' }, { b: 'Menu text', p: 'always shows on every screen.' }, { b: 'Updates', p: 'download 12 MB and keep your shaders.' }], more: true };
  const st = { lang: 'English (US)', folder: 'D:\\Games\\Triforce', ver: '0.5.2', update: false, timer: 0, kind: '', evil: 0, pack: { have: 'none', busy: false, frac: 0, line: '', size: '18.4 GB' }, packTimer: 0, sound: { music: .4, sfx: .7, muted: false } };
  const SET = () => [
    { h: 'Launcher' }, { id: 'music', label: 'Music', kind: 'slider' }, { id: 'sfx', label: 'Sounds', kind: 'slider' },
    { id: 'autostart', label: 'Start with Windows', value: 'No', actLabel: 'Change' },
    { h: 'Game' }, { id: 'folder', label: 'Game folder', value: st.folder, actLabel: 'Move' }, { id: 'glang', label: 'Game language', value: st.lang, actLabel: 'Change' },
    { id: 'dlss', label: 'NVIDIA DLSS', value: 'Not included', actLabel: 'Include' }, { id: 'rebuild', label: 'Build the game again', value: 'About 45 minutes', actLabel: 'Build' },
    { h: 'Shortcuts' }, { id: 'desktop', label: 'Desktop shortcut', value: 'Yes', actLabel: 'Change' }, { id: 'steam', label: 'Steam', value: 'Not added', actLabel: 'Add to Steam' },
    { h: 'Help' }, { id: 'logs', label: 'Log folder', value: '', actLabel: 'Open' }, { id: 'versions', label: 'Versions', value: 'launcher 1.0.0 · game ' + st.ver, actLabel: 'Copy report' },
    { h: 'Remove' }, { id: 'uninstall', label: 'Uninstall Triforce', value: 'Your saves stay', actLabel: 'Uninstall', danger: true },
  ];
  function home() {
    const s = { t: 'state', files: FILES, settings: SET(), bench: { available: true, ready: true, last: 'Not run yet on this PC', results: false }, sound: st.sound };
    // ((Triforce, 11-25) the game's own settings, Evil HD's row alone: the home screen's switch shows it)
    s.gameopts = { tabs: [{ id: 'graphics', name: 'Graphics' }], locked: false, note: '', data: { graphics: [{ h: 'Evil HD', rows: [
      { key: 'evil_hd', label: 'Evil HD', value: st.evil ? 'On' : 'Off', v: st.evil, kind: 'choice', lo: 0, hi: 1, step: 1, restart: false, help: 'The fullest picture the game can give, for a powerful PC.' }] }] } };
    s.texpack = Object.assign({}, st.pack);   // ((Triforce, 11-25) the Remastered textures row
    s.hs = Object.assign({}, HS);   // ((Triforce, 12-07) the Hyrule Survivors row
    if (st.update) {
      s.home = { mode: 'update', eb: 'An update is ready', title: 'Version 0.5.3', meta: '12 MB download · About 4 minutes · your saves and mods stay', button: 'Update', act: 'update',
        links: [{ html: '<b>Play 0.5.2 first</b>', act: 'playold' }, { html: 'See all changes', act: 'open:changes' }], news: { title: 'New in 0.5.3', items: [{ b: 'RX 580', p: 'no more white speckles on grass and Link.' }, { b: 'Controller', p: 'LB and RB reach every menu tab.' }, { b: 'Mods', p: 'the whole list, and online co-op.' }] } };
      s.pill = { text: 'Update ready', dot: 'amber', act: 'update' };
    } else {
      s.home = { mode: 'ready', button: 'Play', act: 'play', links: [{ html: `Version ${st.ver} · <b>up to date</b>` }, { html: esc(st.folder), act: 'open:game' }], news: NEWS };
      s.pill = { text: 'Up to date · ' + st.ver, dot: '' };
    }
    return s;
  }
  // ((Triforce, 12-05) the season, as Logic/Season.cs says it: ?season=christmas|off in the address, else December 1 to January 6
  function season() {
    const q = (new URLSearchParams(location.search).get('season') || '').toLowerCase(), d = new Date();
    if (q === 'christmas' || q === 'xmas') return 'christmas';
    if (q === 'off' || q === 'none' || q === '0') return '';
    return d.getMonth() === 11 || (d.getMonth() === 0 && d.getDate() <= 6) ? 'christmas' : '';
  }
  function esc(s) { return String(s).replace(/[&<>]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' }[c])); }
  function reveal(name) {
    emit({ t: 'state', media: { art: true, music: true, sfx: true }, reveal: {
      found: `<b>&#9670; Your game is ready to build</b> <em>· ${esc(name)} · version 1.0.0</em>`,
      rows: [{ label: 'Language', value: st.lang, act: 'lang' }, { label: 'Where it goes', value: st.folder, small: '60 GB while building · 212 GB free', act: 'folder' }],
      under: 'About 45 minutes on this PC, the tools included · you can keep using it meanwhile', canBuild: true } });
    emit({ t: 'go', s: 'reveal' });
  }
  function check(name) {
    emit({ t: 'check', st: 'checking', name });
    setTimeout(() => {
      if (!/\.nup$/i.test(name) && !/folder/.test(name)) return emit({ t: 'check', st: 'bad', msg: `${name} is not a .nup file. Drop your .nup, or the folder with romfs and exefs in it.` });
      emit({ t: 'check', st: 'idle' }); reveal(name);
    }, 1200);
  }
  function work(kind) {
    clearInterval(st.timer); st.kind = kind;
    const steps = kind === 'build' ? [['Downloading Triforce\u2019s tools', 2, '262 MB'], ['Reading your game files', 2, '1 min'], ['Translating the game to PC code', 4.5, '11 min'], ['Compiling', 6, '20 min'], ['Preparing shaders for your graphics card', 5, 'about 13 min on an RTX 4070']]
      : [['Downloading 0.5.3', 2.5, '12 MB'], ['Rebuilding the changed code', 4, '3 min'], ['Keeping your shaders', 1.2, 'kept']];
    const mins = kind === 'build' ? 45 : 4, total = steps.reduce((a, s) => a + s[1], 0); let t = 0;
    const path = kind === 'build' ? [{ name: 'Your game', st: 'done' }, { name: 'Build', st: 'now' }, { name: 'Play' }] : [];
    const tick = () => {
      let acc = 0; const p = Math.min(1, t / total), left = Math.ceil(mins * (1 - p));
      emit({ t: 'work', kind, path, eb: kind === 'build' ? 'Building your game' : 'Updating to 0.5.3', title: left <= 1 ? 'Almost done' : `About ${left} minutes left`, frac: p, canStop: true, error: null,
        stopTitle: kind === 'build' ? 'Stop the build?' : 'Stop the update?', stopText: 'What is done so far is kept, so it picks up from here next time.',
        note: kind === 'build' ? 'Keep this window open; you can minimize it. You get a notice when the game is ready.' : 'Your saves, mods and shaders stay.',
        steps: steps.map(([n, s, real]) => { const a = acc; acc += s; return { name: n, st: t >= acc ? 'd' : t >= a ? 'n' : '', right: t >= acc ? real : t >= a ? 'now' : real }; }) });
      if (Math.random() < .3) emit({ t: 'log', lines: ['@@progress ' + p.toFixed(3)] });
    };
    tick(); emit({ t: 'go', s: 'work' });
    st.timer = setInterval(() => {
      t += .1; tick();
      if (t >= total) {
        clearInterval(st.timer);
        setTimeout(() => {
          if (kind === 'build') { emit(Object.assign(home(), { done: { eb: 'Built in 44 minutes', lead: '24 GB in ' + st.folder + ' · shaders ready for your graphics card · your controller works out of the box' } })); emit({ t: 'go', s: 'done' }); }
          else { st.update = false; st.ver = '0.5.3'; NEWS.title = 'New in 0.5.3'; emit(home()); emit({ t: 'go', s: 'home' }); emit({ t: 'toast', html: '<b>&#9670;</b> Updated to 0.5.3 · your saves, mods and shaders stayed', sfx: 'success' }); }
        }, 600);
      }
    }, 100);
  }
  const MODS = [
    { id: 'sq', name: 'Squadala!', sub: 'Online co-op · daurosk · work in progress', state: 'kit', desc: 'Play together online. Installs its own kit beside your game and starts it.' },
    { id: 'a', name: 'Sample: HD Kokiri textures', sub: 'Textures · sample data', state: 'get' }, { id: 'b', name: 'Sample: Classic HUD', sub: 'Interface · sample data', state: 'get' },
    { id: 'c', name: 'Sample: Brighter nights', sub: 'Lighting · sample data', state: 'get' }, { id: 'd', name: 'Sample: Faster text', sub: 'Gameplay · sample data', state: 'get' },
    { id: 'e', name: 'Sample: Ocarina notes on screen', sub: 'Interface · sample data', state: 'get' },
  ];
  const MINE = [{ id: 'm1', name: 'Sample: Quieter Navi', sub: 'In your mods folder', state: 'on', removable: true }, { id: 'm2', name: 'Sample: Tunic recolor', sub: 'In your mods folder', state: 'off', removable: true }];
  // ((Triforce, 12-07) Hyrule Survivors' switch on the line under Play (backend hs.rs hs_state)
  const HS = { author: 'Hyraald', subtitle: 'The Village and the Temple', license: 'CC BY-NC-ND 4.0', installed: null, on: false, folder: null, latest: '2.3.4', bytes: '1 MB', picture: null,
    checked: new Date().toISOString(), due: false, checking: false, busy: false, line: null, update: false, problem: null, supported: true, game: true };
  function mods(tab, q) {
    const items = (tab === 'mine' ? MINE : MODS).filter(m => !q || m.name.toLowerCase().includes(q.toLowerCase()));
    emit({ t: 'state', mods: { tab, items, loaded: true, note: tab === 'mine' ? 'Changes take effect after the game is built again: <b>about 6 minutes</b>.' : '' } });
  }
  // ((Triforce, 12-07) the benchmark's second version: the goal screen, a short pretend run, results with what each test
  // measured (sample numbers: a PC whose Field and Market are the card's, the Forest and the Lake the processor's)
  const BG = { goals: [
      { id: 'smooth60', name: 'Smooth 60', line: 'Every place at 60 or above, as steady as your PC can hold it. Lowers only what measured faster.', est: 'about 3 minutes', tests: 4 },
      { id: 'high', name: 'High refresh (144)', line: "As near to your screen's 144 Hz as your PC can go, everywhere. Lowers only what measured faster.", est: 'about 3 minutes', tests: 4 },
      { id: 'looks', name: 'Best looking at 60', line: 'Turns up what your PC has room for, while every place still holds 60.', est: 'about 3 minutes', tests: 4 }],
    high: true, pick: 'high', v2: true, helpersEst: 'about 1 minute more' };
  function benchGoal() { emit(Object.assign({ t: 'bench', phase: 'goal' }, BG)); emit({ t: 'go', s: 'bgoal' }); }
  const BP = [['Hyrule Field', 131, 104, 'gpu', 94, false], ['Castle Town Market', 118, 88, 'gpu', 97, true], ['Kokiri Forest', 156, 121, 'cpu', null, false], ['Lake Hylia', 171, 138, 'cpu', null, false]];
  const pc = r => { const p = Math.round((r - 1) * 100); return p === 0 ? '0%' : (p > 0 ? '+' : '') + p + '%'; };
  const gm = a => Math.exp(a.reduce((s, x) => s + Math.log(x), 0) / a.length);
  const tst = (id, name, group, verdict, r, changes, o) => Object.assign({ id, name, group, verdict, mean: gm(r), pct: pc(gm(r)), what: '', prettier: false, look: 1, pickable: verdict !== 'slower',
    places: BP.map((p, i) => ({ name: p[0], ratio: r[i], pct: pc(r[i]) })), changes: changes.map(([name, from, to]) => ({ name, from, to })), picked: false }, o || {});
  const BT = {
    faster: () => [
      tst('dlss', 'NVIDIA DLSS Quality', 'upscale', 'helps', [1.31, 1.36, 1.02, 1.01], [['Upscaler', 'Game', 'NVIDIA DLSS'], ['Render resolution', '100% (2560x1440)', 'Quality (67%)']]),
      tst('evil', 'Evil HD off', 'evil', 'helps', [1.12, 1.14, 1.01, 1.0], [['Evil HD', 'On', 'Off']], { look: 2 }),
      tst('grass', "Grass distance Game's", 'grass', 'helps', [1.09, 1.08, 1.0, 1.01], [['Grass distance', '3x', "Game's"]]),
      tst('reshade', 'ReShade preset off', 'reshade', 'nogain', [1.02, 1.03, 1.0, 1.01], [['ReShade preset', 'Clarity', 'Off']], { look: 3 })],
    looks: () => [
      tst('dlaa', 'NVIDIA DLAA', 'upscale', 'costs', [0.8, 0.79, 0.99, 0.98], [['Upscaler', 'Game', 'NVIDIA DLAA']], { prettier: true, look: 3 }),
      tst('shadows', 'Shadow resolution Highest', 'shadows', 'free', [0.98, 0.99, 1.0, 1.0], [['Shadow resolution', "Game's", 'Highest']], { prettier: true }),
      tst('dlss', 'NVIDIA DLSS Quality', 'upscale', 'helps', [1.31, 1.36, 1.02, 1.01], [['Upscaler', 'Game', 'NVIDIA DLSS'], ['Render resolution', '100% (2560x1440)', 'Quality (67%)']]),
      tst('reshade', 'ReShade preset off', 'reshade', 'nogain', [1.02, 1.03, 1.0, 1.01], [['ReShade preset', 'Clarity', 'Off']], { look: 3 })],
  };
  const BV = {
    smooth60: "Your PC already holds <b>60 everywhere</b> at your settings: nothing needs lowering. Not worth it here: ReShade preset off (no real gain measured).",
    high: 'With the picks below 2 of 4 places should hold 144 (now 0). Kokiri Forest and Lake Hylia are held back by the processor: no picture setting changes that. Castle Town Market stuttered while shaders were built; that goes away as you play there. Not worth it here: ReShade preset off (no real gain measured).',
    looks: 'Your PC holds <b>60 everywhere</b> with room to spare, so the picks below make it look better and still hold 60. Castle Town Market stuttered while shaders were built; that goes away as you play there.',
  };
  function benchDone(goal, checked) {
    st.bgoal = goal;
    const tests = goal === 'looks' ? BT.looks() : BT.faster();
    const picks = { smooth60: [], high: ['dlss', 'evil', 'grass'], looks: ['dlaa', 'shadows'] }[goal];
    tests.forEach(t => t.picked = picks.includes(t.id));
    const target = goal === 'high' ? 144 : 60, name = BG.goals.find(g => g.id === goal).name;
    const k = name => tests.filter(t => t.picked).reduce((a, t) => a * t.places.find(p => p.name === name).ratio, 1);
    emit({ t: 'bench', phase: 'done', goal: { id: goal, name, target }, eb: `${name} · ${checked ? '4 min 41 s' : '3 min 6 s'} · NVIDIA GeForce RTX 4070 SUPER`, verdict: BV[goal],
      places: BP.map(([name, fps, low, limit, gpuShare, shaders]) => ({ name, fps, low, limit, gpuShare, shaders, graph: [],
        after: checked ? { fps: Math.round(fps * k(name) * 0.98), low: Math.round(low * k(name) * 1.01) } : null })),
      tests, cap: { name: 'Frame rate cap', from: "Monitor's rate", to: goal === 'high' ? '120' : "60 (the console's)", same: false },
      followups: goal === 'high' && !checked ? [{ id: 'framegen', name: 'Frame generation', what: "makes a frame between each two of the game's (AMD FSR 3.1, any card)", est: 'about 1½ minutes' }] : [],
      auto: false, v2: true, applied: !!checked,
      checked: checked ? { text: goal === 'high' ? 'Measured with your new settings: 3 of 4 places hold 144 (before: 0).' : 'Measured with your new settings: <b>every place holds 60</b> (before: 4 of 4).', worse: false } : null });
  }
  function bench(goal, check) {
    clearInterval(st.timer); let t = 0; const total = 6;
    const P = [{ img: 'img/save4.jpg', name: 'Hyrule Field' }, { img: 'img/save3.jpg', name: 'Castle Town Market' }, { img: 'img/save2.jpg', name: 'Kokiri Forest' }, { img: 'img/save0.jpg', name: 'Lake Hylia' }];
    const name = BG.goals.find(g => g.id === goal).name;
    st.timer = setInterval(() => {
      t += .1; const p = P[Math.min(3, Math.floor(t / total * 4))];
      emit({ t: 'bench', phase: 'run', place: { name: 'Running in the game window', img: p.img }, pass: check ? 'Checking your new settings' : `${name} · 4 settings to test`,
        line: `Scene ${P.indexOf(p) + 1} of 4 · ${p.name}${t % 1.5 > .7 ? ' · Testing NVIDIA DLSS Quality' : ''} · ${Math.round(t * 30)} s`, frac: t / total,
        hint: 'About 3 minutes. The game shows where it is and the frame rate. Leave the controls alone; Esc in the game, or Stop here, ends it.' });
      if (t >= total) { clearInterval(st.timer); emit({ t: 'sfx', id: 'success' }); benchDone(goal, check); }
    }, 100);
  }
  // ((Triforce, 11-25) the Randomizer page: a few of OOTRR's settings, sample seeds, a pretend download and seed)
  const RS = { have: false, frac: 0, busy: false, version: '0.9.0', seeds: [{ id: 'Randomizer K7QW2MPA', seed: 'K7QW2MPA', on: true, sub: 'On · made 24 Nov 2026, 21:10 · OOTRR 0.8.2', settings: 'OOTRR1-AMAQAJQBAETQCAJ', spoiler: true, cos: '' }],
    // ((Triforce, 12-05) OOTRR's update: a newer one found once the page asks)
    upd: { latest: null, builtin: '0.9.0', isBuiltin: true, busy: false, frac: 0, line: '', checking: false, result: '', bad: false, checked: '' },
    seed: 'R4TN8XQE', cos: { music: 'off', sfx: 'off', colors: 'off', title: true }, preset: 'default',
    v: { open_forest: 'closed', zora_fountain: 'closed', shuffle_songs: 'off', shuffle_smallkeys: 'dungeon', bridge: 'vanilla', bridge_rewards: 9, skip_ganon_trials: false, trials: 6, starting_hearts: 3, starting_items: [], enemy_damage: 100, no_heart_drops: false } };
  const RSCHEMA = { prefix: 'OOTRR1-', groups: [{ id: 'world', label: 'World', tip: 'How the world starts.' }, { id: 'shuffle', label: 'Shuffles', tip: '' }, { id: 'keys', label: 'Keys', tip: '' }, { id: 'goal', label: 'Goals', tip: '' }, { id: 'starting', label: 'Starting items', tip: '' }, { id: 'difficulty', label: 'Difficulty', tip: 'All off unless you turn them on.' }],
    presets: [{ id: 'default', name: 'Default', tip: 'OOTRR\'s defaults.' }, { id: 'easy', name: 'Easy', tip: 'Keys are removed, the world is mostly open and the goals are short.' }, { id: 'keysanity', name: 'Keysanity', tip: 'Keys anywhere.' }],
    settings: [
      { id: 'open_forest', label: 'Kokiri Forest', group: 'world', kind: 'choice', tip: 'Whether Mido lets you out of the forest from the start.', choices: [{ id: 'open', label: 'Open', tip: '' }, { id: 'closed', label: 'Closed', tip: '' }] },
      { id: 'zora_fountain', label: "Zora's Fountain", group: 'world', kind: 'choice', tip: 'Whether King Zora starts moved aside.', choices: [{ id: 'closed', label: 'Closed', tip: '' }, { id: 'adult', label: 'Open for adult', tip: '' }, { id: 'open', label: 'Open', tip: '' }] },
      { id: 'shuffle_songs', label: 'Songs', group: 'shuffle', kind: 'choice', tip: 'Where the songs are taught.', choices: [{ id: 'off', label: 'Vanilla', tip: '' }, { id: 'own', label: 'Among the song teachers', tip: '' }, { id: 'anywhere', label: 'Anywhere', tip: '' }] },
      { id: 'shuffle_smallkeys', label: 'Small keys', group: 'keys', kind: 'choice', tip: 'Where small keys can be.', choices: [{ id: 'remove', label: 'Removed', tip: '' }, { id: 'vanilla', label: 'Vanilla', tip: '' }, { id: 'dungeon', label: 'Own dungeon', tip: '' }, { id: 'keysanity', label: 'Anywhere', tip: '' }] },
      { id: 'bridge', label: 'Rainbow Bridge', group: 'goal', kind: 'choice', tip: 'What opens the bridge to Ganon\'s Castle.', choices: [{ id: 'open', label: 'Open', tip: '' }, { id: 'vanilla', label: 'Vanilla', tip: '' }, { id: 'dungeons', label: 'Dungeon rewards', tip: '' }] },
      { id: 'bridge_rewards', label: 'Rewards for the bridge', group: 'goal', kind: 'number', tip: 'How many Stones and Medallions open the bridge.', min: 0, max: 9, step: 1 },
      { id: 'skip_ganon_trials', label: "Skip Ganon's Trials", group: 'goal', kind: 'toggle', tip: 'The barrier is down from the start.' },
      { id: 'trials', label: 'Trials to clear', group: 'goal', kind: 'number', tip: 'How many of the six trials count.', min: 0, max: 6, step: 1 },
      { id: 'starting_hearts', label: 'Starting hearts', group: 'starting', kind: 'number', tip: 'Hearts at the start of a new game.', min: 1, max: 20, step: 1 },
      { id: 'starting_items', label: 'Starting items', group: 'starting', kind: 'multi', tip: 'Items you begin the game with.', choices: [{ id: 'ocarina', label: 'Ocarina', tip: '' }, { id: 'bow', label: 'Bow', tip: '' }, { id: 'hookshot', label: 'Hookshot', tip: '' }, { id: 'hover_boots', label: 'Hover Boots', tip: '' }] },
      { id: 'enemy_damage', label: 'Enemy damage', group: 'difficulty', kind: 'number', tip: 'How hard enemies hit, from 0.5x to 5x.', min: 50, max: 500, step: 25, times: 100 },
      { id: 'no_heart_drops', label: 'No heart drops', group: 'difficulty', kind: 'toggle', tip: 'Enemies and grass drop no hearts.' },
    ] };
  function rshow(x, v) { return x.kind === 'toggle' ? (v ? 'On' : 'Off') : x.kind === 'choice' ? (x.choices.find(c => c.id === v) || {}).label : x.kind === 'multi' ? (v.length ? v.map(i => (x.choices.find(c => c.id === i) || {}).label).join(', ') : 'None') : String(v); }
  function rando(withSchema) {
    const rows = {};
    for (const x of RSCHEMA.settings) {
      const hide = (x.id === 'bridge_rewards' && RS.v.bridge !== 'dungeons') || (x.id === 'trials' && RS.v.skip_ganon_trials);
      rows[x.id] = { st: hide ? 'hidden' : 'open', v: RS.v[x.id], show: rshow(x, RS.v[x.id]) };
    }
    const r = { tool: { have: RS.have, version: RS.version, size: '6.1 MB', busy: RS.busy && !RS.have, frac: RS.frac, line: RS.busy ? 'Downloading, ' + Math.round(RS.frac * 100) + ' %' : '', upd: RS.upd },
      game: true, busy: RS.have && RS.busy, line: RS.line || '', seed: RS.seed, cos: RS.cos, preset: RS.preset, changed: RS.preset ? 0 : 3, rows, seeds: RS.seeds, note: '' };
    if (withSchema) r.schema = RSCHEMA;
    emit({ t: 'state', rando: r });
  }
  window.DEMO = {
    jumps: [['welcome', 'First run: welcome'], ['reveal', 'First run: game found'], ['build', 'First run: building'], ['fail', 'Build failed'], ['done', 'First run: ready'], ['home', 'Home'], ['update', 'Home with an update ready'], ['saves', 'Saves'], ['mods', 'Mods'], ['rando', 'Randomizer'], ['vr', 'Triforce VR'], ['settings', 'Settings'], ['bgoal', 'Benchmark: goal'], ['bench', 'Benchmark: results'], ['bcheck', 'Benchmark: checked'], ['hs', 'Hyrule Survivors: its sheet'], ['hson', 'Hyrule Survivors: on, an update out'], ['hsoff', 'Hyrule Survivors: installed, off'], ['hsbusy', 'Hyrule Survivors: being built']],
    jump(j, fn) {
      if (j === 'vr' || j === 'vrold') { if (j === 'vrold') { VR.installed = VROLD; VR.latest = VRNEW; VR.update = true; VR.checked = new Date().toISOString(); } emit({ t: 'state', vr: VR }); emit({ t: 'go', s: 'vr' }); return; }
      out = fn; clearInterval(st.timer);
      if (j === 'welcome') { emit({ t: 'state', media: { art: false, music: false, sfx: true } }); emit({ t: 'go', s: 'welcome' }); }
      else if (j === 'reveal') reveal('OcarinaOfTime.nup');
      else if (j === 'build') { emit({ t: 'state', media: { art: true, music: true, sfx: true } }); work('build'); }
      else if (j === 'fail') { emit({ t: 'state', media: { art: true, music: true, sfx: true } }); emit({ t: 'go', s: 'work' }); emit({ t: 'work', kind: 'build', eb: 'Building your game', title: 'The build stopped', lead: 'The drive ran out of space while compiling. Free up about 20 GB on D: and try again: it carries on from where it stopped.', error: { msg: 'disk full' }, path: [] }); }
      else if (j === 'done') { emit(Object.assign(home(), { media: { art: true, music: true, sfx: true }, done: { eb: 'Built in 44 minutes', lead: '24 GB in D:\\Games\\Triforce · shaders ready for your graphics card' } })); emit({ t: 'go', s: 'done' }); }
      else if (j === 'update') { st.update = true; emit(Object.assign(home(), { media: { art: true, music: true, sfx: true } })); emit({ t: 'go', s: 'home' }); }
      else if (j === 'bgoal') { emit(Object.assign(home(), { media: { art: true, music: true, sfx: true } })); emit({ t: 'go', s: 'settings' }); benchGoal(); }
      else if (j === 'bench') { emit(Object.assign(home(), { media: { art: true, music: true, sfx: true } })); benchDone('high', false); }
      else if (j === 'hs' || j === 'hson' || j === 'hsoff' || j === 'hsbusy') {
        if (j === 'hson') Object.assign(HS, { installed: '2.3.3', on: true, update: true, folder: 'mods\\07-Hyrule Survivors' });
        if (j === 'hsoff') Object.assign(HS, { installed: '2.3.4', on: false, update: false, folder: 'mods\\_07-Hyrule Survivors' });
        if (j === 'hsbusy') Object.assign(HS, { busy: true, line: 'Building quests and encounters · 1:12' });
        emit(Object.assign(home(), { media: { art: true, music: true, sfx: true } })); emit({ t: 'go', s: 'home' });
        if (j === 'hs') setTimeout(() => { if (typeof openHsSheet === 'function') openHsSheet(); }, 900);
      }
      else if (j === 'bcheck') { emit(Object.assign(home(), { media: { art: true, music: true, sfx: true } })); benchDone('high', true); }
      else { st.update = false; emit(Object.assign(home(), { media: { art: true, music: true, sfx: true } })); emit({ t: 'go', s: j }); }
    },
    receive(m, fn) {
      out = fn;
      if (m.t === 'ready') { emit({ t: 'hello', chrome: true, os: 'windows', season: season(), vr: true }); emit({ t: 'state', sound: st.sound, media: { art: false, music: false, sfx: true } }); const j = location.hash.slice(1); if (j) window.DEMO.jump(j, fn); else emit({ t: 'go', s: 'welcome' }); return; }
      if (m.t === 'gopt.value' && m.key === 'evil_hd') { st.evil = +m.value ? 1 : 0; return emit(home()); }
      if (m.t === 'pick') return check(m.kind === 'folder' ? 'OcarinaOfTime (folder)' : 'OcarinaOfTime.nup');
      if (m.t === 'drop') return check(m.names[0] || 'file');
      if (m.t === 'win') return emit({ t: 'toast', html: 'Window button: ' + m.a + ' <span style="color:var(--text3)">· in the launcher only</span>' });
      if (m.t !== 'cmd') return;
      const c = m.c;
      if (c === 'build') work('build');
      else if (c === 'update') work('update');
      else if (c === 'stop' || c === 'workback') { clearInterval(st.timer); emit({ t: 'go', s: st.kind === 'update' ? 'home' : 'reveal' }); }
      else if (c === 'retry') work('build');
      else if (c === 'play' || c === 'playold') { emit({ t: 'go', s: 'playing' }); setTimeout(() => emit({ t: 'go', s: 'home' }), 6000); }
      else if (c === 'choose' && m.id === 'lang') emit({ t: 'choice', title: 'Game language', reply: 'lang', options: ['English (US)', 'English (UK)', 'Français (France)', 'Français (Canada)', 'Deutsch', 'Español (España)', 'Español (Latinoamérica)', 'Italiano', 'Nederlands', 'Português', 'Русский', '日本語', '한국어', '简体中文', '繁體中文'].map(n => ({ id: n, name: n, sel: n === st.lang })) });
      else if (c === 'lang') { st.lang = m.id; reveal('OcarinaOfTime.nup'); }
      else if (c === 'choose' && m.id === 'folder') emit({ t: 'toast', html: 'The system folder picker opens here' });
      else if (c === 'mods.list') mods(m.tab, m.q);
      else if (c === 'hs.main') {
        const send = () => emit({ t: 'state', hs: Object.assign({}, HS) });
        if (HS.installed && !HS.update) { HS.on = !HS.on; send(); emit({ t: 'toast', html: `<b>Hyrule Survivors</b> is ${HS.on ? 'on: it is there the next time you play' : 'off: your game is as it was'}.`, sfx: 'success' }); }
        else { Object.assign(HS, { busy: true, line: 'Building quests and encounters · 1:12' }); send();
          setTimeout(() => { Object.assign(HS, { busy: false, line: null, installed: '2.3.4', on: true, update: false, folder: 'mods\\07-Hyrule Survivors' }); send();
            emit({ t: 'toast', html: "<b>Hyrule Survivors</b> 2.3.4 is built from your game files and on: start the game to play it. It is Hyraald's work: thank him on his GameBanana page.", sfx: 'success' }); }, 2500); }
      }
      else if (c === 'hs.switch') { if (HS.installed && !HS.busy) { HS.on = !HS.on; emit({ t: 'state', hs: Object.assign({}, HS) }); emit({ t: 'toast', html: `<b>Hyrule Survivors</b> is ${HS.on ? 'on: it is there the next time you play' : 'off: your game is as it was'}.`, sfx: 'success' }); } }
      else if (c === 'hs.check') { if (!m || !m.quiet) emit({ t: 'toast', html: 'You have the newest <b>Hyrule Survivors</b> (2.3.4).', sfx: 'success' }); }
      else if (c === 'hs.remove') { Object.assign(HS, { installed: null, on: false, update: false, folder: null }); emit({ t: 'state', hs: Object.assign({}, HS) }); emit({ t: 'toast', html: '<b>Hyrule Survivors</b> is removed. Its folder is kept in mods\\.removed, should you want it back.', sfx: 'success' }); }
      else if (c === 'mods.main') { const x = MODS.concat(MINE).find(x => x.id === m.id); if (x) { x.state = x.state === 'on' ? 'off' : x.state === 'off' ? 'on' : x.state === 'kit' ? 'start' : 'on'; mods(m.tab, ''); emit({ t: 'sfx', id: 'success' }); } }
      else if (c === 'saves.list') emit({ t: 'state', saves: { eb: 'Six files in your game folder', found: 'From an emulator on this PC, or a folder. Found: Eden (6 files), Ryujinx (2 files).', items: FILES } });
      else if (c === 'saves.import') emit({ t: 'choice', title: 'Bring saves in', text: 'Pick where your saves are. Whatever they replace is backed up first.', ok: 'Bring them in', reply: 'saves.importfrom', options: [{ id: 'eden', name: 'Eden', sub: '6 files · last played 2 days ago', sel: true }, { id: 'ryu', name: 'Ryujinx', sub: '2 files · last played in March' }, { id: 'dir', name: 'A folder…', sub: 'choose it yourself' }] });
      else if (c === 'saves.importfrom') emit({ t: 'toast', html: '<b>&#9670;</b> 6 files brought in from Eden · the old ones are in backups', sfx: 'success' });
      else if (c === 'saves.export') emit({ t: 'choice', title: 'Copy saves out', text: 'Your files, copied. Nothing here changes.', ok: 'Copy them out', reply: 'saves.exportto', options: [{ id: 'eden', name: 'To Eden', sub: 'its files are backed up first', sel: true }, { id: 'dir', name: 'To a folder…' }] });
      else if (c === 'saves.exportto') emit({ t: 'toast', html: '<b>&#9670;</b> 6 files copied out', sfx: 'success' });
      else if (c === 'texpack') {   // ((Triforce, 11-25) the Remastered textures row: a pretend download, 19 parts
        if (st.pack.have === 'installed') emit({ t: 'ask', title: 'Remastered textures', html: '<p>Evil HD\'s remastered textures are installed in your game folder. The game shows them while <b>Evil HD</b> is on.</p><p>Remove them to free 18.4 GB. You can download them again any time.</p>', reply: 'texpack.go', buttons: [{ id: 'no', label: 'Keep them', main: true }, { id: 'rm', label: 'Remove' }] });
        else emit({ t: 'ask', title: 'Remastered textures', html: '<p>4,505 of the game\'s textures, remastered at twice the detail with their own grain kept. The game shows them while <b>Evil HD</b> is on, from its next start.</p><p><b>18.4 GB to download</b> (about 26 minutes at 100 Mbit/s), unpacked into your game folder as it comes. You can stop any time: it goes on where it stopped.</p><p>They take more video memory: best with a graphics card of 10 GB or more.</p>', reply: 'texpack.go', buttons: [{ id: 'no', label: 'Not now' }, { id: 'go', label: st.pack.have === 'partial' ? 'Continue' : 'Download', main: true }] });
      }
      else if (c === 'texpack.go' && m.id === 'go') {
        st.pack.busy = true; emit(home()); clearInterval(st.packTimer);
        st.packTimer = setInterval(() => {
          st.pack.frac = Math.min(1, st.pack.frac + 0.02); const n = Math.min(19, 1 + Math.floor(st.pack.frac * 19));
          st.pack.line = (st.pack.frac * 19 % 1 > 0.9 ? 'Unpacking part ' : 'Downloading part ') + n + ' of 19';
          if (st.pack.frac >= 1) { clearInterval(st.packTimer); st.pack = { have: 'installed', busy: false, frac: 1, line: '', size: '18.4 GB' }; emit({ t: 'toast', html: '<b>&#9670;</b> Remastered textures installed · turn on <b>Evil HD</b> to see them' }); }
          emit(home());
        }, 300);
      }
      else if (c === 'texpack.go' && m.id === 'rm') { st.pack = { have: 'none', busy: false, frac: 0, line: '', size: '18.4 GB' }; emit({ t: 'toast', html: 'Remastered textures removed' }); emit(home()); }
      else if (c === 'texpackstop') { clearInterval(st.packTimer); st.pack.busy = false; st.pack.have = 'partial'; emit({ t: 'toast', html: 'Download stopped · it goes on where it stopped next time' }); emit(home()); }
      else if (c === 'setting' && m.id === 'uninstall') emit({ t: 'ask', title: 'Uninstall Triforce?', html: '<p>Removes the launcher, its tools and the built game.</p><p>Your saves and mods stay in a backup folder.</p>', reply: 'uninstall', buttons: [{ id: 'no', label: 'Keep it' }, { id: 'yes', label: 'Uninstall', main: true }] });
      else if (c === 'setting') emit({ t: 'toast', html: m.id + ' <span style="color:var(--text3)">· the launcher does this</span>' });
      else if (c === 'rando.open') rando(true);
      // ((Triforce, 12-06) the VR tab: a stand-in install, check and update (launcher-rs backend/vr.rs answers in the launcher)
      else if (c === 'vr.open') emit({ t: 'state', vr: VR });
      else if (c === 'vr.check') { VR.checking = true; emit({ t: 'state', vr: VR }); setTimeout(() => { VR.checking = false; VR.latest = VRNEW; VR.checked = new Date().toISOString(); VR.update = !!VR.installed && VR.installed.sha !== VRNEW.sha; emit({ t: 'state', vr: VR }); }, 700); }
      else if (c === 'vr.install' || c === 'vr.update') {
        VR.busy = true; VR.frac = 0; VR.failure = ''; clearInterval(st.packTimer);
        const steps = [[.04, 'Downloading Triforce VR\'s source (27.9 MB)'], [.05, 'Downloading the OpenXR loader (1.8 MB)'], [.35, 'Translating the game\'s code... 80%'], [.85, 'Compiling... 100%'], [1, 'Preparing shaders... 100%']];
        st.packTimer = setInterval(() => { VR.frac = Math.min(1, VR.frac + .02); VR.step = (steps.find(x => VR.frac <= x[0]) || steps[4])[1];
          if (VR.frac >= 1) { clearInterval(st.packTimer); VR.busy = false; VR.installed = VR.latest = VRNEW; VR.update = false; VR.checked = new Date().toISOString(); emit({ t: 'toast', html: 'Triforce VR is ready. Press Play in VR.', sfx: 'success' }); }
          emit({ t: 'state', vr: VR }); }, 120);
      }
      else if (c === 'vr.stop') { clearInterval(st.packTimer); VR.busy = false; VR.failure = 'Stopped. What was done is kept: Install goes on from there.'; emit({ t: 'state', vr: VR }); }
      else if (c === 'vr.play') { VR.running = true; emit({ t: 'state', vr: VR }); setTimeout(() => { VR.running = false; emit({ t: 'state', vr: VR }); }, 4000); }
      else if (c === 'rando.install' || c === 'rando.install.go') { RS.busy = true; clearInterval(st.packTimer); st.packTimer = setInterval(() => { RS.frac = Math.min(1, RS.frac + .1); if (RS.frac >= 1) { clearInterval(st.packTimer); RS.have = true; RS.busy = false; emit({ t: 'toast', html: '<b>&#9670;</b> The randomizer is ready · OOTRR ' + RS.version, sfx: 'success' }); } rando(RS.have); }, 150); }
      else if (c === 'rando.update.check') { RS.upd.checking = true; RS.upd.result = ''; rando(); setTimeout(() => { Object.assign(RS.upd, { checking: false, latest: RS.version === '0.9.1' ? null : '0.9.1', checked: 'today, 14:05', result: RS.version === '0.9.1' ? 'OOTRR 0.9.1 is the newest.' : 'OOTRR 0.9.1 is out.' }); rando(); }, 700); }
      else if (c === 'rando.update') {
        Object.assign(RS.upd, { busy: true, frac: 0, result: '', bad: false, line: 'Reading its checksums' }); clearInterval(st.packTimer); rando();
        st.packTimer = setInterval(() => {
          RS.upd.frac = Math.min(1, RS.upd.frac + .08); RS.upd.line = RS.upd.frac < 1 ? 'Downloading OOTRR 0.9.1, ' + Math.round(RS.upd.frac * 100) + ' %' : 'Trying OOTRR 0.9.1';
          if (RS.upd.frac >= 1 && !RS.upd.done) { RS.upd.done = true; setTimeout(() => { clearInterval(st.packTimer); RS.version = '0.9.1'; Object.assign(RS.upd, { busy: false, done: false, latest: null, isBuiltin: false, result: 'Updated from 0.9.0. Seeds you made before keep the OOTRR they were made with.' }); emit({ t: 'toast', html: '<b>&#9670;</b> OOTRR 0.9.1 is in use', sfx: 'success' }); rando(true); }, 900); }
          rando();
        }, 200);
      }
      else if (c === 'rando.update.stop') { clearInterval(st.packTimer); Object.assign(RS.upd, { busy: false, frac: 0, line: '', result: 'Stopped. The download goes on from where it stopped next time.' }); rando(); }
      else if (c === 'rando.builtin') emit({ t: 'ask', title: 'Use the built-in OOTRR?', html: '<p>The launcher goes back to <b>OOTRR 0.9.0</b>, the version this Triforce release comes with, and forgets <b>OOTRR 0.9.1</b>. Your seeds stay as they are. The Update button can take the newer one again.</p>', reply: 'rando.builtin.go', buttons: [{ id: 'no', label: 'Keep 0.9.1' }, { id: 'go', label: 'Use 0.9.0', main: true }] });
      else if (c === 'rando.builtin.go') { if (m.id === 'go') { RS.version = '0.9.0'; Object.assign(RS.upd, { isBuiltin: true, latest: '0.9.1', result: 'Back to the built-in OOTRR 0.9.0 (from 0.9.1).' }); rando(true); } }
      else if (c === 'rando.set') { RS.v[m.id] = m.value; RS.preset = null; rando(); }
      else if (c === 'rando.pick') { RS.v[m.ctx] = m.id; RS.preset = null; rando(); }
      else if (c === 'rando.preset.pick') { RS.preset = m.id; rando(); }
      else if (c === 'rando.cos.pick') { RS.cos[m.ctx] = m.id; rando(); }
      else if (c === 'rando.cos') { RS.cos.title = m.value === 'on'; rando(); }
      else if (c === 'rando.seed') { RS.seed = m.text; rando(); }
      else if (c === 'rando.reseed') { RS.seed = Math.random().toString(36).slice(2, 10).toUpperCase(); rando(); }
      else if (c === 'rando.decode') { RS.preset = null; emit({ t: 'toast', html: 'Settings taken from the string', sfx: 'success' }); rando(); }
      else if (c === 'rando.make') {
        RS.busy = true; const lines = ['Placing the items', 'Writing the seed’s game files', 'Title logo: written', 'changed 156 of 236 placed chests']; let i = 0; clearInterval(st.packTimer);
        st.packTimer = setInterval(() => {
          RS.line = lines[i++];
          if (i > lines.length) {
            clearInterval(st.packTimer); RS.busy = false; RS.line = ''; RS.seeds.forEach(x => { x.on = false; x.sub = x.sub.replace(/^On/, 'Off'); });
            RS.seeds.unshift({ id: 'Randomizer ' + RS.seed, seed: RS.seed, on: true, sub: 'On · made just now · OOTRR ' + RS.version, settings: 'OOTRR1-AMAQ', spoiler: true, cos: '' });
            emit({ t: 'toast', html: '<b>&#9670;</b> Seed <b>' + RS.seed + '</b> is on · start a <b>new game</b> in an empty file', sfx: 'success' });
            RS.seed = Math.random().toString(36).slice(2, 10).toUpperCase(); emit({ t: 'state', randoMade: 1 });
          }
          rando();
        }, 700);
        rando();
      }
      else if (c === 'rando.stop') { clearInterval(st.packTimer); RS.busy = false; RS.line = ''; emit({ t: 'toast', html: 'Stopped · no seed was made' }); rando(); }
      else if (c === 'rando.use') { RS.seeds.forEach(x => { x.on = x.id === m.id; x.sub = x.sub.replace(/^(On|Off)/, x.on ? 'On' : 'Off'); }); rando(); }
      else if (c === 'rando.off') { RS.seeds.forEach(x => { x.on = false; x.sub = x.sub.replace(/^On/, 'Off'); }); rando(); }
      else if (c === 'rando.remove') { RS.seeds = RS.seeds.filter(x => x.id !== m.id); rando(); }
      else if (c === 'rando.spoiler') emit({ t: 'ask', title: 'Open the spoiler log?', html: '<p>It lists where every item of this seed is, and one way through the game. Open it only if you want to know.</p>', reply: 'rando.spoiler.go', buttons: [{ id: 'no', label: 'Keep it closed' }, { id: 'go', label: 'Open it', main: true }], ctx: m.id });
      else if (c.startsWith('rando.')) emit({ t: 'toast', html: c + ' <span style="color:var(--text3)">· the launcher does this</span>' });
      else if (c === 'bench') benchGoal();
      else if (c === 'bench.go') bench(m.goal || 'high', false);
      else if (c === 'bench.results') benchDone(st.bgoal || 'high', false);
      else if (c === 'bench.follow') emit({ t: 'toast', html: 'Runs the tour again with it · <span style="color:var(--text3)">the launcher does this</span>' });
      else if (c === 'bench.undo') { emit({ t: 'go', s: 'settings' }); emit({ t: 'toast', html: 'Your settings are back as they were', sfx: 'success' }); }
      else if (c === 'benchstop') { clearInterval(st.timer); emit({ t: 'bench', phase: 'stopped' }); }
      else if (c === 'benchapply') {
        if (m.check) bench(st.bgoal || 'high', true);
        else { emit({ t: 'go', s: 'settings' }); emit({ t: 'toast', html: '<b>&#9670;</b> Applied · the game uses them the next time you play', sfx: 'success' }); }
      }
      else if (c === 'report' || c === 'details') { }
      else if (c === 'open') emit({ t: 'toast', html: 'Opens ' + esc(m.arg || '') });
    },
  };
})();
