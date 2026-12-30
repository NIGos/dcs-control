'use strict';
/* The last flight. */
// ---- Last flight: read from the logs once DCS has exited --------------------------------------------------------------
let flightTimer, flightSequence = 0, flightReread = null;
function loadFlight(delay = 0) {
  clearTimeout(flightTimer);
  flightTimer = setTimeout(async () => {
    const mine = ++flightSequence;
    try { const result = await request('lastFlight'); if (mine !== flightSequence) return;
      flight = result; renderFlight(); renderFeatures(); renderAddOnOffers();
      // The CPU Boost helper puts things back 30 s after DCS closed: read once more then.
      const f = result.flight; if (!result.running && f?.boost?.state === 'active' && flightReread !== f.start) { flightReread = f.start; loadFlight(35000); } } catch { }
  }, delay);
}
/** A field title without its markup (a line break or a tag), for search. */
const plainTitle = title => String(title).replace(/<[^>]+>/g,'').trim();
const fmt = (v,d = 0) => Number(v).toLocaleString('en-US',{maximumFractionDigits:d,minimumFractionDigits:d});
const share = v => Math.round(v*100)+'%';
function duration(seconds) { const t = Math.round(seconds), m = Math.floor(t/60), h = Math.floor(m/60); return h ? `${h} h ${m%60} min` : m ? t%60 && m < 10 ? `${m} min ${t%60} s` : `${Math.round(t/60)} min` : `${t} s`; }
function renderFlight() {
  const body = $('flightBody'), f = flight?.flight;
  const none = text => { $('flightStrip').innerHTML = text ? `<p class="fine">${text}</p>` : ''; $('flightDetails').hidden = $('flightShare').hidden = $('homeFlight').hidden = true; body.innerHTML = ''; };
  renderTrouble(); renderNavigation(); renderFlightChanges();
  if (flight?.running) { $('flightTitle').textContent = 'DCS is running. The summary appears when it closes.'; none(''); return; }
  if (!f) { $('flightTitle').textContent = 'No flight yet'; none('After a flight: its length, frame rate, smoothness and what each feature did.'); return; }
  const start = new Date(f.start), seconds = (new Date(f.end) - start) / 1000;
  $('flightTitle').textContent = start.toLocaleString('en-GB',{weekday:'short',day:'numeric',month:'short',hour:'2-digit',minute:'2-digit'}) + (f.closed ? '' : ' · DCS did not close normally');
  renderFlightStrip(f, seconds); renderShare(f);
  const rows = [];
  if (f.headset) rows.push(['Headset',`${fmt(f.headset.averageFps,1)} FPS`,`${share(f.headset.atRefreshShare)} of the time at ${fmt(f.headset.compositorFps)} Hz · ${fmt(f.headset.missed)} missed, ${fmt(f.headset.discarded)} discarded`]);
  else if (!profile.desktop && noPimax(profile)) rows.push(['Headset','Not available','Only Pimax software logs the frames that reach the headset.']);
  if (f.dcsRate) rows.push(['DCS frame rate',`${fmt(f.dcsRate.fps,0)} FPS`,`typical · under ${fmt(f.dcsRate.slowFps,0)} FPS in the slowest 10% · without generated frames`]);
  if (f.framegen) {
    // Seconds at each level; 1× is full rate with generation paused (adaptive cadence).
    const g = f.framegen, native = g.secondsNative || 0, total = native + (g.seconds1x || 0) + g.seconds2x + g.seconds3x;
    // With frame generation only when needed, the 1× share is the time DCS kept up on its own: no generated frames ("None").
    const parts = [['Native',native],['None',g.seconds1x || 0],['2×',g.seconds2x],['3×',g.seconds3x]].filter(([,v]) => v > 0);
    // Cadence on without any 1× time (DCS never kept up) is still "Only when needed", not Auto.
    const one = g.seconds1x || 0, mode = native && native === total ? 'No generated frames' : g.cadence || one ? 'Only when needed' : g.adaptive ? 'Auto' : 'Fixed';
    // Only when needed that generated most of the flight: why. Frames pass through only while OFXR's estimate of DCS's
    // CPU and GPU time per frame stays under a share of one refresh period, set by Stop generating
    // (FramegenShare.PassThroughShare: Steady 80%, Balanced 110%, Prefer refresh rate 125%; the estimate reads high).
    const flightHz = Math.round(f.headset?.compositorFps || f.cap?.refreshHz || refreshHz(profile) || 0), passShare = g.passThroughShare || 0.8, limitMs = flightHz ? 1000 * passShare / flightHz : 0;
    const passWord = {Steady:'Steady',Balanced:'Balanced',PreferRefresh:'Early'}[g.preference] || 'Steady';
    const why = g.cadence && total && one / total < 0.5 && g.gpuAt1xMs && limitMs
      ? (g.gpuAt1xMs > limitMs ? ` · GPU needed ${fmt(g.gpuAt1xMs,1)} ms per frame; generation stops below ${fmt(limitMs,1)} ms (Stop generating: ${passWord})`
        // GPU time within its limit: DCS's CPU frame time beside its own limit (FlightSummary.FramegenCpuNote), when OFXR logged it.
        : f.framegenCpuNote ? ` · GPU time ${fmt(g.gpuAt1xMs,1)} ms per frame is under the ${fmt(limitMs,1)} ms of ${passWord}; ${f.framegenCpuNote}`
        : ` · GPU time ${fmt(g.gpuAt1xMs,1)} ms per frame is under the ${fmt(limitMs,1)} ms of ${passWord}; CPU time or late frames kept generation on`) : '';
    rows.push(['Frame generation',parts.length > 1 ? parts.map(([k,v]) => `${k} ${share(v/total)}`).join(' · ') : parts.length ? `${parts[0][0]} all flight` : '—',mode+(g.switches ? ` · multiplier changed ${g.switches} ${g.switches === 1 ? 'time' : 'times'}` : '')+(g.liveChanges ? ` · you changed the mode ${g.liveChanges} ${g.liveChanges === 1 ? 'time' : 'times'} in flight` : '')+why]);
  }
  if (f.frameTime) rows.push(['DCS frame time',`${fmt(f.frameTime.p50Ms,1)} ms`,`typical · ${fmt(f.frameTime.p90Ms,1)} ms in the slowest 10% · the slower of CPU and GPU`]);
  if (f.dlss5) rows.push(['DLSS 5',f.dlss5.state === 'ran' ? 'Ran' : f.dlss5.state === 'failed' ? 'Failed' : 'Did not run',f.dlss5.state === 'failed' ? f.dlss5.error : [f.dlss5.version ? 'runtime '+f.dlss5.version : f.dlss5.state === 'ran' ? null : 'off, or no 3D scene reached', f.dlss5.toggles ? `toggled ${f.dlss5.toggles}×, ${f.dlss5.onAtExit ? 'on' : 'off'} at exit` : null].filter(Boolean).join(' · '),f.dlss5.state === 'failed']);
  // The helper also runs for Free video memory, the monitor and the desktop Tobii: without CPU Boost only its problems count.
  if (f.boost && f.boost.cpuBoost !== false) rows.push(['CPU Boost',{restored:'Restored',active:'Ran'}[f.boost.state] ?? f.boost.state,`${f.boost.moved} apps moved, `+(f.boost.state === 'active' ? 'not put back yet' : `${f.boost.restored} restored`)+(f.boost.problems ? ' · '+f.boost.problems : ''),f.boost.errors.length > 0]);
  else if (f.boost?.problems) rows.push(['Before and after the flight',`${f.boost.errors.length} ${f.boost.errors.length === 1 ? 'problem' : 'problems'}`,f.boost.problems,true]);
  if (f.prefetch) rows.push(['Terrain prefetch fix',f.prefetch.averageCallsPerSecond ? `${fmt(f.prefetch.skippedPercent,1)}% skipped` : 'No calls',f.prefetch.averageCallsPerSecond ? `${fmt(f.prefetch.averageCallsPerSecond/1000,0)}k calls/s average · ${fmt(f.prefetch.peakCallsPerSecond/1000,0)}k peak` : 'Loaded; DCS made no repeated prefetch calls']);
  // Engine Optimizations: whether they really ran, from the module's log (LastFlight.ParseEngine): how many were on, any
  // that turned themselves off for safety, time off with the in-flight key, the shader warm-up. Green, amber when one
  // turned itself off, grey when the in-flight key had them off for most of the flight.
  if (f.engine && f.engine.configured) {
    const e = f.engine, span = s => s < 60 ? `${s} s` : `${Math.round(s/60)} min`, key = keyLabel(parseKey(profile?.engineToggleKey) || parseKey(HOTKEYS.engineToggleKey.fallback));
    const mostlyOff = e.offSeconds > 0 && e.offSeconds >= e.seconds / 2, count = `${e.on} of ${e.configured} parts running`;
    const notes = [
      mostlyOff ? `with ${key} for ${span(e.offSeconds)}${e.seconds ? ` of ${span(e.seconds)}` : ''} · otherwise ${count}` : e.offSeconds ? `off ${span(e.offSeconds)} with ${key}` : null,
      e.turnedOff.length ? `${e.turnedOff.length} turned off for safety (${e.turnedOff.join(', ')})` : null,
      e.recordersUnavailable ? 'multi-threaded G-buffer and shadows did not run: no driver support' : e.recordersEmulated ? 'multi-threaded G-buffer and shadows ran without driver support' : null,
      e.notStarted.length ? `not started: ${e.notStarted.join(', ')}` : null,
      e.wrapperNote,
      e.warmupSeconds != null ? `warm-up ${span(e.warmupSeconds)}${e.warmupUnfinished ? ', another still running at exit' : ''}` : e.warmupUnfinished ? 'warm-up not finished' : null].filter(Boolean);
    rows.push(['Engine Optimizations',mostlyOff ? 'Off in flight' : count,notes.join(' · ') || 'All flight',mostlyOff ? 'off' : e.turnedOff.length ? true : 'ok']);
  }
  // 3D headphone audio (LastFlight.ParseAudio): on with its sounds and cost, off with the module's reason (amber), or
  // switched off with its key (grey).
  if (f.audio) {
    const a = f.audio, running = a.state === 'running';
    // Cockpit space: its level and the cockpit it used, and any CPU step that left out its close reflections.
    const sp = a.cockpitSpace, space = sp?.level && sp.level !== 'Off' ? `cockpit space ${sp.level === 'Test' ? 'listening test' : sp.level}${sp.summary ? ' ('+sp.summary.replace(/^In the cockpit: /,'').replace(/\.$/,'')+')' : ''}${sp.earlyOffs ? `, close reflections left out ${sp.earlyOffs}× for CPU` : ''}` : null;
    rows.push(['3D audio',running ? 'On' : a.state === 'switched-off' ? 'Switched off' : 'Off',running ? [a.sounds != null ? `${a.sounds} sounds` : null, a.costMs != null ? `${fmt(a.costMs,2)} ms p99` : null, a.backoffs ? `fewer sounds ${a.backoffs}× to stay in its CPU budget` : null, space].filter(Boolean).join(' · ') || 'All flight'
      : a.state === 'switched-off' ? (a.switchedOffBy === 'settings' ? 'In the settings; DCS\'s own sound since' : 'With its key; DCS\'s own sound since') : `${a.reason || 'see the module log'}; DCS's own sound played`, running ? (a.backoffs ? true : 'ok') : a.state === 'switched-off' ? 'off' : true]);
  }
  // A frame rate held by the headset software (motion smoothing at half the refresh rate, for example): CPU and GPU
  // have headroom, so no setting here can raise it. Not with frame generation (DCS runs at a fraction of the refresh
  // rate on purpose) and not at the full refresh rate (divider 1).
  const capFps = v => fmt(v, Number.isInteger(v) ? 0 : 1);
  // DCS's own frame limit at that rate holds it just as steadily: then that is what to change. Not with a limit in
  // autoexec.cfg, which goes before the setting.
  const pc = state?.inventory, dcsLimit = pc?.autoexecPath && (pc.autoexecMaxFps !== null || pc.autoexecPacingUnknown) ? 0 : Number(pc?.dcsSettings?.['graphics.maxFPS']) || 0, byDcs = f.cap?.fps > 0 && Math.abs(dcsLimit - f.cap.fps) <= f.cap.fps * .02;
  if (f.cap && f.cap.reports && f.cap.cappedReports / f.cap.reports >= 0.5 && !f.framegen && f.cap.divider !== 1)
    rows.push(['Frame rate held',f.cap.fps ? `${capFps(f.cap.fps)} FPS` : 'Capped',`${share(f.cap.cappedReports/f.cap.reports)} of the flight`+(f.cap.refreshHz && f.cap.divider ? ` at ${fmt(f.cap.refreshHz)} Hz / ${f.cap.divider}` : '')+(byDcs ? ` by DCS's frame limit (${capFps(dcsLimit)} FPS). CPU and GPU had room to spare. Raise Frame limit to go higher.` : ' by the headset software (motion smoothing). CPU and GPU had room to spare, so optimizations cannot raise it. Turn off motion smoothing or raise the refresh rate to go higher.'),true]);
  // Eye tracking that did not reach the bundled Quad Views: once the desktop Tobii software has taken the headset's
  // tracker, only a headset restart gives it back.
  if (f.eyeTracking && eyeTrackedVr(profile) && profile.quadViews === 'QuadViewsFoveated')
  {
    const came = f.eyeTracking.supported && !f.eyeTracking.noGaze, fix = {SteamVr:'Turn on eye tracking in the headset\'s software and share it with SteamVR. Without an eye tracker, set Focus movement to Fixed.',
      Pico:'PICO Connect sent no eye tracking. Set Focus movement to Fixed.',
      MetaLink:'Eye tracking over Link needs a Quest Pro and a Meta developer account. Otherwise set Focus movement to Fixed.',
      QuestPro:'Turn on Forward tracking data to PC in Virtual Desktop, then start DCS again.'}[headsetOf(profile)]
      ?? 'Restart the headset in Pimax Play, then start DCS again. Desktop Tobii software can hold its eye tracker.';
    rows.push(['Eye tracking',came ? 'Reached Quad Views' : f.eyeTracking.supported ? 'No gaze arrived' : 'Did not reach Quad Views',came ? f.eyeTracking.gazeCame ? 'The focus area followed your eyes.' : '' : 'The focus area stayed in the center. '+fix,!came]);
  }
  $('flightDetails').hidden = false;
  body.innerHTML = rows.length ? `<dl class="flight-grid">${rows.map(([k,v,d,warn]) => `<div class="flight-item${warn === true ? ' warn' : warn ? ' '+warn : ''}"><dt>${k}</dt><dd><b>${escape(v)}</b><small title="${escape(d)}">${escape(d)}</small></dd></div>`).join('')}</dl>` : '<p class="fine">The logs hold no data for this flight.</p>';
}
/** The last flight in large numbers, and in one line on Home. A value without a log is left out. */
function renderFlightStrip(f, seconds) {
  const cells = [];
  if (f.headset) {
    const g = f.framegen, levels = g ? [['1×',g.seconds1x || 0],['2×',g.seconds2x],['3×',g.seconds3x]].sort((a,b) => b[1] - a[1]) : null;
    cells.push([share(f.headset.atRefreshShare),`of the time at ${fmt(f.headset.compositorFps)} Hz`,f.headset.atRefreshShare >= .95 ? 'good' : f.headset.atRefreshShare < .8 ? 'bad' : '',`Smooth ${share(f.headset.atRefreshShare)} of the time`]);
    cells.push([fmt(f.headset.averageFps,0),'FPS in the headset'+(!g ? '' : levels[0][0] === '1×' ? ', mostly without generated frames' : `, mostly ${levels[0][0]}`),'',`${fmt(f.headset.averageFps,0)} FPS in the headset`]);
  }
  else if (f.dcsRate) cells.push([fmt(f.dcsRate.fps,0),'typical DCS FPS','',`${fmt(f.dcsRate.fps,0)} FPS from DCS`]);
  if (f.frameTime) cells.push([fmt(f.frameTime.p50Ms,1)+' ms','typical DCS frame time','',f.headset || f.dcsRate ? null : `${fmt(f.frameTime.p50Ms,1)} ms DCS frame time`]);
  cells.push([duration(seconds),'length','',duration(seconds)]);
  $('flightStrip').innerHTML = cells.map(([v,text,kind]) => `<div class="${kind}"><b>${escape(v)}</b><span>${escape(text)}</span></div>`).join('');
  const home = $('homeFlight'), order = [cells.at(-1), ...cells.slice(0,-1)].map(c => c[3]).filter(Boolean);
  home.hidden = false; home.innerHTML = `<span>Last flight</span>${order.map(t => `<b>${escape(t)}</b>`).join('')}<button type="button" class="link-button" data-open-page="flight">Open report</button>`;
}
/** How the time was shared between no generated frames, 2× and 3×, as one bar. */
function renderShare(f) {
  const g = f.framegen, parts = g ? [['Off',g.seconds1x || 0,'s1'],['2×',g.seconds2x,'s2'],['3×',g.seconds3x,'s3']].filter(p => p[1] > 0) : [], total = parts.reduce((n,p) => n + p[1], 0);
  $('flightShare').hidden = !total; if (!total) return;
  $('flightShareBar').innerHTML = `<div class="share" role="img" aria-label="${parts.map(p => p[0]+' '+share(p[1]/total)).join(', ')}">${parts.map(p => `<i class="${p[2]}">${p[0]} ${share(p[1]/total)}</i>`).join('')}</div>`;
  $('flightShareBar').querySelectorAll('i').forEach((e,i) => { e.style.flexGrow = parts[i][1]/total*100; });
}
function renderDiagnostics() { renderInventory(); renderEdits(); }
/** What an edit changes: the checks, the files Launch will write and Home. */
function renderEdits() {
  renderChecks();
  $('fileCount').textContent = plan ? plan.files.length+(plan.files.length === 1 ? ' file' : ' files') : '';
  $('plannedFiles').innerHTML = plannedFilesHtml();
  $('report').textContent = state.report;
  renderDashboard();
}
/** DCS.exe and the DLLs in its bin folder are hashed only once this list is open: hundreds of MB to read at every start
 * otherwise. Asked once per scan; the reply brings the files with their hashes. */
