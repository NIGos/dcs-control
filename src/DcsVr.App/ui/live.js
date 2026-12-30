'use strict';
/* Live mode, and the Checks page. */
// ---- Live mode: while DCS runs, settings its components re-read in flight are written at once -------------------------
// The backend sends the live settings of the applied profile (state.liveFields, from LiveSettings in C#); the page only
// tags those fields and sends the draft a moment after the last edit. Everything else waits for the next launch.
// liveBase: the settings last sent. liveWaits: those of them that DCS does not have (the app's own answer), so they stay
// listed for the next launch.
let liveOn = true, liveTimer = null, liveBase = null, liveWaits = new Set(), liveBusy = null, liveAgain = false, liveStatus = '';
const liveMode = () => Boolean(state?.dcsRunning && state.launchReady && liveOn);
const liveSet = () => new Set(state?.liveFields || []);
const LIVE_HITCH = new Set(['neuralRendering','neuralIntensity','neuralLocalTone','neuralLocalStructure','neuralSkinStructure','neuralStyle','neuralModel','neuralAutomaticMask','neuralUiCorrection','nvidiaFlowScale','bidirectionalFlow']);
function renderLive() {
  const on = liveMode(), set = liveSet();
  document.body.classList.toggle('live-mode', on);
  fields.forEach(f => f.element.classList.toggle('live-field', set.has(f.prop)));
  // While DCS flies with these settings each one says whether it changes at once, or a part of it only (state.livePartly).
  const flying = Boolean(state?.dcsRunning && state.launchReady);
  fields.forEach(f => { const tag = $('live-'+f.path); if (!tag) return; const now = set.has(f.prop) && liveOn; tag.hidden = !flying || f.path === 'dcs' || f.path === 'options'; tag.textContent = !now ? 'Next launch' : state.livePartly?.includes(f.prop) ? 'Partly live' : 'Live'; tag.classList.toggle('now', now); });
  const sw = $('liveSwitch'); if (sw) { sw.hidden = !(state?.dcsRunning && state.launchReady); $('liveToggle').checked = liveOn; }
}
/** The settings (profile properties) that differ between two profiles, as the backend's ChangedSettings names them. */
function changedProps(a, b) {
  if (!a || !b) return [];
  const x = canonical(a), y = canonical(b);
  return [...new Set([...Object.keys(x), ...Object.keys(y)])].filter(k => JSON.stringify(x[k]) !== JSON.stringify(y[k]));
}
/** A setting's name as its field shows it (the visible one first). */
function liveLabel(prop) {
  const list = fields.filter(f => f.prop === prop), f = list.find(x => !x.element.hidden && !x.element.closest('[hidden]')) || list[0];
  return f ? plainTitle(f.title) : prop;
}
const liveNames = props => [...new Set(props.map(liveLabel))].join(', ');
// livePending: the settings as they were when a Live edit found the app busy (applyLive); sent once it is free.
let livePending = null;
function liveResume() {
  const held = livePending; livePending = null;
  // Settings replaced by the command (a preset loaded, an import): that edit is not live any more.
  if (!held || changedProps(held, profile).length) { if (liveStatus === 'Applying live…') liveStatus = ''; return; }
  liveSoon();
}
function liveSoon() {
  if (!liveMode()) { livePending = null; return; }
  liveStatus = 'Applying live…'; if (!busy && !$('statusDot').classList.contains('error')) $('status').textContent = liveStatus;
  clearTimeout(liveTimer); liveTimer = setTimeout(() => { liveTimer = null; applyLive(); }, 400);
}
/** What the module's log says against engine parts just switched on, first sentence each. */
const engineRefusals = (paths, warnings) => { const names = paths.map(p => nameOf(p).toLowerCase());
  return (warnings ?? []).filter(w => / is off: | did not start: | turned itself off: /.test(w) && names.some(n => w.toLowerCase().startsWith(n))).map(w => w.split('. ')[0].replace(/\.$/,'')+'.'); };
