/* ((Triforce, 12-06) The VR tab: the VR version of Triforce that ParchmentWolf and its contributors publish
   (github.com/ParchmentWolf/triforce, branch vr-support), built from the player's game files beside the main game and played
   from here (launcher-rs backend/vr.rs; the C# launcher has no VR tab: hello's vr). S.vr: installed / latest {sha, short, date,
   message}, checked, checking, checkError, update, busy, step, frac, failure, running, folder, mainReady, repo, branch. */

function vrWhen(iso) {
  if (!iso) return '';
  const d = new Date(iso);
  return isNaN(d) ? '' : d.toLocaleDateString(undefined, { year: 'numeric', month: 'short', day: 'numeric' }) + ' ' +
    d.toLocaleTimeString(undefined, { hour: '2-digit', minute: '2-digit' });
}

function drawVrInfo(v) {
  const box = $('#vrInfo'); if (!box || box.dataset.drawn) return;
  box.dataset.drawn = '1';
  box.innerHTML =
    `<h3>Step into Hyrule</h3>` +
    `<p><b>Triforce VR</b> puts the game all around you: first person with Link's own arms, motion controls and hand ` +
    `gestures for the sword, the shield and every item, menus right in the headset, Flatscreen 3D, and controls made for VR.</p>` +
    `<h4>What you need</h4>` +
    `<ul><li>A PC VR headset and <b>SteamVR</b>. Triforce VR supports SteamVR only.</li>` +
    `<li>SteamVR set as your PC's OpenXR runtime (in SteamVR's settings), and started <b>before</b> you press Play in VR.</li>` +
    `<li>Your main game installed: Triforce VR is built from its game files.</li></ul>` +
    `<h4>Good to know</h4>` +
    `<ul><li>It installs beside your main game, with its own saves, options and mods. Your main game is not changed.</li>` +
    `<li>Installing builds it from your game files, about as long as your first build took. Updates build it again.</li>` +
    `<li>Check for updates gets the newest Triforce VR.</li></ul>` +
    `<p class="vrsmall"><span class="lnk" data-f data-act="vr.folder" id="vrFolder">Open the Triforce VR folder</span> &#183; ` +
    `<span class="lnk" data-f data-act="vr.page" id="vrPage">Source code</span></p>` +
    `<p class="vrcredit">Triforce VR is made by our Triforce dev <b>ParchmentWolf</b> and her team.</p>`;
}

function drawVrCard(v) {
  const card = $('#vrCard');
  const pct = Math.round((v.frac || 0) * 100);
  const fail = v.failure ? `<p class="rproblem">${esc(v.failure)}</p>` : '';
  if (v.busy) {
    card.innerHTML = `<h3>${v.installed ? 'Updating' : 'Installing'} Triforce VR</h3>` +
      `<div class="rbar${pct ? '' : ' busy'}"><i style="width:${pct || 30}%"></i></div><p class="rline">${esc(v.step || 'Working')}</p>` +
      `<div class="qbtn" style="width:100%" data-f id="vrStop" data-act="vr.stop">Stop</div>` +
      `<p class="rsmall">What is done is kept: it carries on from there next time.</p>`;
    return;
  }
  if (!v.installed) {
    card.innerHTML = `<h3>Get Triforce VR</h3>` +
      `<p>Triforce builds it from your game files into ${esc(v.folder || '')}, beside your main game.</p>` + fail +
      `<div class="play sm${v.mainReady ? '' : ' off'}" style="width:100%;font-size:23px;height:52px" data-f id="vrInstall" data-act="vr.install" data-big>Install</div>` +
      (v.mainReady ? '' : `<p class="rsmall">Install the main game first: Triforce VR is built from its game files.</p>`);
    return;
  }
  const i = v.installed;
  card.innerHTML = `<h3>Triforce VR <span class="rseedt">${esc(i.short)}</span></h3>` +
    `<p class="vrmsg">${esc(i.message || '')}</p><p class="rsmall" style="margin-top:4px">${esc(vrWhen(i.date))}</p>` + fail +
    `<div class="play sm${v.running ? ' off' : ''}" style="width:100%;font-size:23px;height:52px;margin-top:14px" data-f id="vrPlay" data-act="vr.play" data-big>${v.running ? 'Running' : 'Play in VR'}</div>` +
    `<p class="rsmall">Start SteamVR first. VR turns on with the game's 3D Style set to VR.</p>`;
}

/* the version and its updates: Check for updates (always there), Update to <new> when GitHub has a newer commit */
function drawVrUpd(v) {
  const box = $('#vrUpd'); box.classList.add('on');
  const l = v.latest, i = v.installed;
  const btn = v.busy ? '' : (i && v.update && l)
    ? `<span class="rub" data-f id="vrUpdBtn" data-act="vr.update">Update to ${esc(l.short)}</span>`
    : `<span class="rub${v.checking ? ' off' : ''}" data-f id="vrCheckBtn" data-act="vr.check">${v.checking ? 'Checking…' : 'Check for updates'}</span>`;
  const say = v.checkError ? `<span class="rbad">${esc(v.checkError)}</span>`
    : (i && v.update && l) ? `A newer Triforce VR is out: ${esc(l.message || l.short)}`
    : (!i && l) ? `Newest on GitHub: ${esc(l.short)} · ${esc(l.message || '')}`
    : v.checked ? 'Up to date · checked ' + esc(vrWhen(v.checked)) : 'Not checked yet.';
  const also = (i && v.update && l && !v.busy)
    ? `<p class="ruline"><span class="lnk${v.checking ? ' off' : ''}" data-f id="vrCheckAgain" data-act="vr.check">${v.checking ? 'Checking…' : 'Check again'}</span></p>` : '';
  box.innerHTML = `<div class="rutop"><b>${i ? 'Version ' + esc(i.short) : 'Not installed'}</b>${btn}</div><p class="ruline">${say}</p>` + also;
}

function drawVr() {
  const v = S.vr; if (!v || !$('#vrCard')) return;
  drawVrInfo(v); drawVrCard(v); drawVrUpd(v);
}