let inventoryHashing = false, inventoryHashesAsked = null;
function requestInventoryHashes() {
  const i = state?.inventory, list = $('inventoryFiles')?.closest('details');
  if (!i || !list?.open || inventoryHashing || inventoryHashesAsked === i.capturedAt || !i.files.some(f => f.exists && !f.sha256)) return;
  inventoryHashing = true; inventoryHashesAsked = i.capturedAt;
  request('inventoryHashes').then(r => { if (state?.inventory === i) i.files = r.files; }).catch(() => {}).finally(() => { inventoryHashing = false; if (state?.inventory) renderInventory(); });
}
/** What was detected on this PC (redrawn after a rescan, not on every edit). */
function renderInventory() {
  const i = state.inventory;
  requestInventoryHashes();
  const info = [['DCS executable',i.dcsExecutable || 'Not detected'],['DCS settings file',i.optionsPath || 'Not detected'],['Pimax runtime',i.pimaxRuntime || 'Not detected'],['SteamVR runtime',i.steamVrRuntime || 'Not detected'],['Active OpenXR runtime',i.activeRuntime || 'Not detected'],['Pimax version',i.pimaxVersion || 'Not detected'],['Pimax Play Quad Views',state.pimax?.found ? state.pimax.summary : 'Settings not found'],['DCS',i.dcsRunning ? 'Running' : 'Closed'],['DCS frame limit',i.dcsSettings['graphics.maxFPS'] || 'Not detected'],['DCS desktop VSync',i.dcsSettings['graphics.sync'] || 'Not detected'],['autoexec.cfg frame limit',i.autoexecMaxFps || (i.autoexecPath ? 'Unknown · check the file' : 'No autoexec.cfg')],['RTSS',(i.limiterProcesses || []).join(', ') || 'Not running · check NVIDIA\'s frame limits yourself']];
  $('inventory').innerHTML = info.map(([k,v]) => `<dt>${k}</dt><dd>${escape(v)}</dd>`).join('');
  $('inventoryObservations').innerHTML = i.observations.map(note => `<p>${escape(note)}</p>`).join('');
  $('inventoryFiles').innerHTML = i.files.map(file => `<div class="file"><b>${escape(file.path)}</b><p>${file.exists ? 'Present' : 'Missing'} · ${escape(file.version || 'No version')}<br><span>${escape(file.sha256 || (inventoryHashing && file.exists ? 'Reading the hash…' : 'No hash captured'))}</span></p></div>`).join('') + i.layers.map(layer => `<div class="file"><b>${escape(layer.name || layer.manifestPath)}</b><p>${escape(layer.scope)} · ${layer.enabled ? 'Enabled' : 'Disabled'} · library ${layer.libraryExists ? 'present' : 'missing'}</p><span>${escape(layer.libraryPath)}</span></div>`).join('');
  if (!i.files.length && !i.layers.length) $('inventoryFiles').innerHTML = '<p class="fine">No files or OpenXR layers were found.</p>';
  $('inventoryTime').textContent = new Date(i.capturedAt).toLocaleTimeString('en-GB');
}
function plannedFilesHtml() {
  return plan ? plan.files.map(f => `<div class="file"><b>${f.replaces ? '~' : '+'} ${escape(f.path)}</b><p>${escape(f.purpose)} <span>· ${f.bytes.toLocaleString('en-US')} bytes</span></p>${(f.luaChanges || []).map(c => `<p>${escape(c.path)}: ${escape(c.previousRaw ?? 'absent')} → ${escape(c.installedRaw)}</p>`).join('')}</div>`).join('') : '<p class="fine">Nothing is written before the launch. Read the list shows every file and DCS setting.</p>';
}
/** Recovery: one record of the original files DCS Control changed, restored with one button. */
const ORIGINAL_ACTIONS = {restore:'put the original back', remove:'remove it (DCS Control created it)', settings:'set back only the settings DCS Control changed'};
function renderOriginals() {
  const o = state.originals || {count:0, files:[]}, running = Boolean(state.dcsRunning), open = $('originalFiles')?.open;
  const when = o.lastActionAt ? new Date(o.lastActionAt).toLocaleString('en-GB') : null;
  const last = o.lastAction ? `<p class="fine">Last action: ${escape(o.lastAction)}${when ? ' · '+escape(when) : ''}</p>` : '';
  const folder = `<button class="link-button" id="openBackups" title="${escape(o.folder || '')}">Backups folder</button>`;
  const rows = o.files.map(f => `<div class="file original-file"><b>${escape(f.path)}</b><p>${escape(ORIGINAL_ACTIONS[f.action] || f.action)}${f.detail ? ' · '+escape(f.detail) : ''}</p></div>`).join('');
  // The record cannot be read: nothing is guessed from it. Back to stock DCS removes only DCS Control's own files.
  const damaged = o.state === 'damaged';
  const newer = damaged && /newer version/.test(o.problem || '');
  $('originals').innerHTML = damaged
    ? `<div class="originals-card" id="originalsCard"><div class="originals-head"><div><h3>The record of original files can't be read</h3><p>${newer ? 'It was written by a newer version of DCS Control. Install that version again to go back to stock DCS.' : `DCS Control can't tell what your files were before it changed them, so Launch DCS writes nothing until you press Back to stock DCS. That removes DCS Control's own files${o.count ? ` (${o.count})` : ''} and starts a new record. DCS settings it changed in options.lua stay as they are: check them in DCS.`}</p><p class="fine">${escape(o.problem || '')}</p></div>${newer ? '' : `<button class="button secondary" id="restoreOriginals" ${running || busy ? 'disabled' : ''} ${running ? 'title="Close DCS before restoring"' : ''}>Back to stock DCS</button>`}</div>${rows ? `<details id="originalFiles"${open ? ' open' : ''}><summary>DCS Control's files found in DCS</summary><div class="file-list">${rows}</div></details>` : ''}<div class="inline-actions">${folder}</div></div>`
    : o.count
    ? `<div class="originals-card" id="originalsCard"><div class="originals-head"><div><h3>${o.count} ${o.count === 1 ? 'file' : 'files'} changed by DCS Control</h3><p>Puts each file back as it was. In DCS's settings file (options.lua) only the settings DCS Control changed go back; your own changes stay. The features stay off until you launch from here again.</p>${last}</div><button class="button secondary" id="restoreOriginals" ${running || busy ? 'disabled' : ''} ${running ? 'title="Close DCS before restoring"' : ''}>Back to stock DCS</button></div><details id="originalFiles"${open ? ' open' : ''}><summary>Files</summary><div class="file-list">${rows}</div></details><div class="inline-actions">${folder}</div></div>`
    : `<div class="originals-card empty" id="originalsCard"><p>DCS Control has not changed any file. Each original is backed up before its first change.</p>${last}<div class="inline-actions">${folder}</div></div>`;
  $('restoreOriginals')?.addEventListener('click',() => run('restore').catch(()=>{}));
  $('openBackups').addEventListener('click',() => request('openBackups').catch(showError));
}
/** A setting or block hidden on its page (or in the top bar): its own element, its card or a fold around it. Search
 *  leaves it out. Focus values that follow Pimax Play stay findable: revealSetting shows the Pimax block for them. */
function hiddenOnPage(f) {
  if (!f.element) return true;
  if (f.element.hidden && f.page === 'quad' && pimaxSource(profile)) return false;
  // A tab that is not open hides its rows without leaving them out.
  for (let e = f.element; e && !e.classList?.contains('page'); e = e.parentElement) if (e.hidden && !e.classList.contains('tab-panel')) return true;
  return false;
}