/** The module takes a live switch a moment later and says in its log when it refuses it (an unknown DCS version). */
function watchEngineLive(applied, said) {
  const on = applied.filter(p => UI.groupOf[p]?.group === 'engine' && profile[p]); if (!on.length) return;
  for (const wait of [3000, 9000]) setTimeout(async () => {
    if (!state?.dcsRunning || liveStatus !== said) return;
    try { const refused = engineRefusals(on, (await request('engineStatus')).status?.warnings);
      if (refused.length && liveStatus === said) { liveStatus = refused.join(' '); updateWorkflow(); } } catch { /* the next poll or the Engine page says it */ }
  }, wait);
}
/** Sends the draft to the live path now (a pending debounce is flushed); one request at a time, the last edit wins. */
async function applyLive() {
  if (liveTimer) { clearTimeout(liveTimer); liveTimer = null; }
  // Busy (a command runs): the edit is held and sent when it ends (setBusy), not dropped.
  if (busy && liveMode() && !invalid.size) { livePending = clone(profile); return; }
  if (!liveMode() || invalid.size || busy) { if (liveStatus === 'Applying live…') liveStatus = ''; return; }
  if (liveBusy) { liveAgain = true; return liveBusy; }
  const sent = clone(profile), edited = changedProps(liveBase || state.appliedDraft, sent);
  liveBusy = (async () => {
    try {
      const before = liveBase || state.appliedDraft, r = await request('liveApply', draft());
      liveBase = sent; liveWaits = new Set(r.waiting); logLive(before, sent, r.applied);
      // Held: Fine-tune options held back while Canopy frame and aircraft trails runs; they apply live once it is off.
      const held = (r.held || []).filter(p => edited.includes(p));
      const applied = r.applied.filter(p => edited.includes(p)), waiting = r.waiting.filter(p => edited.includes(p) && !held.includes(p));
      const parts = [applied.length ? 'Applied live: '+liveNames(applied)+'.' : '', waiting.length ? 'Waits for the next launch: '+liveNames(waiting)+'.' : '',
        held.length ? 'Applies when Canopy frame and aircraft trails is off: '+liveNames(held)+'.' : ''].filter(Boolean);
      // DLSS 5 style and strength, and the NVIDIA flow's resolution and direction, rebuild their GPU work: a short hitch in
      // the headset is normal. The flow quality preset is not live (R148: OFXR's re-initialisation froze DCS for 6.8 s).
      if (applied.some(p => LIVE_HITCH.has(p))) parts.push('Expect a short hitch.');
      // DCS sets up its DLSS once per mission: a DLSS preset or auto exposure written live is used from the next mission
      // start (the trail fixes apply at once). DLSS improvements switched with auto exposure on carry it too.
      { const nextMission = DLSS_PART_LIST.filter(x => !x.live).map(x => x.json);
        if (applied.some(p => p === 'peripheryDlssPreset' || p === 'focusDlssPreset' || nextMission.includes(p) || (p === 'dlssImprovements' && nextMission.some(k => profile[k])))) parts.push('DLSS presets and auto exposure change at the next mission load.'); }
      // ChainFast / ShaderFast switched on in flight: the shaders DCS made before are found by their output over about three minutes of flight.
      if (applied.includes('engineFastShaderPaths') && profile.engineFastShaderPaths) parts.push('Faster terrain and shader paths reach their full gain within a few minutes of flight.');
      liveStatus = parts.join(' ') || (r.written.length ? 'Applied live.' : '');
      watchEngineLive(applied, liveStatus);
    } catch (error) {
      edited.forEach(p => liveWaits.add(p));
      liveStatus = (edited.length ? 'Waits for the next launch: '+liveNames(edited)+'. ' : '')+error.message;
    } finally { liveBusy = null; }
    // The live result is newer than an error from before the flight (a missing log, say): it replaces it.
    if (state?.dcsRunning && !busy) { $('statusDot').classList.remove('error'); updateWorkflow(); }
    if (liveAgain) { liveAgain = false; await applyLive(); }
  })();
  return liveBusy;
}
document.addEventListener('change', e => {
  if (e.target.id !== 'liveToggle') return;
  liveOn = e.target.checked; liveStatus = '';
  if (!liveOn) livePending = null;
  if (liveOn) liveSoon(); updateWorkflow();
});
/** The launch notice came or went with a poll: Home, the rows and the open status card follow. */
function showLaunchNotice() { renderFeatures(); renderDashboard(); if (page === 'dlss5') refreshDlssFocus(); }
/** DCS's own settings as the poll read them: the pilot can change them in the running DCS (DLSS on: its note goes). */
function takeDcsSettings(values) {
  if (!values || !state?.inventory || JSON.stringify(values) === JSON.stringify(state.inventory.dcsSettings)) return;
  state.inventory.dcsSettings = values; renderFeatures(); updateControls(); sendChangedSoon(true);
}
/** DCS started or closed since the last answer, a poll's or a command's (End DCS, Launch DCS): nothing of the flight before
 *  stays, and the last flight, what ran and the notices are read again. */
