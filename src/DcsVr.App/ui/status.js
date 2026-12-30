'use strict';
/* Diagnostics, the CPU Boost plan, and what each control shows or refuses (updateControls, updateWorkflow). */
// ---- Diagnostics ---------------------------------------------------------------------------------------------------
let dlssFocusSequence = 0;
const FOCUS_STATE = {applied:['Applied','loaded'], 'not-applied':['Not applied','failed'], 'no-dlss':['No DLSS frames','failed'], 'no-session':['No session',''], failed:['Failed','failed']};
/** Cheeky's log of the last DCS session: whether DLSS 5 reached the focus area, and if not why. */
async function refreshDlssFocus() {
  const mine = ++dlssFocusSequence, box = $('dlssFocus'); if (!box) return;
  try {
    const {report:r} = await request('dlssFocus'); if (mine !== dlssFocusSequence) return;
    const [label, tone] = FOCUS_STATE[r.state] || [r.state,''];
    const rows = [['DLSS 5 runtime',r.version],['Focus views identified',r.accepted ? String(r.accepted) : null],['Rejections',r.rejected ? String(r.rejected) : null],
      ['DCS ran DLSS at',r.dlssSize?.replace('x','×')],['Focus views',r.focusSize?.replace('x','×')]].filter(([,v]) => v);
    const missed = state?.launchNotice?.keys.includes('dlss') ? state.launchNotice : null;
    box.innerHTML = (missed ? `<div class="launch-missed">${launchNoticeHtml(missed)}</div>` : '') + `<div class="engine-state ${tone}"><b>${escape(label)}</b><span>${escape(r.summary)}</span></div>`
      + (r.explanation ? `<p class="pimax-note${r.state === 'applied' ? '' : ' warn'}">${escape(r.explanation)}</p>` : '')
      + (rows.length ? `<dl class="pimax-values">${rows.map(([k,v]) => `<dt>${escape(k)}</dt><dd>${escape(v)}</dd>`).join('')}</dl>` : '')
      + (r.evidence.length ? `<details class="advanced"><summary>Log lines<small>From the DLSS 5 log</small></summary><pre class="log-lines">${escape(r.evidence.join('\n'))}</pre></details>` : '');
  } catch (error) { if (mine === dlssFocusSequence) box.innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
}
let ranTimer, ranSequence = 0, ranCopy = '';
/** The applied profile against the logs of the last DCS start, with a Copy button for reports. */
async function refreshRan() {
  const mine = ++ranSequence, box = $('ranTable'); if (!box) return; if (!box.firstChild) box.innerHTML = '<p class="fine">Reading the logs…</p>';
  try {
    const r = await request('configuredVsRan'); if (mine !== ranSequence) return;
    ranCopy = r.text || '';
    box.innerHTML = !r.rows?.length ? '<p class="fine">No launch recorded yet.</p>' : `<table class="boost-table ran-table"><thead><tr><th>Feature</th><th>Set</th><th>Last DCS start</th></tr></thead><tbody>${(r.rows || []).map(row =>
      `<tr><td><b>${escape(row.part)}</b>${row.mismatch ? '<small class="warn">Check</small>' : ''}</td><td>${escape(row.configured)}</td><td>${escape(row.ran)}</td></tr>`).join('')}</tbody></table>`;
  } catch (error) { if (mine === ranSequence) box.innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
}
/** DCS started or closed: the table is of an earlier flight now. Read again while Last flight is open (its other way in
 *  reads it anyway), and never copied as it was. */
function rereadRan(delay) {
  clearTimeout(ranTimer); ranSequence++; ranCopy = '';
  ranTimer = setTimeout(() => { if (page === 'flight') refreshRan(); }, delay);
}
/** Copies the table as text. */
async function copyRan() {
  if (!ranCopy) await refreshRan();
  await copyText(ranCopy, $('copyRan'));
}
/** The clipboard API first, the selection copy where it is refused; the button says it was copied. */
async function copyText(text, button) {
  try { await navigator.clipboard.writeText(text); }
  catch {
    const area = document.createElement('textarea'); area.value = text; area.setAttribute('readonly',''); area.className = 'copy-area';
    document.body.appendChild(area); area.select(); try { document.execCommand('copy'); } finally { area.remove(); }
  }
  if (button) { button.textContent = 'Copied'; setTimeout(() => { button.textContent = 'Copy'; }, 1500); }
}
// ---- CPU Boost plan ---------------------------------------------------------------------------------------------
let boostTimer, boostSequence = 0;
function refreshBoostPlan(delay = 300) {
  clearTimeout(boostTimer);
  boostTimer = setTimeout(async () => {
    const mine = ++boostSequence;
    try { const result = await request('boostPlan',draft()); if (mine === boostSequence) renderBoostPlan(result); }
    catch (error) { if (mine === boostSequence) $('boostPlan').innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
  }, delay);
}
const cores = list => { if (!list?.length) return 'None'; const out = []; let start = list[0], prev = list[0]; for (const n of [...list.slice(1), null]) { if (n === prev + 1) { prev = n; continue; } out.push(start === prev ? String(start) : start+'–'+prev); start = prev = n; } return 'CPU '+out.join(', '); };
const megabytes = bytes => bytes == null ? '—' : (bytes >= 1073741824 ? (bytes/1073741824).toFixed(1)+' GB' : Math.round(bytes/1048576)+' MB');
function renderBoostPlan({plan:b, dcsLog, dcsRunning, readAt}) {
  // Each section: a title, one summary line, and what it reads on this PC folded under "Details for this PC".
  const section = (title,summary,details,id = '') => `<h3 class="boost-section"${id ? ` id="${id}"` : ''}>${title}</h3><p class="boost-summary">${summary}</p>` + (details ? `<details class="boost-details"><summary>Details for this PC</summary>${details}</details>` : '');
  const plural = (n,one,many) => n+' '+(n === 1 ? one : many);
  // While DCS runs the running programs and their video memory are not read again (that would cost DCS time): the
  // plan shows what was read before DCS started, or says they show again once it closes.
  const unread = dcsRunning && !readAt;
  const held = !dcsRunning ? '' : `<p class="fine" id="boostPlanHeld">${readAt ? `DCS is running, so these figures are from before it started (${escape(new Date(readAt).toLocaleTimeString('en-GB',{hour:'2-digit',minute:'2-digit'}))}).` : 'DCS is running. Running programs and video memory show again once it closes.'}</p>`;
  // Free VRAM before flight: each listed program, running processes and their video memory now (approximate).
  const apps = b.freeVram || [], running = apps.filter(a => a.processes);
  const vram = section('Free video memory',!apps.length ? 'No programs listed.' : unread ? (profile.freeVram ? 'On.' : 'Off.') + ' Shown again once DCS closes.' : (profile.freeVram ? 'Closes ' : 'Off. Now it would close ') + (running.length ? `${plural(running.length,'running program','running programs')}, about ${megabytes(b.freeVramBytes)} of video memory.` : 'nothing: none of the listed programs is running.'), apps.length
    ? `<table class="boost-table vram-table"><thead><tr><th>Program</th><th>Running</th><th>VRAM (approx.)</th></tr></thead><tbody>${apps.map(a => `<tr><td><b>${escape(a.name)}</b>${a.skipped ? '<small>Protected processes skipped</small>' : a.needsAdministrator ? '<small>Needs admin rights to close</small>' : ''}</td><td>${a.processes ? a.processes+(a.processes === 1 ? ' process' : ' processes') : 'No'}</td><td>${a.processes ? megabytes(a.dedicatedBytes) : '—'}</td></tr>`).join('')}</tbody><tfoot><tr><td><b>Total to free</b></td><td></td><td id="vramTotal"><b>${megabytes(b.freeVramBytes)}</b></td></tr></tfoot></table>`
      + '<p class="fine">Approximate: memory shared between programs can be counted twice.</p>'
    : '<p class="fine">No programs listed.</p>','vramPlanTitle');
  const m = b.monitor, mode = x => `${x.width}×${x.height} at ${x.refresh} Hz`, vrOnly = 'Not with Optimizations only.';
  const monitor = section('Monitor mode',profile.desktop ? vrOnly : !profile.lowerMonitor ? 'Off. The monitor keeps its mode.' : m ? `${escape(mode(m.current))} → ${escape(mode(m.flight))} while DCS runs.` : 'No display could be read.', m
    ? `<dl class="boost-cores" id="monitorPlan"><dt>Display</dt><dd>${escape(m.name)}</dd><dt>Mode</dt><dd>${escape(mode(m.current))} → ${escape(mode(m.flight))}</dd></dl><p class="fine">${escape(m.note)}</p>` : '');
  const small = section('Smaller mirror window',profile.desktop ? vrOnly : profile.smallDcsWindow ? 'The DCS window on the monitor becomes 1280×720, windowed.' : 'Off. The DCS window keeps your size.',
    `<p class="fine">Set in DCS's settings: ${escape(b.smallWindow || '')}. Back to stock DCS puts your values back.</p>`);
  const services = b.tobiiServices || [];
  const tobiiCan = !profile.desktop && !noPimax(profile);
  const tobii = section('Desktop Tobii',!tobiiCan ? (profile.desktop ? vrOnly : vdRoute(profile) && !profile.metaLink ? 'Not with Virtual Desktop.' : 'Not with this headset.') : !services.length ? 'No desktop Tobii on this PC.' : profile.pauseTobiiDesktop ? `${plural(services.length,'Tobii service','Tobii services')} paused while DCS runs.` : 'Off. A desktop Tobii tracker keeps running.', services.length && tobiiCan
    ? `<p class="fine">Paused while DCS runs, started again when it exits: ${services.map(s => '<b>'+escape(s)+'</b>').join(', ')}. The eye tracking services of the headset are not touched.</p>` : '');
  // CPU Boost: priority and cores for DCS, and how many headset services and apps move away, then the full plan.
  const rows = [['DCS main and render threads',b.renderCores],['VR runtime and headset services',b.vrRuntimeCores],['Background apps',b.backgroundCores]];
  const processes = b.processes.length ? `<table class="boost-table"><thead><tr><th>Process</th><th>Change</th><th>Running</th><th>Admin</th></tr></thead><tbody>${b.processes.map(p => `<tr><td><b>${escape(p.name)}</b><small>${escape(p.category)}</small></td><td>${escape(p.action)}</td><td>${p.running ? 'Yes' : 'No'}</td><td>${p.needsAdministrator ? (profile.boostElevated ? 'Yes · asked at launch' : 'Needed · left as is') : '—'}</td></tr>`).join('')}</tbody></table>` : '<p class="fine">No processes would change.</p>';
  const count = category => b.processes.filter(p => p.category === category).length, vr = count('VR runtime'), background = count('Background') + count('Other programs');
  const priority = {Normal:'Normal',AboveNormal:'Above normal',High:'High'}[b.dcsPriority] || b.dcsPriority;
  const moved = [vr ? plural(vr,'headset service','headset services') : '', background ? plural(background,'app','apps') : ''].filter(Boolean);
  const cpu = profile.cpuBoost
    ? section('CPU Boost',`DCS gets ${escape(priority)} priority and ${escape(cores(b.renderCores))}` + (moved.length ? `; ${moved.join(' and ')} move to other cores.` : '.'),
      `<dl class="boost-cores"><dt>Core ranking</dt><dd>${escape(b.sourceDescription)}</dd>${rows.map(([k,v]) => `<dt>${k}</dt><dd>${escape(cores(v))}</dd>`).join('')}<dt>DCS log</dt><dd>${escape(dcsLog)}</dd></dl>` + processes + (b.notes.length ? `<ul class="boost-notes">${b.notes.map(n => `<li>${escape(n)}</li>`).join('')}</ul>` : ''))
    : section('CPU Boost','Off. Turn on CPU Boost to see what it would change.','');
  // The helpers first, then CPU Boost.
  $('boostPlan').innerHTML = held + vram + monitor + small + tobii + cpu;
  fillDisplayModes(m);
}
/** Why a setting cannot be used with this profile (field()'s why) as [text, path to open], or null. When what it waits for
 *  is greyed out itself, that one's reason: never "Turn on X first" for an X that cannot be turned on. */
function whyOf(f, p, from = []) {
  const said = typeof f.why === 'function' ? f.why(p) : f.why, why = !said ? null : Array.isArray(said) ? said : [said];
  if (why?.[1] === 'gaze' && noEyes(p)) return [NO_EYES];
  const next = why?.[1] && !from.includes(f) && fields.find(x => x.path === why[1]);
  return next && next.condition && !next.condition(p) ? whyOf(next, p, [...from, f]) ?? why : why;
}
/** The reason a greyed-out field gives, or null. */
function reasonOf(f) {
  if (!f.element.classList.contains('inactive') || !f.why) return null;
  return whyOf(f, profile);
}
function setReason(element, r) {
  // What it waits for is on the same tab: a switch gets a button that turns it on, a choice in sight needs no link.
  const f = r?.[1] && fields.find(x => x.path === r[1]), here = f && element.closest('.tab-panel') && element.closest('.tab-panel') === f.element.closest('.tab-panel') && !f.element.hidden;
  const act = !f ? '' : here && f.type === 'toggle' && !f.input.checked ? (f.condition && !f.condition(profile) ? '' : 'on') : here && (!f.element.closest('details') || f.element.closest('details').contains(element)) ? '' : 'go';
  const key = r ? r.join('|')+'|'+act : ''; if (element.dataset.reason === key) return; element.dataset.reason = key; element.hidden = !r;
  element.innerHTML = r ? escape(r[0]) + (act === 'on' ? ` <button type="button" class="link-button" data-turn-on="${escape(r[1])}" aria-label="Turn on ${escape(f.title)}">Turn on</button>` : act ? ` <button type="button" class="link-button" data-reveal="${escape(r[1])}">Go there</button>` : '') : '';
}
/** Says why settings are greyed out: once under the group's line when all its settings wait for the same thing, else under
 *  each greyed-out setting, once for a run of settings that wait for the same thing. */
function showReasons() {
  Object.keys(UI.groups).forEach(id => {
    const list = fields.filter(f => f.group === id), shown = list.filter(f => !hiddenOnPage(f)), reasons = shown.map(reasonOf);
    const whole = shown.length && reasons.every(r => r && r[0] === reasons[0][0]) ? reasons[0] : null, on = groupOn(id, profile);
    setReason($('group-'+id).querySelector('.group-why'), whole ?? (id === 'audio' ? audioNeed(profile) : on || id === 'fsr' || id === 'dlss' ? groupNeed(id, profile) : null));
    let previous = null, parent = null;
    list.forEach(f => {
      const r = f.element.hidden || (whole && !movedRows.has(f.element)) ? null : reasonOf(f), repeat = r && previous && previous[0] === r[0] && parent === f.element.parentElement;
      setReason(f.whyElement, repeat ? null : r); if (!f.element.hidden) { previous = r; parent = f.element.parentElement; }
    });
  });
}
/** Each Advanced line names what is in it; without a setting to show it is gone, as a subheading is. */
function renderAdvanced() {
  const heads = new Map(); fields.forEach(f => { if (f.head) heads.set(f.head, heads.get(f.head) || !f.element.hidden); }); heads.forEach((shown, h) => h.hidden = !shown);
  Object.values(UI.groups).forEach(g => {
    const box = $('more-'+g.id); if (!box) return; const inside = fields.filter(f => f.group === g.id && f.level !== 'main' && !f.element.hidden && (f.level !== 'dev' || !$('dev-'+g.id).hidden));
    box.hidden = !inside.length; const text = `${inside.length} more: ${inside.map(f => f.title).join(', ')}`, line = $('moreSummary-'+g.id); if (line.textContent !== text) { line.textContent = text; line.title = text; }
  });
}
/** A choice left out of a setting (its value stays when it is the chosen one). */
function hideChoice(path, value, hide) { const o = [...fieldOf(path).input.options].find(x => x.value === value); if (o) o.hidden = hide; }
function updateControls() {
  if (!profile) return;
  document.querySelectorAll('input[type=range]').forEach(paintRange);
  fields.forEach(f => { const inactive = Boolean(f.condition && !f.condition(profile)); f.element.classList.toggle('inactive',inactive); f.input.disabled = busy || inactive; if (f.range) f.range.disabled = busy || inactive; f.element.hidden = Boolean(f.hide ? f.hide(profile) : f.level === 'dev' && devHidden(profile)); });
  // Settings for working on DCS Control (VrProfile.DeveloperOptions, set by hand in the profile): hidden without it, and
  // the profile then loads them at their safe values. The prefetch fix's Observe choice is one of them.
  document.querySelectorAll('[data-dev]').forEach(e => { e.hidden = [...e.querySelectorAll('.setting')].every(x => x.hidden); });
  hideChoice('boostPrefetch','Observe',!profile.developerOptions);
  // Optical flow quality Slow: the same as Medium on real frames, for more GPU (options review 2026-12-02). Shown with Developer
  // options, or while chosen so the choice stays visible; a profile keeps it either way.
  hideChoice('flowPreset','Slow',!profile.developerOptions && profile.flowPreset !== 'Slow');
  if ($('colorTuneTip')) $('colorTuneTip').hidden = !profile || profile.desktop || profile.colorMode !== 'Off';
  // 3D audio: the HRTF choices, the chosen set's report, what it still needs; Small, Medium and Large follow the switch.
  renderHrtfOptions(); renderHrtfReport();
  document.querySelectorAll('#headPresets [data-head]').forEach(b => { b.disabled = busy || !profile.binauralAudio; b.setAttribute('aria-pressed', String(Number(b.dataset.head) === Number(profile.headCircumferenceCm))); });
  // Pimax native exists only on the Pimax route and cannot host the focus adapter DLSS needs.
  const native = $('input-quadViews').querySelector('[value=PimaxNative]'); native.disabled = !nativeAllowed(profile);
  native.textContent = UI.settings.quadViews.choices.find(c => c[0] === 'PimaxNative')[1] + (profile.runtime !== 'Pimax' ? ' · with Pimax Play only' : native.disabled ? ' · not with DLSS 5' : '');
  // Segmented choices follow their select's value, its disabled state and option texts (Pimax native's just above).
  fields.forEach(syncSegment);
  // While the rate is read from the headset, say which one was read, or that it is not known and what happens then.
  { const f = fields.find(x => x.path === 'headsetRefreshHz'), hz = state?.headsetRefresh?.hz;
    // Virtual Desktop: the slider (and the typed value's check, which reads f.values) runs over the Quest 3 rates only.
    [f.values[0], f.values[1]] = vdRoute(profile) ? [questRates(profile)[0], questRates(profile).at(-1)] : [50, 240];
    for (const el of [f.range, f.input]) { el.min = f.values[0]; el.max = f.values[1]; }
    f.range.value = profile.headsetRefreshHz; paintRange(f.range);
    $('help-headsetRefreshHz').textContent = vdRoute(profile) ? `The rate set in ${routeOf(profile).software}: ${profile.questPro ? '72, 80 or 90' : '72, 80, 90 or 120'} Hz.`
      : !profile.refreshFromHeadset ? f.description : hz ? `Read from the headset: ${num(hz)} Hz.` : headsetOf(profile) === 'Pico' ? 'The rate set in PICO Connect.' : profile.runtime !== 'Pimax' ? 'SteamVR has no refresh rate set: this value is used.' : 'Not known now, so Match refresh sets no limit. It is read while the headset is on.'; }
  // Stereo Cheeky clamps these ratios to 0.2 or more: say which value is written when the field holds less.
  fields.filter(f => ['foveaWidth','foveaHeight'].includes(f.path)).forEach(f => {
    const help = $('help-'+f.path), clamped = stereoCheeky(profile) && Number(profile[f.path]) < CHEEKY_MIN;
    help.textContent = f.description + (clamped ? ` Without Quad Views the minimum is ${CHEEKY_MIN}, so ${CHEEKY_MIN} is written.` : '');
    f.element.classList.toggle('clamped', clamped);
  });
  // Bundled Quad Views renders at most 90% of the view per axis: Horizontal or Vertical FOV 90% in Pimax Play's Quick units.
  fields.filter(f => ['pimaxHorizontalFov','pimaxVerticalFov'].includes(f.path)).forEach(f => {
    const value = f.map.get(profile), capped = quad(profile) && !pimaxSource(profile) && PIMAX.quickFromShare(profile[f.path === 'pimaxHorizontalFov' ? 'foveaWidth' : 'foveaHeight']) > 90 + 1e-9;
    $('help-'+f.path).textContent = f.description + (capped ? ` Bundled Quad Views renders a focus area of at most 90% of the view, so ${value}% renders as 90%.` : '');
    f.element.classList.toggle('clamped', capped);
  });
  const e = effectiveFovea(profile), owns = coverageOwned(profile);
  $('focusBox').style.width = e.w*100+'%'; $('focusBox').style.height = e.h*100+'%'; $('focusBox').style.top = 50 - e.offset*50+'%'; $('focusBox').style.left = 50 - e.side*50+'%'; $('focusBox').hidden = profile.quadViews === 'None' && !owns;
  // To scale: the view takes the headset's per-eye aspect when DCS's log has it, and each area's grid is as fine as its pixel density.
  { const r = state?.pimax?.eyeResolution, view = $('coverageView'), cell = d => Math.max(4, Math.min(28, 6 / Math.max(d, .05)))+'px'; const x = v => String(Number(v.toFixed(2)));
    view.style.aspectRatio = r?.width && r?.height ? `${r.width} / ${r.height}` : '1 / 1';
    view.style.setProperty('--cell', cell(e.periphery)); $('focusBox').style.setProperty('--cell', cell(e.focus));
    $('focusBox').classList.toggle('round', Boolean(profile.quadRoundFocus));
    // No room above the area (a tall focus, as on the Quest 3): its label goes inside, below the periphery's.
    { const top = 50 - e.offset*50 - e.h*50; $('focusBox').classList.toggle('tall', top < 20);
      // An area that reaches past the view's top edge is clipped there: its label keeps to the visible part.
      $('focusBox').style.setProperty('--label-top', top < 0 ? `calc(${num(-top/(e.h*100)*100)}% + 22px)` : '22px'); }
    $('coverageFocus').textContent = `Focus ${Math.round(e.w*100)}% × ${Math.round(e.h*100)}% · ${x(e.focus)}×`;
    $('coveragePeriphery').textContent = `Periphery · ${x(e.periphery)}×`;
    // The cross is where you look (or the center of the view); a vertical offset puts the focus area below or above it.
    const shift = e.offset ? num(Math.abs(e.offset)*50)+'% '+(e.offset < 0 ? 'below' : 'above') : '';
    // A horizontal offset (your own with a fixed focus, Pimax Play's Fine mode with both): the left eye is drawn, its focus area moves right when it moves inward.
    const side = e.side ? num(Math.abs(e.side)*50)+'% '+(e.side < 0 ? 'toward the nose' : 'outward')+' (left eye shown)' : '';
    const fixed = [shift ? shift+' the center' : '', side].filter(Boolean).join(', ');
    $('coverageGaze').textContent = quad(profile) || owns ? (profile.gaze === 'EyeTracked' ? ['Follows your eyes', shift, side].filter(Boolean).join(', ') : usesHeadFocus(profile) ? 'Follows your head'+(fixed ? ', '+fixed : '') : fixed ? 'Fixed '+fixed : 'Fixed in the center') : '';
    $('coveragePeriphery').hidden = $('focusBox').hidden; }
  // Pimax Play's units for Quad Views; fractions of the view for stereo Cheeky without Quad Views.
  const pimaxFound = state?.pimax?.found;
  $('coverageDetail').textContent = quad(profile) ? (e.pimax ? `Pimax ${state.pimax.preset ? '' : 'Play '}${state.pimax.short} · focus ${focusShare(e.w,e.h)}` : `Focus width ${whole(PIMAX.quickFromShare(profile.foveaWidth))}% · height ${whole(PIMAX.quickFromShare(profile.foveaHeight))}% · resolution ${whole(PIMAX.centerFromDensity(profile.quadFocusScale))}% · periphery ${whole(PIMAX.peripheralPercent(profile.peripheralScale))}%${e.offset ? ' · vertical position '+whole(PIMAX.offsetFromStored(e.offset)) : ''}${e.side ? ' · horizontal position '+whole(PIMAX.offsetFromStored(e.side)) : ''}`)
    : owns ? `${Math.round(e.w*100)}% width · ${Math.round(e.h*100)}% height · ${Math.round(e.periphery*100)}% periphery` : profile.quadViews === 'PimaxNative' && pimaxFound ? `Pimax native · ${state.pimax.preset ? 'Pimax' : 'Pimax Play'} ${state.pimax.short}` + (state.pimax.converted?.nativeWidth > 0 && !pimaxUnreadable(state.pimax) ? ` · focus ${focusShare(state.pimax.converted.nativeWidth,state.pimax.converted.nativeHeight)}` : '') : 'Your Quad Views sets the focus area.';
  // Pixels DCS renders for the four views, against normal stereo at the same resolution (before DLSS; overlap counts twice).
  const pixels = quad(profile) ? e.periphery**2 + e.w*e.h*e.focus**2 : null;
  $('coverageNote').textContent = pixels !== null ? `DCS renders about ${Math.round(pixels*100)}% of the pixels of normal stereo rendering (before DLSS upscaling).` : owns ? '' : 'Its own tool sets the focus area.';
  { const large = largeFocusNotice(profile), source = !large || !e.pimax ? 'Lower Focus width or Focus height' : state.pimax.mode === 'Fine' ? 'Raise the → Center sliders in Pimax Play' : 'Lower Horizontal and Vertical FOV in Pimax Play'; $('largeFocus').hidden = !large;
    $('largeFocusText').textContent = large ? `The focus area is very large: ${focusShare(large.w,large.h)}.` : '';
    $('largeFocusMore').textContent = large ? `The larger it is, the less performance Quad Views gains. ${source} to make it smaller.` : ''; }
  renderPimax(); renderPicture(); renderFeatures(); renderSavedRuntime();
  // Inside a job that forbids breakaway the DCS launcher cannot start the game (LaunchSafety.CurrentJob).
  const launcher = fields.find(f => f.path === 'keepDcsLauncher'), blocked = Boolean(state?.launcherBlocked);
  $('help-keepDcsLauncher').textContent = launcher.description + (blocked ? ' Not available now: this copy of DCS Control was started by another program inside a Windows job, where the launcher cannot start the game (error 5). Open DCS Control from the Start menu or Explorer to use it.'
    : state?.launcherUnknown ? ' Unknown here: this copy runs inside a Windows job whose limits could not be read. If DCS does not open after the launcher, open DCS Control from the Start menu or Explorer.' : '');
  launcher.element.classList.toggle('clamped', blocked);
  if (blocked && !profile.keepDcsLauncher) { launcher.input.disabled = true; launcher.element.classList.add('inactive'); }
  renderNavigation(); showReasons(); renderAdvanced();
  fields.filter(f => f.type === 'hotkey').forEach(f => { if (!f.input.classList.contains('capturing')) showHotkey(f); });
  renderDashboard();
  const live = state?.activeRoute?.route;
  renderRoutes(live);
  $('headsetPanelAlways').hidden = Boolean(profile.desktop) || profile.frameGen === 'Off';
  $('dlssFocusCard').hidden = Boolean(profile.desktop) || !profile.neuralRendering; $('resetNeural').parentElement.hidden = !profile.neuralRendering;
  { const tab = UI.sections.find(s => s.tabs.includes(page)) ? page : null; if (tab && tabHidden(tab, profile)) navigate('home'); }
  // The Sboys driver is only needed on the Sboys route.
  $('sboysCard').hidden = headsetOf(profile) !== 'SboysSteamVr' || Boolean(profile.desktop);
  renderHeadsetSoftware(); renderAddOns(); renderSuiteNote();
  renderCadence();
  // A folded program list can be opened and read while its setting is greyed out, but not while a command runs.
  fields.forEach(f => { if (f.listSummary) f.listSummary.disabled = busy; });
  document.querySelectorAll('#addOnList input').forEach(i => { i.disabled = busy; });
  $('developerToggle').checked = Boolean(profile.developerOptions); $('developerToggle').disabled = busy;
  renderInfo();
  updateWorkflow();
}
/** The headset button and its menu. When other headset software runs than the settings are for, the button says so. */
function renderRoutes(live) {
  // Virtual Desktop does not say which Quest is connected. Meta's Link service always runs once installed: it is never "the other" headset (C# ActiveRouteState.Contradicts).
  const running = route => live === (route === 'QuestPro' ? 'VirtualDesktop' : route);
  // A Pico flies through SteamVR with PICO Connect as well: neither is the other headset.
  const now = profile.desktop ? 'Desktop' : headsetOf(profile), wrong = !profile.desktop && Boolean(live) && live !== 'MetaLink' && !(['SteamVr','Pico'].includes(live) && ['SteamVr','Pico'].includes(now)) && !running(now), button = $('routeButton');
  $('routeName').textContent = routeName(profile); button.classList.toggle('bad', wrong); button.classList.toggle('quiet', !wrong);
  button.title = wrong ? `Running now: ${ROUTES[live]?.software ?? live}` : ''; button.setAttribute('aria-label', `Headset: ${routeName(profile)}`+(wrong ? `. Running now: ${ROUTES[live]?.software ?? live}` : ''));
  const html = HEADSETS.map(([route,name,line,tag]) => `<button type="button" role="menuitemradio" class="mi" data-route="${route}" aria-checked="${route === now}">${route === now ? icon('check') : '<i></i>'}<span><b>${name}${tag ? ` <span class="tag">${tag}</span>` : ''}</b><small>${line}</small></span>${live && running(route) && (live !== 'VirtualDesktop' || !vdRoute(profile) || route === headsetOf(profile)) ? '<em class="good">Running</em>' : ''}</button>`).join('');
  const list = $('routeList'); if (list.dataset.html !== html) { list.dataset.html = html; list.innerHTML = html; }
  const note = wrong ? state?.activeRoute?.summary || '' : ''; $('routeLive').textContent = note; $('routeLive').hidden = !note;
}
/** Setup: the headset software of this profile (with Pimax Play's version) and what runs on this PC now. */
function renderHeadsetSoftware() {
  const version = state?.inventory?.pimaxVersion, summary = state?.activeRoute?.summary;
  const software = routeOf(profile).software + (profile.runtime === 'Pimax' && version ? ' '+version : '');
  $('headsetActive').innerHTML = `<b>${escape(software)}</b>${summary ? `<span>${escape(summary)}</span>` : ''}`;
  const other = state?.inventory?.otherOpenXrRuntime, otherLine = $('otherRuntime');
  // These routes run on their own runtime by design: the line is for headsets without a route of their own.
  otherLine.hidden = !other || noPimax(profile);
  otherLine.textContent = !otherLine.hidden ? `Your OpenXR runtime is ${other}. Engine Optimizations and CPU Boost work with it; the VR features need Pimax Play, SteamVR, Virtual Desktop, Meta Horizon Link or PICO Connect.` : '';
}
/** VectorXR is registered and on in Windows (a line of OtherLayers.AddOns): Keep VectorXR head rotation can be turned on only then. */
const vectorXrFound = () => (state?.addOns ?? []).some(a => a.name.toUpperCase() === 'XR_APILAYER_DIENERTECH_VECTORXR');
/** Off for DCS (VrProfile.LayersOffForDcs), by layer name in any case. Empty is the default, saved as nothing. */
const layerOffForDcs = (p, name) => (p.layersOffForDcs ?? []).some(n => n.toLowerCase() === name.toLowerCase());
function setLayerOffForDcs(name, off) { profile.layersOffForDcs = [...(profile.layersOffForDcs ?? []).filter(n => n.toLowerCase() !== name.toLowerCase()), ...(off ? [name] : [])]; }
/** VR add-ons: the other programs' OpenXR layers (OtherLayers.AddOns) and the Off for DCS switches. */
function renderAddOns() {
  const list = $('addOnList'); if (!list) return;
  const items = state?.addOns ?? [];
  const html = !items.length ? '<p class="fine">None found. Kneeboards, head rotation and similar programs show up here.</p>'
    : items.map(a => `<div class="addon-row ${escape(a.state)}"><div class="addon-text"><b>${escape(a.title)}</b><span class="fine">${escape(a.note)}</span></div>`
      + (a.canTurnOff ? `<label class="addon-off"><input type="checkbox" class="switch" role="switch" data-off="${escape(a.name)}"${layerOffForDcs(profile, a.name) ? ' checked' : ''}${busy ? ' disabled' : ''} aria-label="${escape(a.title)}: off for DCS"><span>Off for DCS</span></label>` : '') + '</div>').join('');
  if (list.dataset.html !== html) { list.dataset.html = html; list.innerHTML = html; }
}
function renderCadence() {
  // multiplier: the most displayed frames per rendered frame; target: what DCS should render (FramePacing.CapDivider),
  // the full refresh rate with frame generation only when needed.
  const fg = profile.frameGen !== 'Off', adaptive = usesAdaptiveCadence(profile), native = startsNative(profile), multiplier = fg && !native ? (profile.frameGenFactor === 3 ? 3 : 2) : 1, hz = refreshHz(profile), target = hz && hz / capDivider(profile);
  const detected = Number(state?.inventory?.dcsSettings?.['graphics.maxFPS']);
  // With frame generation only when needed, Keep is written as Match refresh (FramePacing.EffectiveLimit).
  const limit = profile.fpsLimit === 'Preserve' && (adaptive || native) ? 'MatchRefresh' : profile.fpsLimit;
  const cap = limit === 'RuntimeHeadroom' ? 300 : limit === 'MatchRefresh' && hz ? Math.max(30, hz / writtenCapDivider(profile)) : limit === 'Custom' ? profile.renderedFpsCap : limit === 'MatchRefresh' ? state?.ownFrameLimit ?? null : Number.isFinite(detected) && detected > 0 ? detected : null;
  const n = value => Number(value.toFixed(3)).toLocaleString('en-US');
  const metrics = [
    ['DCS needs to render',target ? n(target)+' FPS' : 'Unknown',native ? 'The full refresh rate; no generated frames until you switch.' : adaptive ? 'The full refresh rate; generated frames only while DCS falls behind.' : fg ? (profile.frameGenFactor === 0 ? 'Half the refresh rate; a third while DCS falls behind.' : multiplier === 3 ? 'A third of the refresh rate.' : 'Half the refresh rate.') : 'The full refresh rate; frame generation is off.'],
    ['DCS frame limit',cap === null ? 'Not set' : n(cap)+' FPS',limit === 'Preserve' ? (cap === null ? 'DCS has no limit set; left as it is.' : 'DCS\'s own limit, left as it is.') : limit === 'MatchRefresh' && !hz ? (cap === null ? 'You have none set; the' : 'Your own limit: the') + ' headset\'s refresh rate is not known now.' : profile.fpsLimit === 'Preserve' ? (native ? 'Set to the refresh rate for Native.' : 'Set to the refresh rate for Only when needed.') : 'Set in DCS at launch.'],
    !hz ? ['Headset','Unknown','The refresh rate is read while the headset is on. To enter it yourself, turn off Read the refresh rate.']
      : ['Headset',n(hz)+' Hz' + (profile.refreshFromHeadset && state?.headsetRefresh ? ' · '+escape(state.headsetRefresh.source) : ''),fg ? `Up to ${n(cap === null ? hz : Math.min(hz,cap*multiplier))} FPS with generated frames.` : 'Set this refresh rate in ' + routeOf(profile).software + '.'],
    ...(quad(profile) && state?.headsetPicture ? [['Picture per eye',pictureSize(state.headsetPicture),pictureMemory(state.headsetPicture)+', estimated. Change it under Quad Views.']] : [])
  ];
  $('cadenceMetrics').innerHTML = metrics.map(b => `<div class="budget"><span>${b[0]}</span><b>${b[1]}</b><p>${b[2]}</p></div>`).join('');
  const warnings = [];
  // Not a comparison with the headset (its rate is not known): a limit below the rate in the profile is worth a look.
  const likely = profile.headsetRefreshHz / capDivider(profile);
  if (!hz && limit === 'MatchRefresh' && cap !== null && cap + .01 < likely) warnings.push(`DCS keeps your own limit of ${n(cap)} FPS while the headset's refresh rate is not known. At ${n(profile.headsetRefreshHz)} Hz DCS needs to render ${n(likely)} FPS.`);
  if (hz && cap !== null && cap + .01 < target && adaptive) warnings.push(`Only when needed needs a frame limit equal to the refresh rate, ${n(hz)} FPS. At ${n(cap)} FPS frames are always generated. Set Frame limit to Match refresh.`);
  else if (hz && cap !== null && cap + .01 < target) warnings.push(`The frame limit (${n(cap)} FPS) is below what DCS needs to render (${n(target)} FPS). Raise the limit or choose a lower headset refresh rate.`);
  if (state?.inventory?.autoexecPath && (state.inventory.autoexecMaxFps !== null || state.inventory.autoexecPacingUnknown)) warnings.push('DCS\'s autoexec.cfg sets its own frame limit'+(state.inventory.autoexecMaxFps ? ' (max_fps = '+state.inventory.autoexecMaxFps+')' : '')+'. DCS Control leaves it as it is; make sure it does not hold DCS back.');
  $('cadenceWarnings').innerHTML = warnings.map(w => `<div class="issue Warning">${escape(w)}</div>`).join('');
}
// "Applied" means the draft has the applied profile.json's content; id and name only follow the features.
/** Values the backend computes from the other fields (VrProfile's read-only properties): the page never updates them, so
 *  they stay out of the comparison, like ControlService.SameDraft. */
const derivedField = k => /^uses[A-Z]/.test(k) || ['quadSaccadeLeadMs','quadSaccadeHoldMs','quadSaccadeMaxExtend','depthBoostActiveMax','neuralEdgeFeather','boostHelperElevated','quadFocusAdapter'].includes(k);
/** Settings profile.json holds only when set ([JsonIgnore(WhenWritingDefault)] in Models.cs), each with the default a
 *  missing key means: the default written out compares equal to the key left out. */
const SAVED_WHEN_SET = {developerOptions:false,colorGradingOff:false,questPro:false,steamVrHeadset:false,picoConnect:false,metaLink:false,frameGenSkyOcclusion:false,frameGenCover:false,frameGenHudGuard:false,frameGenEdgeChoice:false,frameGenMaskBand:false,frameGenHudFix:false};
const canonical = value => Array.isArray(value) ? value.map(canonical) : value && typeof value === 'object'
  ? Object.fromEntries(Object.keys(value).filter(k => k !== 'id' && k !== 'name' && !derivedField(k) && !(k in SAVED_WHEN_SET && value[k] === SAVED_WHEN_SET[k])).sort().map(k => [k, canonical(value[k])])) : value;
/** The same file, as ControlService.SamePaths compares them: an empty side (detected automatically, or a profile that
 *  leaves options.lua untouched) matches anything. */
const normPath = p => String(p || '').trim().replace(/\//g,'\\').replace(/\\+$/,'').toLowerCase();
const samePath = (a, b) => !normPath(a) || !normPath(b) || normPath(a) === normPath(b);
function matchesApplied() {
  return Boolean(profile && state?.launchReady && state.appliedDraft && JSON.stringify(canonical(profile)) === JSON.stringify(canonical(state.appliedDraft))
    && samePath(dcs, state.appliedDcs) && samePath(options, state.appliedOptions));
}
/** The one status line: what Launch DCS will do now. */
function launchState() {
  if (invalid.size) return 'invalid';
  if (state?.dcsRunning) return 'running';
  // After an update the applied settings are the same but this version's files are not installed yet (GitHub #72).
  return matchesApplied() && !state?.updateNotInstalled ? 'ready' : 'changes';
}
/** True while the status line shows a line updateWorkflow wrote for the mode (DCS running, invalid values). */
let statusByMode = false;
function updateWorkflow() {
  const hasInvalid = invalid.size > 0, mode = launchState(), applied = state?.appliedName || state?.appliedProfile;
  const blocked = busy || !profile || !state || ['invalid','running'].includes(mode);
  $('launch').disabled = $('launch2d').disabled = blocked;
  // Apply without launching has nothing to do while the draft is the applied profile, unless Pimax Play changed.
  $('apply').disabled = blocked || (mode === 'ready' && !state.foveaChanged);
  $('reviewPlan').disabled = $('reviewPlanHere').disabled = busy || hasInvalid || !profile;
  $('openRecovery').hidden = !state?.originals?.count && state?.originals?.state !== 'damaged'; $('openRecovery').disabled = busy || mode === 'running';
  $('saveProfile').disabled = busy || hasInvalid;
  $('launch2dNote').textContent = mode === 'running' ? 'Close DCS first.' : 'On the monitor. The VR settings stay applied.';
  $('applyNote').textContent = mode === 'running' ? 'Close DCS first.' : $('apply').disabled && !busy && !hasInvalid ? 'Nothing to apply.' : 'Writes the settings without starting DCS.';
  $('endDcs').disabled = busy || !stuckDcs(); $('endDcsNote').textContent = !state?.dcsRunning ? 'DCS is not running.' : stuckDcs() ? STUCK_WORDS[stuckDcs()][0]+'.' : 'Only when DCS hangs or has crashed.';
  const error = $('statusDot').classList.contains('error'), toFix = profile && state && (mode === 'ready' || mode === 'changes') && checkItems().some(c => c.group === 'fix');
  // A stuck DCS comes before the rest: nothing can be launched or put back until it is gone, on whichever page this is.
  const stuck = busy ? null : stuckDcs();
  $('statusTitle').textContent = busy ? 'Working' : stuck ? STUCK_WORDS[stuck][0] : hasInvalid ? STATE_WORDS.invalid : error ? 'Needs attention' : toFix ? 'Not ready' : STATE_WORDS[mode];
  $('statusDot').classList.toggle('stuck', Boolean(stuck)); $('statusDot').parentElement.classList.toggle('stuck', Boolean(stuck));
  $('statusEndDcs').hidden = !stuck; $('statusEndDcs').textContent = endDcsLabel();
  // An error stays readable next to End DCS (ending it may be what failed).
  if (stuck && !error) { $('status').textContent = STUCK_WORDS[stuck][1]; statusByMode = true; }
  else if (hasInvalid) { $('status').textContent = 'Correct the marked values before launching or saving.'; statusByMode = true; }
  else if (!busy && !error && mode === 'running') { statusByMode = true; $('status').textContent = liveMode() ? liveStatus || 'Settings marked Live change at once.'
    : (state?.launchReady && !liveOn ? 'Change live is off. ' : '')+'Changes apply at the next launch.'; }
  // The running or invalid line written above goes once DCS closes or the values are fixed: the backend's last status again.
  else if (!busy && !error && statusByMode) { statusByMode = false; $('status').textContent = (state?.status || '') + (state?.foveaChanged ? ' ' + state.foveaChanged : ''); }
  renderLive(); renderChanges(); renderLivePage();
  $('statusDot').classList.toggle('ready', !busy && !error && !toFix && mode === 'ready');
  $('launch').title = mode === 'running' ? 'DCS is already running'
    : mode === 'ready' ? 'Launch DCS with '+profile.name+(state.foveaChanged ? ' (Pimax Play\'s new focus values are written first)' : '')
    : applied ? 'Apply '+(profile?.name || 'this profile')+' over '+applied+', then launch DCS' : 'Back up the original files, apply '+(profile?.name || 'this profile')+', then launch DCS';
}