function dcsSwitched() { liveOn = true; liveBase = null; liveWaits = new Set(); liveStatus = ''; loadFlight(state.dcsRunning ? 0 : 3000); rereadRan(state.dcsRunning ? 0 : 3000); loadNotices(); }
// DCS can start or close outside the app: Launch and Restore lock while it runs.
let dcsStarted = null; // when the running DCS started (WebBridge.DcsStarted), as the last poll said
async function pollDcs() {
  if (!state || busy || document.hidden) return;
  try { const {dcsRunning, dcsStarted:started, dcsStuck, dcsStuckIds, vramLine, launchNotice, dcsSettings} = await request('dcsStatus');
    // Closed and started again since the last poll: the flight before ends first, then the new one starts below.
    if (state?.dcsRunning && started && dcsStarted && started !== dcsStarted) { state.dcsRunning = false; dcsSwitched(); followFlight(); }
    if (started || !dcsRunning) dcsStarted = started ?? null;
    takeDcsSettings(dcsSettings);
    if (state && JSON.stringify(launchNotice ?? null) !== JSON.stringify(state.launchNotice ?? null)) { state.launchNotice = launchNotice ?? null; showLaunchNotice(); }
    // The video memory census lands after the scan that started it: its line appears with the next poll.
    if (state && vramLine !== undefined && (vramLine || null) !== (state.vramLine || null)) { state.vramLine = vramLine || null; renderDashboard(); }
    // A DCS with no window, or one that stopped answering, is offered to be ended (GitHub #21): on Home and in
    // the top bar. The app counts how long on its own (DcsStuckWatch), so this only reads the answer.
    if (state && (dcsStuck || null) !== (state.dcsStuck || null)) { state.dcsStuck = dcsStuck || null; endDcsArmed = false; renderDashboard(); updateWorkflow(); }
    // The DCS processes the warning is about: End DCS sends them back and ends only those (review 07).
    if (state) state.dcsStuckIds = dcsStuck ? dcsStuckIds || [] : null;
    if (state && dcsRunning !== Boolean(state.dcsRunning)) {
    state.dcsRunning = dcsRunning; dcsSwitched();
    // DCS starting or closing makes an older error stale, and the scan's DCS row and "DCS is closed" check too.
    $('statusDot').classList.remove('error'); statusByMode = true;
    if (state.inventory) state.inventory.dcsRunning = dcsRunning;
    if (state.readiness?.checks) state.readiness.checks = state.readiness.checks.filter(c => c.id !== 'closed');
    followFlight(); updateControls(); renderPage();
    sendChangedSoon(true); renderOriginals(); updateWorkflow(); renderDashboard(); renderInventory(); renderChecks(); } } catch { }
}
setInterval(pollDcs, 4000);
// Back from the taskbar: what happened to DCS meanwhile is shown at once, not at the next turn of the timer. The Engine,
// Pupil and Audio pages stop re-reading their status while the window is hidden, and read it again when it comes back.
document.addEventListener('visibilitychange', () => {
  if (document.hidden) { clearTimeout(engineTimer); clearTimeout(pupilTimer); clearTimeout(audioTimer); engineTimer = pupilTimer = audioTimer = null; return; }
  pollDcs();
  if (!profile) return;
  // A flight started outside the app can have begun and ended meanwhile: the poll sees no difference then.
  if (page === 'home' || page === 'flight') loadFlight(); if (page === 'flight') refreshRan();
  if (page === 'engine') refreshEngine(); else if (PUPIL_TABS.includes(page)) refreshPupil(); else if (page === 'audio') refreshAudio();
});
// ---- Checks: one list, grouped Must fix / Check yourself / OK, each line with its way to the fix ---------------------
// Titles and links for check ids (ProfileValidation codes, Readiness ids). [title, {reveal|page|guide, label, browse}]
const CHECK_INFO = {
  'neural-model':['Model',{reveal:'neuralModel',label:'Open'}],
  'neural-runtime':['DLSS 5 file',{reveal:'neuralRuntimePath',label:'Select file',browse:true}], 'neural-runtime-identity':['DLSS 5 file',{reveal:'neuralRuntimePath',label:'Select file',browse:true}],
  'originals-damaged':['Original files',{page:'recovery',label:'Stock DCS'}], 'leftovers':['Original files',{page:'recovery',label:'Stock DCS'}],
  'vd-not-found':['Virtual Desktop',{page:'setup',label:'Open'}], 'meta-link-not-found':['Meta Horizon Link',{guide:'metalink',label:'Guide'}], 'vd-gaze':['Focus movement',{reveal:'gaze',label:'Open'}], 'vd-refresh':['Refresh rate',{reveal:'headsetRefreshHz',label:'Open'}],
  'depth-agl':['Depth boost',{reveal:'depthBoostMinAglM',label:'Open'}], 'framegen-pass-through':['Stop generating',{reveal:'frameGenPassThrough',label:'Open'}],
  'framegen-helmet-symbols':['Helmet symbols',{reveal:'frameGenHelmetSymbols',label:'Open'}],
  'dcs-not-found':['DCS program',{reveal:'dcs',label:'Select',browse:true}], 'options-not-found':['DCS settings file',{reveal:'options',label:'Select',browse:true}], 'options-location':['DCS settings file',{reveal:'options',label:'Select',browse:true}],
  'vectorxr':['VectorXR',{reveal:'keepVectorXrHeadRotation',label:'Open'}],
  // The other add-ons' lines open their card.
  'layers-off-for-dcs':['Turned off for DCS',{page:'addons',label:'Open'}], 'layer-openxr-toolkit':['OpenXR Toolkit',{page:'addons',label:'Open'}],
  'implicit-layers':['Other VR add-ons',{page:'addons',label:'Open'}], 'layer-motion-compensation':['Motion compensation',{page:'addons',label:'Open'}], 'vectorxr-quad':['VectorXR Quadviews',{reveal:'quadViews',label:'Open'}], 'vectorxr-modules':['VectorXR modules',null], 'vectorxr-pimax-quad':['VectorXR head rotation',{reveal:'quadViews',label:'Open'}], 'vectorxr-necksafer':['Head rotation',null],
  'game':['DCS and Saved Games',{reveal:'dcs',label:'Open'}], 'dcs-launcher':['DCS launcher',{reveal:'keepDcsLauncher',label:'Open'}],
  'dcs-running':['DCS is running',null], 'closed':['DCS is closed',null],
  'neural-hotkey':['DLSS 5 key',{reveal:'neuralToggleKey',label:'Change'}], 'neural-hotkey-dcs':['DLSS 5 key',{reveal:'neuralToggleKey',label:'Change'}],
  'diagnostic-hotkey':['Headset panel key',{reveal:'diagnosticOverlayKey',label:'Change'}], 'diagnostic-hotkey-dcs':['Headset panel key',{reveal:'diagnosticOverlayKey',label:'Change'}],
  'engine-hotkey':['Engine Optimizations key',{reveal:'engineToggleKey',label:'Change'}], 'engine-hotkey-dcs':['Engine Optimizations key',{reveal:'engineToggleKey',label:'Change'}],
  'engine-timer':['Streaming timer refresh',{reveal:'engineTimerRefreshUs',label:'Open'}], 'engine-compile-threads':['Shader compile threads',{reveal:'engineShaderCompileWorkers',label:'Open'}], 'engine-dev':['Developer mode',{reveal:'engineDevMode',label:'Open'}], 'engine-dev-missing':['Developer mode',{reveal:'engineDevMode',label:'Open'}],
  'nvidia-mfaa':['NVIDIA MFAA',null], 'eye-distance':['Eye distance',{reveal:'eyeDistanceMm',label:'Open'}],
  'smooth-cursor-images':['Smooth mouse cursor',{reveal:'smoothCursor',label:'Open'}], 'fps-cap':['Frame limit',{reveal:'fpsLimit',label:'Open'}], 'dcs-vsync':['Turn off VSync',{reveal:'disableDcsVSync',label:'Open'}],
  'hotkey-conflict':['In-flight keys',{reveal:'diagnosticOverlayKey',label:'Change'}],
  // 3D headphone audio (ProfileValidation and Readiness: the module's ranges, its key, DCS's sound output, the log).
  'audio-hrtf':['Ear profile',{reveal:'binauralHrtf',label:'Choose'}], 'audio-hrtf-missing':['Ear profile',{reveal:'binauralHrtf',label:'Choose'}],
  'audio-head-size':['Head size',{reveal:'headCircumferenceCm',label:'Open'}], 'audio-max-sounds':['Maximum 3D sounds',{reveal:'binauralMaxObjects',label:'Open'}],
  'audio-level':['3D sound level',{reveal:'binauralLevelTrimDb',label:'Open'}], 'audio-cpu':['CPU budget',{reveal:'binauralCpuBudgetPercent',label:'Open'}],
  'audio-contexts':['3D audio contexts',null], 'audio-hotkey':['3D audio key',{reveal:'audioToggleKey',label:'Change'}], 'audio-hotkey-dcs':['3D audio key',{reveal:'audioToggleKey',label:'Change'}],
  'audio-layout':['DCS speaker layout',{page:'audio',label:'Open'}], 'audio-spatial':['Windows spatial sound in DCS',{page:'audio',label:'Open'}],
  'audio-head-pose':['Head tracking between frames',{reveal:'binauralLateHeadTracking',label:'Open'}], 'audio-status':['3D headphone audio',{page:'audio',label:'Open'}],
  'audio-hrtf-refused':['Ear profile',{reveal:'binauralHrtf',label:'Choose'}],
  'audio-backoff':['CPU budget',{reveal:'binauralCpuBudgetPercent',label:'Open'}],
  'audio-cockpit-space':['Cockpit space',{reveal:'cockpitSpace',label:'Open'}], 'audio-cockpit-type':['Cockpit type',{reveal:'cockpitSpaceFamily',label:'Choose'}],
  'audio-space-early':['Cockpit space',{reveal:'cockpitSpace',label:'Open'}],
  'pimax-fovea':['Focus area from Pimax Play',{page:'foveation',label:'Open'}], 'quad-coverage-cap':['Focus area size',{page:'foveation',label:'Open'}], 'quad-vertical-offset':['Vertical position',{reveal:'pimaxVerticalOffset',label:'Open'}], 'quad-offset-gaze':['Vertical position',{reveal:'pimaxVerticalOffset',label:'Open'}], 'quad-horizontal-offset':['Horizontal position',{reveal:'pimaxHorizontalOffset',label:'Open'}], 'quad-offset-side':['Horizontal position',{reveal:'pimaxHorizontalOffset',label:'Open'}],
  'quad-cheeky':['Quad Views and DLSS',{page:'foveation',label:'Open'}], 'quad-runtime':['Quad Views',{reveal:'quadViews',label:'Open'}], 'quad-adapter-provider':['Quad Views',{reveal:'quadViewsLayerDirectory',label:'Open'}],
  'quad-focus':['DLSS 5 on the focus area',null], 'pimax-native-replaced':['Quad Views',null], 'fovea-source':['Focus area settings',{reveal:'foveaSource',label:'Open'}],
  'process-lasso':['CPU Boost',{page:'boost',label:'Open'}], 'boost-choice':['CPU Boost',{page:'boost',label:'Open'}], 'engine-prefetch':['Terrain prefetch fix',{reveal:'boostPrefetch',label:'Open'}], 'monitor-mode':['Monitor mode',{reveal:'flightDisplayMode',label:'Open'}], 'boost-high-priority':['DCS priority',{reveal:'boostDcsPriority',label:'Open'}],
  'framegen-factor':['Generated frames',{reveal:'frameGenFactor',label:'Open'}], 'flow-preset':['Motion quality',{reveal:'flowPreset',label:'Open'}], 'flow-scale':['Motion resolution',{reveal:'nvidiaFlowScale',label:'Open'}],
  'fps-mode':['Frame limit',{reveal:'fpsLimit',label:'Open'}], 'fps-under-target':['Frame limit',{reveal:'fpsLimit',label:'Open'}], 'adaptive-cadence-cap':['Frame limit',{reveal:'fpsLimit',label:'Open'}],
  'refresh-rate':['Refresh rate',{reveal:'refreshFromHeadset',label:'Open'}], 'external-limiters':['Other FPS limits',null], 'runtime-reprojection':['Motion smoothing',null], 'native-quad-buffer':['Smoothness buffer',{reveal:'frameGenDeepPipeline',label:'Open'}],
  'route-mismatch':['Headset',{page:'setup',label:'Open'}], 'steamvr-not-found':['SteamVR',{guide:'steamvr',label:'Guide'}], 'pico-not-found':['PICO Connect',{guide:'pico',label:'Guide'}],
  'gaze-bridge-missing':['Eye tracking',{guide:'gaze',label:'Guide'}], 'runtime':['OpenXR runtime',{page:'setup',label:'Open'}],
  'active-backup':['Applied profile',{page:'recovery',label:'Stock DCS'}], 'deployment':['Files and components',{page:'diagnostics',label:'Review',review:true}],
  'write-access':['Write access to game folders',{action:'grantWriteAccess',label:'Grant access'}], 'write-blocked':['Write access to game folders',null],
  'dlss-gpu':['DLSS 5 graphics card',{page:'dlss',label:'Open'}], 'framegen-gpu':['Frame generation graphics card',{reveal:'frameGen',label:'Open'}],
  'foreign-dxgi':['Another program\'s dxgi.dll',null], 'graphics-addon':['Graphics add-on in DCS',null],
  'tobii-paused':['Desktop Tobii',{action:'resumeTobii',label:'Start Tobii'}],
  'pupil-gaze':['Pupil shift',{page:'pupil',label:'Open'}], 'pupil-radius':['Pupil shift',{reveal:'pupilShiftEyeRadiusMm',label:'Open'}], 'pupil-image':['Pupil shift',{reveal:'pupilShiftVirtualImageM',label:'Open'}],
  'periphery-stability-strength':['Periphery stability',{reveal:'peripheryStabilityStrength',label:'Open'}], 'periphery-stability-provider':['Periphery stability',{page:'foveation',label:'Open'}], 'far-depth-needs':['Far depth',{page:'pupil',label:'Open'}], 'dcs-msaa':['DCS anti-aliasing',null], 'dcs-color-grading':['DCS Color Grading',{reveal:'colorGradingOff',label:'Open'}], 'dcs-mirrors-fg':['DCS mirrors',null],
  'pupil-hotkey':['Pupil shift key',{reveal:'pupilShiftToggleKey',label:'Open'}], 'pupil-hotkey-dcs':['Pupil shift key',{reveal:'pupilShiftToggleKey',label:'Open'}],
  'depth-gaze':['Depth boost',{page:'pupil',label:'Open'}], 'depth-max':['Depth boost',{reveal:'depthBoostMax',label:'Open'}], 'depth-near':['Depth boost',{reveal:'depthBoostNearM',label:'Open'}],
  'depth-mode':['Depth boost',{reveal:'depthBoostMode',label:'Open'}], 'depth-realistic-max':['Depth boost',{reveal:'depthBoostRealisticMax',label:'Open'}], 'depth-far':['Depth boost',{reveal:'depthBoostFarStartM',label:'Open'}],
  'depth-hotkey':['Depth boost key',{reveal:'depthBoostToggleKey',label:'Open'}], 'depth-hotkey-dcs':['Depth boost key',{reveal:'depthBoostToggleKey',label:'Open'}],
  'color-hotkey':['Color mode key',{reveal:'colorModeKey',label:'Change'}], 'color-hotkey-dcs':['Color mode key',{reveal:'colorModeKey',label:'Change'}],
  'fg-mode-hotkey':['Frame generation key',{reveal:'frameGenModeKey',label:'Change'}], 'fg-mode-hotkey-dcs':['Frame generation key',{reveal:'frameGenModeKey',label:'Change'}], 'fg-key-cap':['Frame limit',{reveal:'fpsLimit',label:'Open'}], 'visual-gaze':['Eye-focus blur',{page:'foveation',label:'Open'}],
  'foveated-fg-needs':['Foveated frame generation',{reveal:'frameGenFoveated',label:'Open'}],

  'focus-preset':['Focus DLSS preset',{reveal:'focusDlssPreset',label:'Open'}],
  'periphery-preset':['Periphery DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}], 'periphery-preset-needs':['Periphery DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}],
  'dlaa-cost':['DLAA'], 'periphery-preset-dlss':['DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}], 'dlss-improvements-dlss':['DLSS improvements',{reveal:'dlssImprovements',label:'Open'}], 'fg-dlss-improvements-off':['DLSS improvements',{reveal:'dlssImprovements',label:'Open'}], 'nvidia-dlss-preset':['NVIDIA DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}],
  'neural-area':['DLSS 5 area',{reveal:'neuralFocusArea',label:'Open'}], 'neural-depth':['Depth direction',{reveal:'neuralDepth',label:'Open'}],
  'fovea-width':['Focus width in stereo',{reveal:'foveaWidth',label:'Open'}], 'fovea-height':['Focus height in stereo',{reveal:'foveaHeight',label:'Open'}], 'peripheral-scale':['Periphery resolution',{reveal:'pimaxPeripheral',label:'Open'}],
  'foveated-sr-periphery':['Super Resolution periphery',{reveal:'foveatedDlssPeripheralScale',label:'Open'}], 'foveated-sr-center-preset':['Focus preset',{reveal:'foveatedDlssCenterPreset',label:'Open'}],
  'foveated-sr-periphery-preset':['Periphery preset',{reveal:'foveatedDlssPeripheryPreset',label:'Open'}], 'headset-picture':['Picture for the headset',{reveal:'headsetPicture',label:'Open'}], 'headset-picture-scale':['Picture size',{reveal:'headsetPictureScale',label:'Open'}], 'quad-focus-scale':['Focus resolution',{reveal:'quadFocusScale',label:'Open'}], 'quad-sharpening':['Focus sharpening',{reveal:'quadSharpening',label:'Open'}], 'quad-periphery-contrast':['Periphery contrast',{reveal:'quadPeripheryContrast',label:'Open'}], 'quad-edge-blend':['Focus edge blending',{reveal:'quadEdgeBlend',label:'Open'}], 'quad-gaze-glide':['Smooth small gaze movements',{reveal:'quadGazeGlideMs',label:'Open'}], 'quad-head-yaw-gain':['Horizontal gain',{reveal:'quadHeadYawGain',label:'Open'}], 'quad-head-pitch-gain':['Vertical gain',{reveal:'quadHeadPitchGain',label:'Open'}], 'quad-head-yaw-deadzone':['Horizontal dead zone',{reveal:'quadHeadYawDeadzone',label:'Open'}], 'quad-head-pitch-deadzone':['Vertical dead zone',{reveal:'quadHeadPitchDeadzone',label:'Open'}], 'quad-focus-fade-in':['Focus fade-in',{reveal:'quadFocusFadeIn',label:'Open'}], 'quad-band-match':['Match brightness at the edge',{reveal:'quadBandMatch',label:'Open'}], 'neural-scale':['Working scale',{reveal:'neuralWorkingScale',label:'Open'}], 'neural-intensity':['Intensity',{reveal:'neuralIntensity',label:'Open'}], 'neural-local-tone':['Local contrast',{reveal:'neuralLocalTone',label:'Open'}], 'neural-local-structure':['Fine detail',{reveal:'neuralLocalStructure',label:'Open'}], 'neural-skin-structure':['Skin detail',{reveal:'neuralSkinStructure',label:'Open'}], 'neural-color':['Color strength',{reveal:'neuralColorStrength',label:'Open'}], 'neural-transfer':['Transfer strength',{reveal:'neuralTransferStrength',label:'Open'}], 'neural-paper-white':['White level',{reveal:'neuralPaperWhiteScale',label:'Open'}], 'neural-motion-x':['Horizontal motion scale',{reveal:'neuralMotionScaleX',label:'Open'}], 'neural-motion-y':['Vertical motion scale',{reveal:'neuralMotionScaleY',label:'Open'}], 'rendered-fps-cap':['Custom limit',{reveal:'renderedFpsCap',label:'Open'}], 'far-depth-hotkey':['Far depth key',{reveal:'farDepthToggleKey',label:'Change'}], 'far-depth-hotkey-dcs':['Far depth key',{reveal:'farDepthToggleKey',label:'Change'}], 'far-depth-preset':['Far depth',{reveal:'farDepthPreset',label:'Open'}], 'schema':['Profile file',null], 'profile-id':['Profile name',null], 'profile-name':['Profile name',null], 'enum':['Profile file',null]
};
/** A key conflict opens the key its message names first (ProfileValidation's wording). */
function conflictInfo(text) {
  const key = [['frame generation key','frameGenModeKey'],['3D audio switch','audioToggleKey'],['Far depth','farDepthToggleKey'],['color mode key','colorModeKey'],['Depth boost switch','depthBoostToggleKey'],['Pupil shift switch','pupilShiftToggleKey'],
    ['Engine Optimizations switch','engineToggleKey'],['DLSS 5 toggle','neuralToggleKey']].find(([name]) => String(text).startsWith('The '+name))?.[1] || 'diagnosticOverlayKey';
  return ['In-flight keys',{reveal:key,label:'Change'}];
}
/** An app-list check (ProfileValidation: "Free video memory cannot close …", "Programs to close has …", "CPU Boost cannot move …",
 *  "Background apps has …") opens the list it names, inside its fold if need be. */
const APP_LIST_CHECKS = ['boost-launcher','boost-vd-stream','boost-app-name','boost-app-wildcard'];
function listInfo(text) {
  return ['App lists',{reveal:/^(Free video memory|Programs to close)/.test(String(text)) ? 'freeVramApps' : 'boostBackgroundApps',label:'Open'}];
}
/** Visual realism's range checks are "visual-" + the field (ProfileValidation): they open that field. */
function visualInfo(id) {
  const f = /^visual-/.test(id) ? fields.find(x => x.path === id.slice(7)) : null;
  return f ? [plainTitle(f.title),{reveal:f.path,label:'Open'}] : undefined;
}
const GROUPS = [['fix','To fix'],['check','To check'],['ok','OK']];
/** Profile issues (every edit) and, after Check this PC, the readiness checks; one entry per id. */
function checkItems() {
  const items = [], seen = new Set();
  const add = (id,group,title,text,guide) => { const key = id+'|'+text; if (seen.has(key)) return; seen.add(key); const info = id === 'hotkey-conflict' ? conflictInfo(text) : APP_LIST_CHECKS.includes(id) ? listInfo(text) : CHECK_INFO[id] ?? visualInfo(id); items.push({id,group,title:info?.[0] || title,text,action:info?.[1] || (guide && !['paths','recovery'].includes(guide) ? {guide,label:'Guide'} : null)}); };
  // Profile checks follow the draft; readiness repeats them under the generic "Settings" title (Setup.cs). Those copies
  // are skipped even when the issue is gone, since state.issues is always the fresher list (a stale "DCS is running").
  // A running DCS is a state, not a fault: the bar shows it, and the launch lock is the core's.
  for (const i of state?.issues || []) if (i.code === 'dcs-running') add(i.code, 'ok', 'Profile', 'Settings that are not live apply at the next launch.'); else add(i.code, i.severity === 'Error' ? 'fix' : i.severity === 'Warning' ? 'check' : 'ok', 'Profile', i.message);
  for (const c of state?.readiness?.checks || []) if (c.title !== 'Settings')
    add(c.id, c.state === 'Error' ? 'fix' : c.state === 'Pass' ? 'ok' : 'check', c.title, c.detail, c.guide);
  return items;
}
function actionHtml(a) {
  if (!a) return '';
  if (a.reveal) return `<button class="link-button" data-reveal="${escape(a.reveal)}"${a.browse ? ' data-browse-after="1"' : ''}>${escape(a.label)}</button>`;
  if (a.guide) return `<button class="link-button" data-guide="${escape(a.guide)}">${escape(a.label)}</button>`;
  if (a.review) return `<button class="link-button" data-review="1">${escape(a.label)}</button>`;
  if (a.action) return `<button class="link-button" data-run="${escape(a.action)}">${escape(a.label)}</button>`;
  return a.page === 'diagnostics' ? '' : `<button class="link-button" data-open-page="${escape(a.page)}">${escape(a.label)}</button>`;
}
function renderChecks() {
  const items = checkItems(), mark = {fix:'!',check:'?',ok:'✓'};
  const row = c => `<div class="check-row ${c.group}" title="${escape(c.text)}"><span class="check-mark" aria-hidden="true">${mark[c.group]}</span><button type="button" class="check-line" aria-expanded="false"><b>${escape(c.title)}</b><span>${escape(c.text)}</span></button>${actionHtml(c.action)}</div>`;
  const count = g => items.filter(c => c.group === g).length, open = $('checkGroups').querySelector('details.check-ok')?.open;
  $('checkGroups').innerHTML = GROUPS.map(([g,label]) => {
    const list = items.filter(c => c.group === g);
    if (g === 'ok') return list.length ? `<details class="check-group check-ok"${open ? ' open' : ''}><summary><span class="check-count">${list.length}</span>OK</summary>${list.map(row).join('')}</details>` : '';
    return `<section class="check-group check-${g}" aria-label="${label}"><h3><span class="check-count">${list.length}</span>${label}</h3>${list.length ? list.map(row).join('') : `<p class="fine check-none">${g === 'fix' ? 'Nothing blocks Launch DCS.' : 'Nothing to check.'}</p>`}</section>`;
  }).join('');
  const r = state?.readiness;
  $('checksNote').textContent = r ? `Checked with these settings: ${count('fix')} to fix, ${count('check')} to check.` : 'Settings are checked as you change them. Check this PC adds the headset software, drivers and write access.';
}
document.addEventListener('click', e => {
  const line = e.target.closest('.check-line'); if (line) { const r = line.closest('.check-row'); r.classList.toggle('expanded'); line.setAttribute('aria-expanded',String(r.classList.contains('expanded'))); }
  const guide = e.target.closest('[data-guide]'); if (guide && !busy && guide.closest('#checkGroups')) request('openGuide',{guide:guide.dataset.guide}).catch(showError);
  if (e.target.closest('#checkGroups [data-review]') && !busy) run('preview').catch(()=>{});
  const action = e.target.closest('#checkGroups [data-run]'); if (action && !busy) run(action.dataset.run).catch(()=>{});
});
/** The route and the features a profile runs, e.g. "Pimax · Quad Views + DLSS 5". With Optimizations only the VR
 *  features stay in the profile for the next VR flight but do not run, so they are not named, and neither is what the
 *  launch notice (missed) says is not in this flight. */
function runsWith(p, missed) {
  if (!p) return 'DCS as it is';
  const on = featureState(p), vr = !p.desktop, route = p.desktop ? 'Optimizations only' : routeOf(p).name;
  const out = key => Boolean(missed?.keys.includes(key));
  const running = [vr && on.quad && !out('quad') && (p.quadViews === 'PimaxNative' ? 'Pimax Quad Views' : 'Quad Views'), vr && !out('dlss') && (p.neuralRendering ? 'DLSS 5' : foveatedSr(p) && 'Foveated Super Resolution'), vr && on.framegen && !out('framegen') && 'Frame generation', on.boost && 'CPU Boost', engineRuns(p) && 'Engine Optimizations'].filter(Boolean);
  return route+' · '+(running.length ? running.join(' + ') : 'DCS as it is');
}
// End DCS, on Home and in the top bar: one question (endDcsArmed) and one request for both.
const renderEndDcs = () => { renderDashboard(); updateWorkflow(); };
document.addEventListener('click', async e => {
  if (!e.target.closest('[data-end-dcs]')) { if (endDcsArmed) { endDcsArmed = false; renderEndDcs(); } return; }
  if (!endDcsArmed) { endDcsArmed = true; renderEndDcs(); return; }
  // While another command runs nothing can be sent: the question stays, and the next click ends DCS.
  if (busy) return;
  endDcsArmed = false; const instances = state.dcsStuckIds || []; state.dcsStuck = null; state.dcsStuckIds = null;
  try { await run('endDcs',{instances}); } catch { }
});
/** End DCS from the launch menu: asked once, then the same request. */
async function endDcsAsked() {
  if (busy || !stuckDcs()) return;
  if (!await ask('End DCS', `<p>${escape(STUCK_WORDS[stuckDcs()].join('. '))} The mission in progress is lost.</p>`, 'End DCS')) return;
  endDcsArmed = false; const instances = state.dcsStuckIds || []; state.dcsStuck = null; state.dcsStuckIds = null;
  try { await run('endDcs',{instances}); } catch { }
}
