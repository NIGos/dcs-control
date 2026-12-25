'use strict';
const $ = id => document.getElementById(id);
/** The features the guided setup offers, with the names of featureState. What each page holds is in catalog.js. */
const FEATURES = [
  ['engine','Engine Optimizations','CPU work inside DCS','engine'],
  ['boost','CPU Boost','CPU scheduling','boost'],
  ['quad','Quad Views','foveated rendering · VR','foveation'],
  ['dlss','DLSS 5','neural rendering · VR','dlss'],
  ['framegen','Frame generation','generated frames · VR','framegen']
];
// <uses-rules>
/** The engine optimizations a profile turns on (Engine Optimizations page). */
const ENGINE_PARTS = ['engineShaderTimeCache','enginePartitionBoost','engineCostWeights','engineShadowInstancing','engineFrameHeap','engineTaskQueueClock','engineModelAllocator','engineTextureDedupe','engineEffectBufferSkip','enginePlainCounter','engineStateFilter','engineEmptyItemSkip','engineShadowRecorder','engineGBufferRecorder'];
// The GPU savings among the engine's parts: Cache distant shadows and Skip hidden water are off by default. Leave out tiny
// terrain triangles is not one of them: it is a bool or null and always comes with State filter.
const GPU_SAVINGS = ['engineShadowCache','engineWaterSkip','engineFastShaderPaths','engineBillboardSpread','engineBillboardPack','engineTreeCull','engineAsubGpuGrid','engineIdleEffectSkip'];
// </uses-rules>
let state, profile, dcs = '', options = '', page = '', busy = false, plan = null;
let sequence = 0, toastTimer, searchResults = [], lastProvider = 'QuadViewsFoveated', lastFrameGen = 'Nvidia', savedDraftJson = null, draftTimer, flight = null;
const pending = new Map(), fields = [], invalid = new Set();
const clone = value => JSON.parse(JSON.stringify(value));
let pendingDxgiAction = null;
const dxgiAcknowledged = dxgi => { try { return localStorage.getItem('dxgiAck:'+dxgi.sha256) === '1'; } catch { return false; } };
const NO_TIMEOUT = new Set(['browse','hrtfImport','save','import','export','importSboys','prepareSboys','diagnosticPackage','launch','launch2d','apply','restore','grantWriteAccess','resumeTobii','updateInstall','updateRollback','endDcs']);
const escape = value => String(value ?? '').replace(/[&<>"']/g,c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const empty = value => value.trim() || null;
const num = value => String(Number(Number(value).toFixed(4)));
/** A profile's own focus values in Pimax Play's Quick units, converted exactly like Pimax Quick (Pimax stores 4 decimals):
 *  Horizontal/Vertical FOV q is a focus q of the view (the percentage Pimax Play shows); Center Resolution c is a pixel density of c / 100
 *  (120% → 1.2); Peripheral Resolution r is a density of 0.01 + 0.98 × (r − 1) / 99 (15% → 0.1486). */
// <uses-rules>
const fixed4 = v => Number(v.toFixed(4));
/** Twins of PimaxPlayUnits.QuickFovFromShare, ShareFromQuickFov, CenterFromDensity, DensityFromCenter, PeripheralPercent,
 *  PeripheryFromPercent, OffsetFromStored and StoredFromOffset (Vertical Offset: -100 to 100 is -0.5 to 0.5 for the layer). */
const PIMAX = {
  quickFromShare: s => s * 100, shareFromQuick: q => fixed4(q * .01),
  centerFromDensity: d => d * 100, densityFromCenter: c => fixed4(c / 100),
  peripheralPercent: d => 1 + (d - .01) / .98 * 99, peripheryFromPercent: v => fixed4(.01 + fixed4((v - 1) / 99) * .98),
  offsetFromStored: s => s * 200, storedFromOffset: v => fixed4(v / 200)
};
/** The bounds [min, max, step] of the focus fields, in Pimax Play's units. The tests drive ProfileValidation with them: each end is accepted there and one step beyond it is not. */
const FOCUS_RANGES = {center:[50,200,1], peripheral:[16,100,1], fov:[10,90,1]};
// </uses-rules>
/** Shown like Pimax Play shows its sliders: whole percent, rounded half up. Stored values change only when edited. */
const whole = v => Math.round(v);
function request(action, data = {}) {
  return new Promise((resolve,reject) => {
    if (!window.chrome?.webview) { reject(new Error('Open this interface in DCS Control to connect to its local services.')); return; }
    const id = String(++sequence);
    // A file dialog, a Windows prompt or a download waits for the pilot as long as it takes.
    const timer = NO_TIMEOUT.has(action) ? null : setTimeout(() => { pending.delete(id); reject(new Error(action === 'checkReadiness' ? 'No answer after 2 minutes. Check the status before you try again.' : 'No answer after 2 minutes. Check the status, or press Check this PC under Help, before you try again.')); },120000);
    pending.set(id,{resolve,reject,timer}); window.chrome.webview.postMessage({id,action,data});
  });
}
window.chrome?.webview?.addEventListener('message',e => {
  const item = pending.get(e.data.id); if (!item) return; pending.delete(e.data.id); clearTimeout(item.timer);
  e.data.ok ? item.resolve(e.data.data) : item.reject(new Error(e.data.error));
});
const draft = extras => ({profile:clone(profile),dcs,options,...extras});
/** Each edit reaches the backend shortly after the last keystroke; its reply carries the checks and the dxgi.dll question
 *  for the draft as it is now, so the Checks page and Launch never work from an older draft's view. */
let changedTimer = null, changedGeneration = 0, changedInFlight = 0;
// keep: the draft did not change (the DCS-status poll); Review files and the checks stay valid. A pending edit wins.
let changedKeep = true;
function sendChangedSoon(keep = false) {
  changedKeep = (changedTimer === null || changedKeep) && keep;
  clearTimeout(changedTimer);
  changedTimer = setTimeout(() => {
    changedTimer = null;
    const keepNow = changedKeep;
    if (invalid.size) { request('changed').catch(showError); return; }
    const mine = changedGeneration; changedInFlight++;
    request('changed', {...draft(), keep: keepNow}).then(r => {
      // A command sent since (Import, Reset, Detect…) replied with newer checks: this reply is for an older draft.
      if (mine === changedGeneration) applyChanged(r);
    }).catch(showError).finally(() => changedInFlight--);
  }, 250);
}
function applyChanged(r) {
  if (!state || !r || !r.issues) return;
  state.issues = r.issues; state.foreignDxgi = r.foreignDxgi ?? null; if ('headsetRefresh' in r) state.headsetRefresh = r.headsetRefresh; if ('ownQuadViews' in r) state.ownQuadViews = r.ownQuadViews;
  if (r.dcsSettings && state.inventory) state.inventory.dcsSettings = r.dcsSettings;
  if ('addOns' in r) { state.addOns = r.addOns; renderAddOns(); }
  if ('engine' in r) { state.engine = r.engine; renderFeatures(); if (engineStatus) renderEngine(); }
  renderEdits(); updateControls();
}
/** The draft on screen survives an app restart: saved (state root\draft.json) a moment after it last changed. */
function saveDraftSoon() {
  clearTimeout(draftTimer);
  draftTimer = setTimeout(() => {
    if (!profile || invalid.size) return;
    const d = draft(), json = JSON.stringify(d); if (json === savedDraftJson && !draftDetach) return;
    sendDraft(d, json).catch(() => {});
  }, 700);
}
// draftSaving: the last save on its way (the backend answers them in order), so a flush waits for it. draftDetach: Undo
// changes went back to the installed settings, which are no preset's edit: the next save leaves the active preset first.
// It holds the name of the preset to leave and stays after a failed save, so the next save tries again; once that preset
// is no longer the active one it is dropped, so a preset made active later keeps following its edits.
// draftTest: the web smoke's hooks (failNext: the next save is refused; sent: the order of saves and window requests, a
// save that leaves the active preset marked; detach: the preset a pending Undo still has to leave).
let draftSaving = null, draftDetach = null;
const draftTest = {failNext:false, sent:null, get detach() { return draftDetach; }};
function sendDraft(d, json) {
  savedDraftJson = json; presetSavedMark('Saving…');
  if (draftDetach && state?.presets?.active !== draftDetach) draftDetach = null;
  const detach = draftDetach; draftTest.sent?.push(detach ? 'saveDraft detach' : 'saveDraft');
  const sent = (draftTest.failNext ? (draftTest.failNext = false, Promise.reject(new Error('The save was refused (test).'))) : request('saveDraft', detach ? {...d, detach:true} : d)).then(() => {
    if (detach) { if (draftDetach === detach) draftDetach = null; if (state?.presets?.active === detach) { state.presets.active = null; renderPresets(); } }
    presetSavedMark('Saved');
  // '' (not null, which sync() takes for "the first reply, already on disk"): the next sync or flush saves it again.
  }, error => { if (savedDraftJson === json) savedDraftJson = ''; presetSavedMark('Not saved'); throw error; });
  // The preset this save leaves: a flush while it is on its way does not send it again.
  sent.detach = detach; draftSaving = sent; sent.catch(() => {}).finally(() => { if (draftSaving === sent) draftSaving = null; });
  return sent;
}
/** Saves a pending edit now (before a preset is switched, renamed or created: the edit belongs to the preset it was made in),
 *  and waits for a save already on its way. Throws when the edit could not be saved: the caller stops. */
async function flushDraft() {
  clearTimeout(draftTimer);
  if (profile && !invalid.size) { const d = draft(), json = JSON.stringify(d); if (json !== savedDraftJson || draftDetach && draftSaving?.detach !== draftDetach) sendDraft(d, json).catch(() => {}); }
  if (!draftSaving) return;
  try { await draftSaving; }
  catch (error) { throw new Error('Your last change could not be saved, so this was stopped. '+error.message); }
}
/** Closes the window once the last edit is saved (a save that fails does not keep the window open). */
function closeAfterFlush() { return flushDraft().catch(() => {}).then(() => { draftTest.sent?.push('window'); return request('window',{op:'close'}); }); }
function showError(error) { $('status').textContent = error.message; $('statusTitle').textContent = 'Needs attention'; $('statusDot').classList.add('error'); $('toastText').textContent = error.message; $('toastUndo').hidden = true; $('toast').classList.add('error'); $('toast').hidden = false; clearTimeout(toastTimer); toastTimer = setTimeout(() => $('toast').hidden = true,9000); }
// The command in progress, for the web smoke: commandsStarted counts them, commandDone resolves when the last one ended.
let commandsStarted = 0, commandDone = Promise.resolve(), commandEnded = null;
function setBusy(value) {
  if (value && !busy) { commandsStarted++; commandDone = new Promise(resolve => commandEnded = resolve); }
  else if (!value && commandEnded) { const ended = commandEnded; commandEnded = null; ended(); }
  busy = value; document.body.classList.toggle('busy',value);
  // The top bar and the list of changes are outside #pages but must lock too: a setting switched during a request would
  // be silently replaced by the reply.
  document.querySelectorAll('#pages button, #pages input, #pages select, #pages textarea, .top .tb, .top input, .tray button').forEach(el => { if (value) { el.dataset.wasDisabled = String(el.disabled); el.disabled = true; } else if (el.dataset.wasDisabled) { el.disabled = el.dataset.wasDisabled === 'true'; delete el.dataset.wasDisabled; } });
  ['importProfile','saveProfile'].forEach(id => $(id).disabled = value);
  // Controls whose state changed during the command (a reply, an update check) must not get the old one back.
  if (!value && state) { $('openSboys').disabled = !state.sboysReady; renderOriginals(); renderUpdates(); renderAddOns(); }
  updateWorkflow();
  // A Live edit that came while a command ran goes now (unless the settings were replaced or Live went off meanwhile).
  if (!value && livePending) liveResume();
}
/** The short state of the draft, in the top bar and on Home. */
const STATE_WORDS = {running:'DCS is running', ready:'Ready to fly', changes:'Not applied yet', invalid:'Check the marked values'};
// A running DCS that looks stuck (GitHub #21), in the top bar of every page: the title, then the line next to End DCS.
const STUCK_WORDS = {NoWindow:['DCS has no window','It still runs in the background.'], NotResponding:['DCS is not responding','It may still be loading a mission.'], Crashed:['DCS has crashed','Its crash window is still open.']};
/** 'NoWindow', 'NotResponding' or 'Crashed' while the running DCS has looked stuck for long enough to offer ending it; else null. */
const stuckDcs = () => state?.dcsRunning && STUCK_WORDS[state.dcsStuck] ? state.dcsStuck : null;
// Ending DCS asks once, in place: unsaved progress in a DCS that is only loading would be lost.
let endDcsArmed = false;
const endDcsLabel = () => endDcsArmed ? 'End DCS? Click again' : 'End DCS';
const WORKING = {launch:'Applying the settings and starting DCS…', launch2d:'Applying the settings and starting DCS on the monitor…', apply:'Applying the settings without starting DCS…', preview:'Listing the files Launch DCS writes…', restore:'Putting the original files back…'};
async function run(action, extras = {}) {
  if (invalid.size && ['preview','apply','launch','launch2d','save','resetNeural','export','checkReadiness'].includes(action)) { const error = new Error('Correct the marked values first.'); showError(error); throw error; }
  // A second click while a command runs is ignored: Launch and Apply never run twice.
  if (busy) return; setBusy(true); $('statusTitle').textContent = 'Working'; $('status').textContent = WORKING[action] || 'Working…';
  if (action === 'preview' || action === 'apply' || action === 'launch' || action === 'launch2d') plan = null;
  if (action === 'import') preVdFocus = null;
  // A pending edit goes with this command's draft; a "changed" already on its way is outdated by its reply.
  clearTimeout(changedTimer); changedTimer = null; changedGeneration++;
  try { const result = await request(action,draft(extras)); sync(result); if (action === 'preview') showPlan(); return result; }
  catch(error) {
    showError(error);
    // Launch, Apply and Back to stock can fail after some files were written (DCS.exe refused to start): the page asks
    // for the state again instead of showing what was there before (audit 2026-12-13). The error stays on screen.
    if (STATE_AFTER_ERROR.has(action)) try { const fresh = await request('refresh', draft()); sync(fresh); showError(error); } catch {}
    throw error;
  }
  finally { setBusy(false); updateControls(); }
}
const STATE_AFTER_ERROR = new Set(['launch','launch2d','apply','restore','grantWriteAccess','endDcs']);
/** Review files: the read-only list of what Launch DCS writes for this draft. */
/** Shows the dxgi.dll question when it is still unanswered; the action then runs from the dialog. False: run it now. */
function askDxgiFirst(action) {
  const dxgi = state?.foreignDxgi; if (!dxgi || dxgiAcknowledged(dxgi)) return false;
  pendingDxgiAction = action;
  const name = dxgi.product || 'another program';
  $('dxgiText').textContent = `${name[0].toUpperCase()+name.slice(1)} and DLSS 5 both use the file dxgi.dll in DCS's bin folder. Keep it working: both load, so ${name} still works in DCS. Set it aside: ${name} stays off in DCS while this profile is applied. Your file is backed up either way.`;
  $('dxgiDialog').showModal(); return true;
}
/** askDxgiFirst after the checks caught up with the last edit (DLSS 5 just turned on brings the dxgi.dll question). */
async function askDxgiFresh(action, held = false) {
  if ((changedTimer || changedInFlight) && !invalid.size) {
    clearTimeout(changedTimer); changedTimer = null; const mine = ++changedGeneration;
    if (!held) setBusy(true);
    try { const r = await request('changed', draft()); if (mine === changedGeneration) applyChanged(r); } finally { if (!held) setBusy(false); }
  }
  return askDxgiFirst(action);
}
function showPlan() { $('planCard').open = true; navigate('help','planCard'); }
function setFieldValue(f, value) {
  if (f.map) value = f.map.get(profile);
  if (f.type === 'hotkey') { f.input.value = value ?? ''; showHotkey(f); f.element.classList.remove('invalid'); return; }
  if (f.type === 'toggle') f.input.checked = value; else if (f.type === 'list') f.input.value = (value || []).join('\n'); else f.input.value = value ?? '';
  if (f.range) { f.range.value = value; paintRange(f.range); } f.element.classList.remove('invalid'); f.input.setAttribute('aria-invalid','false'); f.error && (f.error.hidden = true);
  syncSegment(f); if (f.listSummary) renderListSummary(f);
}
function sync(next) {
  state = next; if (next.version) $('appVersion').textContent = next.version.split('-')[0]; profile = clone(next.profile); dcs = next.dcs ?? ''; options = next.options ?? ''; plan = next.plan; invalid.clear();
  rememberProvider(profile);
  if (profile.frameGen !== 'Off') lastFrameGen = profile.frameGen;
  renderHrtfOptions(); // the select must hold the profile's set before it takes its value
  fields.forEach(f => setFieldValue(f, f.path === 'dcs' ? dcs : f.path === 'options' ? options : profile[f.path]));
  followFlight(); forgetEdits();
  // The first reply is the draft already on disk (or the applied profile); later replies are saved when they differ.
  if (savedDraftJson === null) savedDraftJson = JSON.stringify(draft()); else saveDraftSoon();
  $('openSboys').disabled = !next.sboysReady;
  $('statusDot').classList.remove('error'); $('status').textContent = next.status + (next.foveaChanged ? ' ' + next.foveaChanged : '');
  renderDiagnostics(); renderOriginals(); updateControls(); renderPage(); boostChanged();
}
/** A provider forced by DLSS or the Sboys route is not a choice: the remembered provider stays as it is. */
function rememberProvider(p) { if (p.quadViews === 'PimaxNative' || (p.quadViews === 'QuadViewsFoveated' && nativeAllowed(p))) lastProvider = p.quadViews; }
/** The open page's panels that follow the draft (also after Import, Rescan and other replies). */
function renderPage() {
  if (page === 'engine') renderEngine();
  if (['far',...PUPIL_TABS].includes(page)) { renderPerceptionNotes(); renderPupil(); }
  if (page === 'audio') renderAudio();
  if (page === 'help') renderGuide();
  if (page === 'flight') { renderTrouble(); renderFlightChanges(); }
  if (page === 'presets') renderPresetExtras();
}
// ---- Features: what the checklist turns on, and what follows from it -------------------------------------------
// The <uses-rules> regions are pure twins of C# rules (VrProfile.Uses*, ProfileValidation.ResolveFeatures); the C# tests
// run them in Node over a table of profiles and compare ("UI rules match C#"). Keep them free of DOM and app state.
// <uses-rules>
/** Foveated Super Resolution runs only in stereo: with Quad Views it would redo DCS's DLSS of the focus views instead of
 *  DLSS 5 building on it, so Quad Views turns it off (resolveFeatures) and hides it. */
const foveatedSr = p => Boolean(p.foveatedDlss) && p.quadViews === 'None';
// The DLSS row stands for any DLSS processing: DLSS 5 neural rendering or, in stereo, Foveated Super Resolution on its own.
const featureState = p => ({engine:Boolean(p.engineOptimizations), boost:Boolean(p.cpuBoost), quad:p.quadViews !== 'None', dlss:Boolean(p.neuralRendering || foveatedSr(p)), framegen:p.frameGen !== 'Off'});
/** Pimax native Quad Views exists only on the Pimax route and cannot host the focus adapter DLSS 5 needs. */
const nativeAllowed = p => p.runtime === 'Pimax' && !p.neuralRendering;
/** Cheeky without Quad Views (stereo): it clamps the focus and periphery ratios to at least 0.2. */
const stereoCheeky = p => Boolean(p.neuralRendering || p.foveatedDlss) && p.quadViews === 'None';
const CHEEKY_MIN = .2;
/** Settles combinations that cannot run, so a draft is always deployable as far as the features go. */
function resolveFeatures(p) {
  // Optimizations only keeps the VR settings for the next VR flight; they do not run (C# VrProfile.ForLaunch).
  // Foveated Super Resolution is for stereo only (same rule as ProfileValidation.ResolveFeatures).
  if (p.quadViews !== 'None') p.foveatedDlss = false;
  const cheeky = p.neuralRendering || p.foveatedDlss;
  // Pimax native Quad Views exists only in Pimax Play, and it cannot host the focus adapter that DLSS 5 needs.
  if (p.quadViews === 'PimaxNative' && (p.runtime !== 'Pimax' || cheeky)) p.quadViews = 'QuadViewsFoveated';
  // Virtual Desktop has no Pimax Play: its route uses its own focus values. A Quest 3 has no eye tracking either: a fixed focus.
  // The other two routes without Pimax Play are marks: a SteamVR headset of its own, and a Quest over Meta's Link.
  if (p.steamVrHeadset && p.runtime !== 'SboysSteamVr') p.steamVrHeadset = false;
  if (p.metaLink && p.runtime !== 'VirtualDesktop') p.metaLink = false;
  if (p.questPro && (p.runtime !== 'VirtualDesktop' || p.metaLink)) p.questPro = false;
  if (p.runtime === 'VirtualDesktop' && !p.questPro && !p.metaLink) p.gaze = 'Fixed';
  if (p.runtime === 'VirtualDesktop' || p.steamVrHeadset) p.foveaSource = 'Profile';
  // With Quad Views, Cheeky always runs on the focus views through the adapter.
  p.quadFocusAdapter = Boolean(cheeky && p.quadViews === 'QuadViewsFoveated');
  return p;
}
// </uses-rules>
function setFeature(p, key, on) {
  if (key === 'quad') p.quadViews = on ? (p.quadViews !== 'None' ? p.quadViews : lastProvider) : 'None';
  // Checking it turns DLSS 5 on unless Foveated Super Resolution already runs; unchecking turns both off.
  if (key === 'dlss') { if (!on) { p.neuralRendering = false; p.foveatedDlss = false; } else if (!p.neuralRendering && !p.foveatedDlss) p.neuralRendering = true; }
  // Without an NVIDIA RTX card, frame generation starts as FidelityFX (it runs on any graphics card).
  if (key === 'framegen') p.frameGen = on ? (p.frameGen !== 'Off' ? p.frameGen : state?.gpu?.nvidiaRtx === false && lastFrameGen === 'Nvidia' ? 'FidelityFx' : lastFrameGen) : 'Off';
  if (key === 'boost') p.cpuBoost = on;
  if (key === 'engine') p.engineOptimizations = on;
  return resolveFeatures(p);
}
/** The headset routes: the name shown, the profile id prefix and the headset software. */
const ROUTES = {Pimax:{name:'Pimax',id:'pimax',software:'Pimax Play'}, SboysSteamVr:{name:'Sboys',id:'sboys',software:'SteamVR'}, VirtualDesktop:{name:'Quest 3 VD',id:'vd',software:'Virtual Desktop'}, QuestPro:{name:'Quest Pro VD',id:'vdpro',software:'Virtual Desktop'}, SteamVr:{name:'SteamVR',id:'steamvr',software:'SteamVR'}, MetaLink:{name:'Quest Link',id:'link',software:'Meta Horizon Link'}};
// <uses-rules>
/** A streamed Quest, through Virtual Desktop or over Meta's own Link: Quest refresh rates, no Pimax Play. */
const vdRoute = p => p.runtime === 'VirtualDesktop';
/** The two routes that are a mark on another one (C# VrProfile.OnMetaLink, OnSteamVrHeadset). */
const metaLinkRoute = p => Boolean(vdRoute(p) && p.metaLink), steamVrHeadsetRoute = p => Boolean(p.runtime === 'SboysSteamVr' && p.steamVrHeadset);
/** No Pimax headset, so none of its software (C# !VrProfile.OnPimaxHeadset). */
const noPimax = p => vdRoute(p) || steamVrHeadsetRoute(p);
// </uses-rules>
/** The entry of the headset menu a profile's route is: Virtual Desktop has two headsets, a Quest 3 and a Quest Pro. */
const headsetOf = p => metaLinkRoute(p) ? 'MetaLink' : steamVrHeadsetRoute(p) ? 'SteamVr' : vdRoute(p) && p.questPro ? 'QuestPro' : p.runtime;
const routeOf = p => ROUTES[headsetOf(p)] || ROUTES.Pimax;
/** A Quest 3 has no eye tracking; a Quest Pro has (C# VrProfile.HeadsetWithoutGaze). Over Link and on another SteamVR
 *  headset the pilot chooses: it depends on the headset. */
// <uses-rules>
const noEyes = p => vdRoute(p) && !p.questPro && !p.metaLink, NO_EYES = 'Quest 3 has no eye tracking.';
// </uses-rules>
/** The headset menu: [route, name, line, tag]. Optimizations only leaves DCS's VR settings, the runtime and the headset alone. */
const HEADSETS = [['Pimax','Pimax headset','Connected through Pimax Play'],['SboysSteamVr','Pimax through SteamVR','Needs the Sboys driver'],['VirtualDesktop','Meta Quest 3','Streamed with Virtual Desktop'],['QuestPro','Meta Quest Pro','Virtual Desktop, with eye tracking'],['MetaLink','Meta Quest (Link)','Link cable or Air Link','Experimental'],['SteamVr','SteamVR headset','Bigscreen Beyond, Index, Vive, PS VR2, Reverb G2 (Oasis)','Experimental'],['Desktop','Optimizations only','Any headset or monitor. DCS keeps its own VR settings.']];
const routeName = p => HEADSETS.find(h => h[0] === (p.desktop ? 'Desktop' : headsetOf(p)))?.[1] ?? 'Pimax headset';
// <uses-rules>
/** Quest 3 starting focus values, the same as C# HeadsetRoute.WithQuest3Focus (fixed focus 0.55 × 0.75, periphery 0.40). */
const QUEST3_FOCUS = {foveaSource:'Profile', gaze:'Fixed', foveaWidth:.55, foveaHeight:.75, peripheralScale:.4, quadFocusScale:1, quadEdgeBlend:.2};
/** Quest 3 refresh rates in Virtual Desktop, the only ones the VD route accepts (C# ProfileValidation.Quest3RefreshHz); its slider snaps to them. */
const QUEST3_REFRESH = [72, 80, 90, 120];
/** The Quest 3 rate nearest to hz (144 becomes 120). */
const questRefresh = (hz, rates = QUEST3_REFRESH) => rates.reduce((best, r) => Math.abs(r - hz) < Math.abs(best - hz) ? r : best);
/** The same for a Quest Pro (C# HeadsetRoute.WithQuestProFocus, ProfileValidation.QuestProRefreshHz): the focus follows the eyes, 90 Hz at most. */
const QUESTPRO_FOCUS = {foveaSource:'Profile', gaze:'EyeTracked', foveaWidth:.5, foveaHeight:.5, peripheralScale:.4, quadFocusScale:1, quadEdgeBlend:.2};
const QUESTPRO_REFRESH = [72, 80, 90];
const questRates = p => p.questPro ? QUESTPRO_REFRESH : QUEST3_REFRESH;
/** The starting focus values of each route without Pimax Play (C# HeadsetRoute.WithQuest3Focus, WithQuestProFocus, WithMetaLinkFocus, WithSteamVrHeadsetFocus). */
const ROUTE_FOCUS = {VirtualDesktop:QUEST3_FOCUS, QuestPro:QUESTPRO_FOCUS, MetaLink:QUEST3_FOCUS, SteamVr:QUEST3_FOCUS};
/** The runtime each headset menu entry is saved with; its marks say the rest. */
const ROUTE_RUNTIME = {QuestPro:'VirtualDesktop', MetaLink:'VirtualDesktop', SteamVr:'SboysSteamVr'};
// </uses-rules>
/** The focus values (and refresh rate) a profile had before it switched to a headset without Pimax Play, so going back to a Pimax gives them back (this session only). */
// A session value, not keyed by the profile object: every reply replaces that object (audit 2026-12-13). A preset load
// or an import clears it.
let preVdFocus = null;
/** Switches the headset route. A headset without Pimax Play starts from its route's own focus values (a Quest also from the nearest Quest
 *  refresh rate); going back to a Pimax gives back the focus the profile had before. A profile that started without Pimax Play follows it
 *  then, with eye tracking on the Pimax route only (on Sboys it depends on the Sboys version: Read settings from this PC finds it). Every
 *  other setting is kept. */
function switchRoute(p, target) {
  if (target === headsetOf(p)) return;
  const leaving = noPimax(p), focus = ROUTE_FOCUS[target], runtime = ROUTE_RUNTIME[target] ?? target;
  // Between two headsets without Pimax Play the focus from before them stays the one to give back.
  if (focus && !leaving) preVdFocus = (Object.fromEntries([...Object.keys(QUEST3_FOCUS), 'headsetRefreshHz'].map(k => [k, p[k]])));
  // The profile's own runtime file belongs to one runtime: kept only between Virtual Desktop's two headsets.
  if (!(runtime === 'VirtualDesktop' && vdRoute(p) && target !== 'MetaLink' && !metaLinkRoute(p))) p.runtimeManifestPath = null;
  p.runtime = runtime; p.questPro = target === 'QuestPro'; p.metaLink = target === 'MetaLink'; p.steamVrHeadset = target === 'SteamVr';
  if (focus) Object.assign(p, focus, vdRoute(p) ? {headsetRefreshHz: questRefresh(p.headsetRefreshHz, questRates(p))} : {});
  else if (leaving) {
    const before = preVdFocus; preVdFocus = null;
    Object.assign(p, before || (target === 'Pimax' ? {foveaSource:'PimaxPlay', gaze:'EyeTracked'} : {foveaSource:'PimaxPlay'}));
  }
}
/** Profile name and id follow the route and the features, e.g. "Pimax · Quad Views + DLSS 5 + Frame generation + CPU Boost". */
function deriveIdentity(p) {
  if (p.desktop) return {id:'desktop-optimizations',name:'Optimizations only'};  const route = routeOf(p).name, parts = [];
  if (p.quadViews === 'PimaxNative') parts.push(['nativeqv','Pimax Quad Views']); else if (p.quadViews !== 'None') parts.push(['qv','Quad Views']);
  if (p.neuralRendering) parts.push(['dlss5','DLSS 5']); else if (foveatedSr(p)) parts.push(['fdlss','Foveated Super Resolution']);
  if (p.frameGen !== 'Off') parts.push(['fg','Frame generation']);
  if (p.cpuBoost) parts.push(['boost','CPU Boost']);
  if (p.engineOptimizations) parts.push(['opt','Engine Optimizations']);
  return {id:routeOf(p).id+'-'+(parts.length ? parts.map(x => x[0]).join('-') : 'original'), name:route+' · '+(parts.length ? parts.map(x => x[1]).join(' + ') : 'Original rendering')};
}
/** A copy of a profile with the route, focus movement and features chosen (used by the checklist and guided setup). */
function withFeatures(source, {route, features, gaze}) {
  const p = clone(source);
  if (route === 'Desktop') p.desktop = true;
  else if (route) { p.desktop = false; switchRoute(p, route); }
  if (gaze) p.gaze = gaze;
  for (const [key] of FEATURES) setFeature(p, key, Boolean(features[key]));
  return Object.assign(p, deriveIdentity(p));
}
const pimaxSource = p => quad(p) && p.foveaSource === 'PimaxPlay';
/** "30% × 30% of the view": a focus size as the page states it (PimaxFovea.FocusShort). */
const focusShare = (w, h) => `${Math.round(w*100)}% × ${Math.round(h*100)}% of the view`;
/** Pimax's Quad View level has no values this version can use (Quad View Off, or an unknown level): a known preset has (converted.preset). */
const pimaxUnreadable = pimax => Boolean(pimax?.preset && !pimax.converted?.preset);
/** The focus values that reach the provider: converted from Pimax Play when the profile follows it. */
function effectiveFovea(p) {
  // Quad View Off or an unknown level has no values: the profile's own are written then. A Pimax preset has its measured ones.
  const c = state?.pimax?.found && !pimaxUnreadable(state.pimax) ? state.pimax.converted : null;
  // A Pimax preset has two focus sizes: with eye tracking, and without (PimaxConversion.For): Focus movement picks.
  const fixed = Boolean(c && p.gaze === 'Fixed' && c.fixedWidth > 0 && c.fixedHeight > 0);
  if (pimaxSource(p) && c) return {w:fixed ? c.fixedWidth : c.width,h:fixed ? c.fixedHeight : c.height,focus:c.focusScale,periphery:c.peripheralScale,blend:c.transition ? p.quadEdgeBlend : 0,offset:c.verticalOffset || 0,side:c.sideOffset || 0,right:c.rightSideOffset ?? null,pimax:true};
  // What is written: bundled Quad Views caps each axis at 0.9; stereo Cheeky uses at least 0.2. The vertical offset is
  // Quad Views' own (up is positive, the view is 2 high) and one of the profile's own values; Pimax Play has its own.
  const cap = quad(p) ? .9 : 1, low = stereoCheeky(p) ? CHEEKY_MIN : 0, fit = v => Math.max(low, Math.min(cap, v));
  return {w:fit(p.foveaWidth),h:fit(p.foveaHeight),focus:p.quadFocusScale,periphery:foveatedSr(p) ? p.foveatedDlssPeripheralScale : Math.max(low,p.peripheralScale),blend:p.quadEdgeBlend,offset:quad(p) ? Math.max(-.5, Math.min(.5, Number(p.quadVerticalOffset) || 0)) : 0,
    // The horizontal offset moves a fixed focus sideways, mirrored per eye (positive outward): the preview shows the left eye.
    side:quad(p) && p.gaze === 'Fixed' ? Math.max(-.5, Math.min(.5, Number(p.quadHorizontalOffset) || 0)) : 0,pimax:false};
}
/** Where the focus area sits, in percent of the view, like PimaxFovea.Place: "11.5% toward the nose and 3% below the point you look at"; '' when centred. */
function focusPlace(e, gaze) {
  const percent = v => num(Math.abs(v)*50)+'%', side = v => v === 0 ? 'centered' : percent(v)+(v < 0 ? ' toward the nose' : ' outward'), from = gaze === 'Fixed' ? 'the middle of the view' : 'the point you look at';
  const two = e.right !== null && e.right !== undefined, across = two ? `${side(e.side)} in the left eye and ${side(e.right)} in the right eye` : e.side ? side(e.side) : '';
  const height = e.offset ? percent(e.offset)+(e.offset < 0 ? ' below ' : ' above ')+from : '';
  return !across ? height : !height ? (two ? across : across+' from '+from) : across+(two ? ', ' : ' and ')+height;
}
/** The focus size in use, when it is far larger than usual: {w, h, area, tracked}, else null. Pimax's own presets use up to
 *  13% of the view with eye tracking and 21% with a fixed focus, the Quest 3's starting values 41%. Bundled Quad Views
 *  only: the size Pimax's own renders with tracked eyes is not known (docs/INTERFACE.md), and your own layer sets its own. */
const LARGE_FOCUS = {tracked:.36, fixed:.5};
function largeFocus(p) {
  if (!p || p.desktop || !quad(p) || p.quadViewsLayerDirectory) return null;
  const size = effectiveFovea(p);
  const tracked = p.gaze === 'EyeTracked', area = size.w*size.h;
  return area > LARGE_FOCUS[tracked ? 'tracked' : 'fixed'] + 1e-9 ? {w:size.w, h:size.h, area, tracked} : null;
}
/** The largest area the pilot chose to keep, with eye tracking and without: no notice again up to that size. */
function keptFocus() { try { const kept = JSON.parse(localStorage.getItem('largeFocusKept') ?? '{}'); return kept && typeof kept === 'object' ? kept : {}; } catch { return {}; } }
function largeFocusNotice(p) { const f = largeFocus(p); return f && f.area > (Number(keptFocus()[f.tracked ? 'tracked' : 'fixed']) || 0) + .005 ? f : null; }
function keepLargeFocus() {
  const f = largeFocus(profile); if (!f) return;
  try { localStorage.setItem('largeFocusKept', JSON.stringify({...keptFocus(), [f.tracked ? 'tracked' : 'fixed']:f.area})); } catch { }
  updateControls(); renderPage();
}
/** The refresh rate in use: the headset's own when the profile follows it, null while that is not known (no frame limit is
 *  then derived, HeadsetRefresh.Resolve); the profile's when it is set by hand, as always with Virtual Desktop and with a
 *  SteamVR that has no rate set. */
const followsHeadset = (p, st = state) => p.refreshFromHeadset && !vdRoute(p) && (p.runtime === 'Pimax' || Boolean(st?.headsetRefresh));
const refreshHz = (p, st = state) => followsHeadset(p, st) ? st?.headsetRefresh?.hz ?? null : p.headsetRefreshHz;
const PRIORITY = {Normal:'normal priority',AboveNormal:'above-normal priority',High:'high priority'};
// <uses-rules>
/** The Engine facts the backend sends (ControlService.EngineFacts: one rule for the launch and the page): the draft's
 *  (state.engine, cleared on every edit until the next reply), the applied profile's (state.appliedEngine), or another
 *  profile's asked with loadEngineFacts (the guided setup's preview); null before a reply. */
const engineFacts = p => !p ? null : p === profile ? state?.engine ?? null : p === state?.appliedDraft ? state?.appliedEngine ?? null : otherEngineFacts.get(JSON.stringify(p)) ?? null;
/** Engine Optimizations run in DCS with this profile (VrProfile.EngineRuns): on with a part on. */
const engineRuns = p => Boolean(p?.engineOptimizations) && (engineFacts(p)?.runs ?? true);
const otherEngineFacts = new Map();
/** Asks the backend for the facts of a profile that is neither the draft nor the applied one (cached by content). */
async function loadEngineFacts(p) {
  const key = JSON.stringify(p);
  if (!otherEngineFacts.has(key)) { const facts = await request('engineFacts',{profile:p}); if (otherEngineFacts.size >= 50) otherEngineFacts.clear(); otherEngineFacts.set(key, facts); }
  return otherEngineFacts.get(key);
}
/** Low-power frame pacing is AMD-only (MONITORX): editable on an AMD CPU (or one not known), or while it is on, so it can be switched off (state.gpu.amdCpu false: another CPU). */
const amdCpu = () => state?.gpu?.amdCpu !== false;
const lowPowerPacerEditable = p => amdCpu() || Boolean(p.engineCpuOptLowPowerPacer);
/** The Home line of Engine Optimizations: what runs, from the page's parts and the backend's facts. */
function engineSummary(p) {
  if (!p.engineOptimizations) return 'DCS as shipped';
  // The terrain prefetch fix counts as one more part when it skips repeats (Observe only counts calls).
  const n = ENGINE_PARTS.filter(k => p[k]).length + (p.boostPrefetch === 'Skip' ? 1 : 0), total = ENGINE_PARTS.length + 1;
  // The GPU savings (their own fold on the Engine page) only when some are on.
  const gpu = GPU_SAVINGS.filter(k => p[k]).length;
  // No part on (the backend's VrProfile.EngineNothingToRun, GitHub #34): DCS is launched as with Engine Optimizations off.
  if (engineFacts(p)?.nothingToRun) return 'No part is on, so nothing runs';
  const parts = n === total ? 'All parts on' : n ? `${n} of ${total} parts on` : 'No CPU part on';
  return parts + (gpu ? `, ${gpu} GPU saving${gpu > 1 ? 's' : ''}` : '');
}
/** The Home line of "Quad Views off": what the planner does (DeploymentPlanner.OwnQuadViewsOff, GitHub #65), from the backend's ownQuadViews facts. */
function quadOffSummary(p) {
  const own = state?.ownQuadViews; if (own?.vectorXr) return "VectorXR's Quadviews runs"; if (own?.off && own.turbo) return 'Normal stereo: Turbo is on in your own Quad Views (see Checks)'; return own?.off ? 'Normal stereo rendering' : own?.installed ? 'Your own Quad Views stays on' : p.runtime === 'Pimax' ? "Pimax's own Quad Views runs if it is on in Pimax Play" : own?.installed === false ? 'Normal stereo rendering' : 'Your own Quad Views, if installed, stays as it is';
}
// </uses-rules>
function featureSummary(key, p) {
  // Home shows each feature's switch, so the line says what it does, not again whether it is on.
  if (key === 'engine') {
    return engineSummary(p);
  }
  if (key === 'quad') {
    // The planner's own rule, from the backend (DeploymentPlanner.OwnQuadViewsOff, GitHub #65): with any layer of ours the
    // pilot's own Quad Views is turned off for DCS; without, it stays, and is named when Windows has one registered.
    // Off with a layer of ours also sets DCS's quad views option off, so Pimax's own quad views cannot run either; without,
    // DCS's option stays as the pilot has it and Pimax Play decides on the Pimax route.
    if (p.quadViews === 'None') return quadOffSummary(p);
    if (p.quadViews === 'PimaxNative') return "Pimax's own · " + (state?.pimax?.found ? 'Pimax ' + state.pimax.short : "uses Pimax Play's settings");
    const gaze = p.gaze === 'EyeTracked' ? 'Follows your eyes' : 'Fixed focus';
    if (p.quadViewsLayerDirectory) return 'Your own Quad Views layer · ' + gaze.toLowerCase();
    // The focus size; the resolutions and Pimax Play's units are on the Quad Views page.
    const setHere = `focus ${whole(PIMAX.quickFromShare(p.foveaWidth))}% × ${whole(PIMAX.quickFromShare(p.foveaHeight))}%`;
    if (pimaxSource(p)) { const e = effectiveFovea(p);
      return `${gaze} · ` + (state?.pimax?.found ? (pimaxUnreadable(state.pimax) ? (state.pimax.quadViewsOff ? `Pimax Play's Quad View is off, set here: ` : `Pimax Play's level can't be read, set here: `) + setHere : (state.pimax.preset ? `Pimax ${state.pimax.presetName} · focus ${Math.round(e.w*100)}% × ${Math.round(e.h*100)}%` : `focus ${Math.round(e.w*100)}% × ${Math.round(e.h*100)}% from Pimax Play`)) : 'Pimax Play not found, set here: ' + setHere); }
    return `${gaze} · ${setHere}`;
  }
  if (key === 'dlss') {
    if (!p.neuralRendering) return foveatedSr(p) ? 'Foveated Super Resolution on · DLSS 5 off' : usesAnyDlssImprovement(p) ? 'DLSS 5 off · DLSS improvements on' : 'Original image';
    const area = p.quadFocusAdapter ? (p.neuralFocusArea < 100 ? `Central ${p.neuralFocusArea}% of the focus area` : 'Whole focus area') : 'Whole view';
    // A missing runtime file is the note under it.
    return [area, p.neuralStyle, foveatedSr(p) ? 'Foveated Super Resolution' : null].filter(Boolean).join(' · ');
  }
  if (key === 'framegen') {
    if (p.frameGen === 'Off') return 'Rendered frames only';
    const adaptive = usesAdaptiveCadence(p), factor = startsNative(p) ? 'Native' : adaptive ? 'Only when needed' : p.frameGenFactor === 0 ? '2× or 3×' : `Always ${p.frameGenFactor}×`;
    return `${factor} · ${p.frameGen === 'Nvidia' ? 'NVIDIA' : 'FidelityFX'}${usesFoveatedFg(p) ? ' · foveated' : ''}${refreshHz(p) ? ` · DCS renders ${adaptive ? 'up to ' : ''}${Number((refreshHz(p)/capDivider(p)).toFixed(1))} FPS` : ''}`;
  }
  // The flight helpers on the same page run with or without CPU Boost.
  const vr = !p.desktop;
  const helpers = [p.freeVram ? 'video memory freed' : null, vr && !noPimax(p) && p.pauseTobiiDesktop ? 'desktop Tobii paused' : null, vr && p.smallDcsWindow ? 'small DCS window' : null, usesLowMemoryFg(p) ? 'low-memory frame generation' : null, usesMenuHangarUnload(p) ? 'menu hangar unloaded' : null, vr && p.lowerMonitor ? `monitor at ${p.flightDisplayWidth}×${p.flightDisplayHeight}` : null];
  if (!p.cpuBoost) return ['Windows runs DCS as usual', ...helpers].filter(Boolean).join(' · ');
  const apps = p.boostMoveBackgroundApps ? (p.boostBackgroundApps || []).length : 0;
  return ['DCS at ' + (PRIORITY[p.boostDcsPriority] || p.boostDcsPriority), apps ? `${apps} app${apps > 1 ? 's' : ''} moved aside` : null, ...helpers].filter(Boolean).join(' · ');
}
/** Short notes under a feature, only when they matter: [kind, text, field to reveal, link label]. */
function featureNotes(p) {
  const notes = {engine:[],boost:[],quad:[],dlss:[],framegen:[]}, cheeky = p.neuralRendering || p.foveatedDlss;
  // Only when the provider the user picked (Pimax native) was replaced.
  if (p.quadViews === 'QuadViewsFoveated' && lastProvider === 'PimaxNative' && !nativeAllowed(p))
    notes.quad.push(['info',cheeky && p.runtime === 'Pimax' ? 'Pimax native does not run with DLSS 5.' : 'Pimax native needs Pimax Play.']);
  if (p.quadViews === 'QuadViewsFoveated' && cheeky && p.quadViewsLayerDirectory) notes.quad.push(['needs','DLSS 5 needs the bundled Quad Views.','quadViewsLayerDirectory','Open']);
  if (pimaxSource(p) && state?.pimax && !state.pimax.found) notes.quad.push(['needs','Pimax Play values not found.','foveaSource','Open']);
  { const large = largeFocusNotice(p); if (large) notes.quad.push(['needs',`Very large focus area: ${Math.round(large.w*100)}% × ${Math.round(large.h*100)}%.`,'foveaSource','Open','keepFocus']); }
  // The app keeps a verified copy of the runtime file, so it is asked for only when there is neither that copy nor a file of the profile's own.
  if (p.neuralRendering && !p.neuralRuntimePath && !state?.savedRuntime) notes.dlss.push(['needs','DLSS 5 file missing.','neuralRuntimePath','Select file']);
  if ((p.cpuBoost && p.boostElevated) || (p.pauseTobiiDesktop && !p.desktop && !noPimax(p))) notes.boost.push(['info','Asks for administrator rights (UAC) at launch.']);
  // A card with 16 GB or less (C# VramAdvice): the lighter choice, here and in Guided setup. Nothing on larger cards.
  const gb = state?.gpu?.lowVram && !p.desktop ? state.gpu.vramGb : null;
  // Short like every note here (the smoke keeps them within 40 characters); Checks says the rest.
  if (gb && p.neuralRendering) notes.dlss.push(['info',`${gb} GB card: DLSS 5 adds about 1.5 GB.`]);
  if (gb && p.frameGen !== 'Off') notes.framegen.push(foveatedFgCan(p) && !p.frameGenFoveated
    ? ['info',`${gb} GB card: Foveated FG can save VRAM.`,'frameGenFoveated','Open']
    : !usesFoveatedFg(p) && !p.frameGenLowMemory ? ['info',`${gb} GB card: Low-memory FG can help.`,'frameGenLowMemory','Open']
    : ['info',`${gb} GB card: may run short of memory.`]);
  // What is not in the flight of a DCS started without Launch DCS (the applied profile's parts).
  const missed = state?.launchNotice;
  if (missed) for (const key of ['quad','dlss','framegen']) if (missed.keys.includes(key)) notes[key].push(['info',key === 'quad' && missed.otherQuadViews ? missed.running ? 'Other Quad Views run in this flight.' : 'Other Quad Views ran in the last flight.'
    : missed.running ? 'Not active in this flight.' : 'Not active in the last flight.']);
  return notes;
}
/** A DCS started without Launch DCS (C# LaunchNotice): said on Home, in the rows of its parts and in DLSS 5 on the focus area. */
const launchNoticeHtml = n => `<b>${escape(n.text)}</b><p>${escape(n.todo)}</p>`;
function renderLaunchNotice() {
  const n = state?.launchNotice, box = $('launchNotice'), html = n ? launchNoticeHtml(n) : '';
  box.hidden = !n; if (box.innerHTML !== html) box.innerHTML = html;
}
function noteHtml([kind,text,path,action,keep]) { return `<div class="feature-note ${kind}"><span>${escape(text)}</span>${path ? `<button class="link-button" data-reveal="${path}"${action === 'Select file' ? ' data-browse-after="1"' : ''}>${escape(action)}</button>` : ''}${keep ? '<button type="button" class="link-button" data-keep-focus>Keep this size</button>' : ''}</div>`; }
/** Home's rows, the presets and the facts beside the open tab. */
function renderFeatures() { if (!profile) return; renderHomeRows(); renderPresets(); renderInfo(); }
/** Back to the applied profile's settings, exactly as Launch DCS would use them. */
function resetToApplied() {
  if (busy || !state?.appliedDraft) return;
  profile = clone(state.appliedDraft); invalid.clear(); rememberProvider(profile);
  // The DCS install and options.lua the applied profile was written to.
  if (state.appliedDcs) dcs = state.appliedDcs; if (state.appliedOptions) options = state.appliedOptions;
  fields.forEach(f => { if (f.path === 'dcs') setFieldValue(f, dcs); else if (f.path === 'options') setFieldValue(f, options); });
  // The installed settings are no preset's edit: the active preset is left as it was and is no longer active (saved now,
  // with detach, so the preset menu follows at once).
  const preset = state.presets?.active; draftDetach = preset || null;
  showProfile(); change(); boostChanged(); flushDraft().catch(() => {});
  say('Back to the settings of the last launch.'+(preset ? ` Preset ${preset} is unchanged.` : ''));
}
function change() {
  // The draft's Engine facts belong to the draft as it was: none until the reply to this edit (applyChanged).
  if (state) state.engine = null;
  resolveFeatures(profile);
  // Pimax native comes back once nothing forces the bundled provider any more (DLSS off, Pimax route again).
  if (profile.quadViews === 'QuadViewsFoveated' && lastProvider === 'PimaxNative' && nativeAllowed(profile) && !profile.quadViewsLayerDirectory) profile.quadViews = 'PimaxNative';
  Object.assign(profile, deriveIdentity(profile));
  if (profile.frameGen !== 'Off') lastFrameGen = profile.frameGen;
  rememberEdit(); showProfile(FEATURE_FIELDS);
  plan = null; $('statusDot').classList.remove('error');
  if (state) { state.readiness = null; renderEdits(); }
  $('status').textContent = 'Launch DCS applies the changes.';
  sendChangedSoon(); updateControls(); saveDraftSoon(); renderPage(); liveSoon();
}
/** "What happens at launch" depends only on the Boost settings and the route: refreshed for those edits, not every edit. */
function boostChanged() { if (page === 'boost' || page === 'helpers') refreshBoostPlan(); }
// Fields the checklist and the route switch can change; other fields only change through their own input.
const FEATURE_FIELDS = ['quadViews','neuralRendering','foveatedDlss','frameGen','cpuBoost','engineOptimizations','pauseTobiiDesktop','runtimeManifestPath'];
/** Shows profile values in the fields (all, or only `paths`), never overwriting an entry the user is correcting. */
function showProfile(paths) {
  fields.forEach(f => { if (f.path === 'dcs' || f.path === 'options' || invalid.has(f.path) || (paths && !paths.includes(f.path))) return; setFieldValue(f, profile[f.path]); });
}
// ---- Settings: rows built from the catalogue (catalog.js) --------------------------------------------------------
const UI = window.UI;
const fieldOf = path => fields.find(f => f.path === path);
/** A setting's name, wherever a text mentions it. */
const nameOf = path => UI.settings[path]?.name ?? DLSS_PART_LIST.find(x => x.json === path)?.label ?? path;
/** The tab a group is on. */
const tabOf = group => UI.sections.flatMap(s => s.tabs).find(tab => UI.tabGroups(tab).includes(group)) ?? null;
// More always stays on the line of the lead's last word, never alone on a line (.setting-help>p::after).
const moreButton = id => `<button type="button" class="more-toggle" aria-expanded="false" aria-controls="${id}">More</button>`;
/** Compare: a setting's pictures with it off and on (catalog `compare`), loaded when the dialog opens. */
const compareButton = (path, title) => `<button type="button" class="compare-open" data-compare="${path}" aria-label="Compare: ${title}">Compare</button>`;
function openCompare(path) {
  $('compareDialog').classList.remove('introduction'); $('compareTitle').textContent = UI.settings[path].name; comparePictures(path);
  $('compareDialog').showModal(); $('compareRange').focus();
}
function comparePictures(path) {
  const {name, compare} = UI.settings[path]; $('compareNote').textContent = `${compare.note} Both pictures are brightened alike.`;
  for (const side of ['off','on']) { const img = $('compare-'+side); img.src = `compare/${compare.pictures}-${side}.webp`; img.alt = `${name} ${side}`; }
  slideCompare(50);
}
/** The new feature of this version (catalog `introduction`), in the Compare dialog: what it does, its pictures, its settings and the rest of the notes. */
function openIntroduction() {
  const {group, lead, bug, pictures, where} = UI.introduction, dialog = $('compareDialog'); dialog.classList.add('introduction');
  $('compareTitle').textContent = UI.groups[group].name; $('introLead').textContent = lead; $('introBug').textContent = bug ?? ''; $('introWhere').textContent = where;
  $('introPictures').innerHTML = pictures.map(([label, path], i) => `<button type="button" data-intro="${path}" aria-pressed="${i === 0}">${label}</button>`).join('');
  comparePictures(pictures[0][1]); dialog.showModal(); $('introDone').focus();
}
function slideCompare(at) { const r = $('compareRange'); r.value = at; r.setAttribute('aria-valuetext',`${100-at}% on`); $('compareStage').style.setProperty('--at',at+'%'); }
/** Every More button is named with its own text plus the title it belongs to, so a screen reader says "More Smoothness
 *  buffer" rather than only "More". */
function nameMoreButtons() {
  document.querySelectorAll('.more-toggle:not([aria-labelledby])').forEach(b => {
    const id = b.getAttribute('aria-controls'), title = b.closest('.setting')?.querySelector('.setting-label') || b.closest('.block')?.querySelector('h2,h3'); if (!id || !title) return;
    if (!title.id) title.id = id+'-title'; b.id = id+'-toggle'; b.setAttribute('aria-labelledby',`${b.id} ${title.id}`);
  });
}
/** A value of a setting in words: "On", "Eye tracked", "0.5×", "3 programs". p: the profile it is taken from. */
function valueText(f, p) {
  const v = f.map ? f.map.get(p) : p?.[f.prop];
  if (f.type === 'toggle') return v ? 'On' : 'Off';
  if (f.type === 'select') { const o = [...f.input.options].find(x => x.value === String(v ?? '')); return o ? o.textContent.split(' · ')[0] : String(v ?? '—'); }
  if (f.type === 'number') return v == null ? '—' : num(v)+(!f.unit ? '' : f.unit === 'ratio' ? '×' : ['°','%','×'].includes(f.unit) ? f.unit : ' '+f.unit);
  if (f.type === 'list') return (v || []).length+((v || []).length === 1 ? ' program' : ' programs');
  if (f.type === 'hotkey') return hotkeyText(v, HOTKEYS[f.path].fallback);
  return v ? String(v).split(/[\\/]/).pop() : 'Empty';
}
/** A select with 2 to 4 choices drawn as a segmented radio group. The select stays the field's input and its only source
 *  of truth; the buttons follow it (syncSegment). */
function segmented(f) {
  const select = f.input, path = f.path, label = f.element.querySelector(`label[for="${select.id}"]`);
  select.classList.add('seg-native'); select.tabIndex = -1; select.setAttribute('aria-hidden','true');
  label.removeAttribute('for'); f.element.classList.add('has-seg');
  const group = document.createElement('div'); group.className = 'segmented'; group.id = 'seg-'+path; group.setAttribute('role','radiogroup');
  // A choice that cannot be picked now says why in a line under the group (a disabled button cannot take focus for its tooltip).
  const note = document.createElement('span'); note.className = 'seg-note'; note.id = 'segnote-'+path; note.hidden = true;
  group.setAttribute('aria-labelledby','label-'+path); group.setAttribute('aria-describedby',((select.getAttribute('aria-describedby') || '')+' '+note.id).trim());
  const buttons = f.choices.map(([value,text,line]) => {
    const b = document.createElement('button'); b.type = 'button'; b.setAttribute('role','radio'); b.dataset.value = value; b.textContent = text; if (line) b.title = line; return b;
  });
  group.append(...buttons); select.after(group); group.after(note); f.segments = {group,buttons,note};
  const choose = b => { if (!b || b.disabled) return; if (select.value !== b.dataset.value) { select.value = b.dataset.value; select.dispatchEvent(new Event('change',{bubbles:true})); } syncSegment(f); };
  group.addEventListener('click',e => choose(e.target.closest('button')));
  group.addEventListener('keydown',e => {
    const enabled = buttons.filter(b => !b.disabled && !b.hidden); if (!enabled.length) return;
    const at = Math.max(0, enabled.indexOf(e.target.closest('button'))), n = enabled.length;
    const next = {ArrowLeft:at-1,ArrowUp:at-1,ArrowRight:at+1,ArrowDown:at+1,Home:0,End:n-1}[e.key]; if (next === undefined) return;
    e.preventDefault(); const target = enabled[(next+n)%n]; choose(target); target.focus();
  });
  syncSegment(f); return f;
}
function syncSegment(f) {
  renderMeaning(f);
  if (f.picker) { const o = f.input.selectedOptions[0], text = o?.textContent ?? ''; if (f.picker.firstElementChild.textContent !== text) f.picker.firstElementChild.textContent = text; f.picker.title = text; f.picker.disabled = f.input.disabled; }
  if (!f.segments) return; const {group,buttons} = f.segments, select = f.input;
  buttons.forEach((b,i) => { const o = select.options[i]; b.setAttribute('aria-checked',String(o.value === select.value)); b.disabled = select.disabled || o.disabled; b.hidden = o.hidden; });
  const stop = buttons.find(b => b.getAttribute('aria-checked') === 'true' && !b.disabled) || buttons.find(b => !b.disabled);
  buttons.forEach(b => b.tabIndex = b === stop ? 0 : -1); group.setAttribute('aria-disabled',String(select.disabled));
  // While the setting itself can change, a choice that cannot be picked shows the reason its option text gives ("· not with DLSS 5").
  const why = select.disabled ? [] : buttons.filter((b,i) => b.disabled && select.options[i].textContent.includes(' · ')).map((b) => `${b.textContent}: ${select.options[buttons.indexOf(b)].textContent.split(' · ').slice(1).join(' · ')}.`);
  const text = why.join(' '); if (f.segments.note.textContent !== text) f.segments.note.textContent = text; f.segments.note.hidden = !text;
}
/** What the chosen value does, under the setting: "Fix: Deeper blacks. Recommended." */
function renderMeaning(f) {
  const line = f.type === 'select' && $('mean-'+f.path); if (!line) return;
  const c = f.choices.find(x => String(x[0]) === f.input.value), does = c && (profile?.quadViews === 'PimaxNative' && UI.settings[f.path]?.withPimaxNative?.[c[0]] || c[2]), text = c ? [does, c[3] ? c[3]+'.' : ''].filter(Boolean).join(' ') : '';
  const key = text && c[1]+'|'+text; line.hidden = !text; if (line.dataset.text === key) return;
  line.dataset.text = key; line.innerHTML = !text ? '' : does ? `<b>${escape(c[1])}:</b> ${escape(text)}` : c[1] === 'Default' ? '' : escape(text);
  line.hidden = !line.innerHTML;
}
/** A list field's one-line summary ("None", or "N programs: a, b, c +K") above its folded textarea. */
function renderListSummary(f) {
  const items = f.input.value.split(/[\n,;]/).map(s => s.trim()).filter(Boolean), n = items.length;
  f.listSummary.querySelector('.list-summary-text').textContent = !n ? 'None' : `${n} program${n === 1 ? '' : 's'}: ${items.slice(0,3).join(', ')}${n > 3 ? ' +'+(n-3) : ''}`;
}
function openList(f, open) {
  f.input.hidden = !open; f.listSummary.setAttribute('aria-expanded',String(open)); f.listSummary.querySelector('.list-summary-action').textContent = open ? 'Done' : 'Edit';
  if (open) f.input.focus({preventScroll:true});
}
/** One setting. Its texts and choices come from the catalogue; `values` is a number's [min, max, step].
 *  `map` shows a profile value in other units ({get(profile), set(profile,value)}); the profile keeps its own value until edited.
 *  `why` says what makes a greyed-out setting editable: a text, [text, path of a setting to open], or a function of the profile. */
function field(path,type,values = null,condition = null,unit = '',hide = null,map = null,why = null) {
  const part = DLSS_PART_LIST.find(x => x.json === path);
  const info = UI.settings[path] ?? {name:part.label, lead:part.help, more:part.live ? '' : 'Applies at the next mission.'}, place = UI.groupOf[path];
  const {name:title, lead = '', more:detail = '', choices = null} = info, element = document.createElement('div');
  element.className = `setting is-${type}`; element.id = 'setting-'+path;
  const id = 'input-'+path, facts = [info.gain, info.for && 'For '+info.for, info.cost].filter(Boolean).join(' · ');
  const described = 'help-'+path+(detail ? ' more-'+path : '')+(facts ? ' facts-'+path : '')+(choices ? ' mean-'+path : '')+' why-'+path;
  const text = `<div class="setting-text"><div class="setting-title"><label class="setting-label" id="label-${path}" for="${id}">${title}</label><span class="live-tag" id="live-${path}" hidden></span>${detail && !lead ? moreButton('more-'+path) : ''}</div>`
    + `<div class="setting-help"${lead ? '' : ' hidden'}><p id="help-${path}">${lead}</p>${detail && lead ? moreButton('more-'+path) : ''}${info.compare ? compareButton(path,title) : ''}</div>${detail ? `<p class="setting-more" id="more-${path}" hidden>${detail}</p>` : ''}`
    + (choices ? `<p class="mean" id="mean-${path}" hidden></p>` : '')+(facts ? `<p class="facts" id="facts-${path}">${facts}</p>` : '')+`<span class="why" id="why-${path}" hidden></span><p class="was" id="was-${path}" hidden></p></div>`;
  const control = {
    toggle: () => `<input id="${id}" class="switch" type="checkbox" role="switch" aria-describedby="${described}">`,
    select: () => `<select id="${id}" aria-describedby="${described}">${choices.map(([v,t]) => `<option value="${v}">${t}</option>`).join('')}</select>`,
    number: () => `<div class="setting-number"><input id="range-${path}" type="range" min="${values[0]}" max="${values[1]}" step="${values[2]}" aria-label="${title}, slider"><input id="${id}" class="number-input" type="text" inputmode="decimal" autocomplete="off" spellcheck="false" min="${values[0]}" max="${values[1]}" aria-describedby="${described} error-${path}"><span class="number-unit">${unit === 'ratio' ? '×' : unit}</span></div><span id="error-${path}" class="input-error" hidden></span>`,
    path: () => `<div class="path-row"><input id="${id}" type="text" spellcheck="false" aria-describedby="${described}"><button class="button secondary" id="browse-${path}" aria-label="Browse: ${title}">Browse</button></div>`,
    // A list starts folded into a one-line summary; Edit opens the textarea.
    list: () => `<button type="button" class="list-summary" id="listsum-${path}" aria-expanded="false" aria-controls="${id}" aria-labelledby="label-${path} listsum-${path}"><span class="list-summary-text"></span><span class="list-summary-action">Edit</span></button><textarea id="${id}" class="list-input" rows="5" spellcheck="false" aria-describedby="${described}" hidden></textarea>`,
    hotkey: () => `<div class="hotkey-row"><div class="hotkey-line"><button type="button" id="${id}" class="hotkey-capture" aria-labelledby="label-${path} ${id}" aria-describedby="${described} keynote-${path}"></button><button type="button" id="default-${path}" class="button quiet hotkey-default" hidden>Default</button></div><span id="keynote-${path}" class="hotkey-note" role="status"></span></div>`
  }[type]();
  element.innerHTML = text + `<div class="setting-control">${control}</div>`;
  $((place.level === 'main' ? 'rows-' : place.level+'-')+place.group).append(element);
  const input = $(id), range = $('range-'+path), error = $('error-'+path);
  const f = {path,prop:map?.prop ?? path,title,description:lead,detail,type,values,choices,condition,unit,element,input,range,error,hide,map,why,whyElement:$('why-'+path),group:place.group,level:place.level,page:tabOf(place.group)}; fields.push(f);
  if (type === 'hotkey') captureHotkey(f);
  if (type === 'list') { element.classList.add('has-list'); f.listSummary = $('listsum-'+path); f.listSummary.addEventListener('click',() => openList(f, f.input.hidden)); }
  input.addEventListener(type === 'toggle' || type === 'select' || type === 'hotkey' ? 'change' : 'input', () => {
    let value = type === 'toggle' ? input.checked : input.value;
    if (type === 'number') {
      // "0,5" (a decimal comma, typed on many European keyboards and number pads) reads as 0.5.
      // A whole-number step (the slider's) takes whole numbers only: the profile stores some of these as integers.
      const n = Number(String(value).trim().replace(',', '.')), whole = Number.isInteger(values[2]), quest = path === 'headsetRefreshHz' && vdRoute(profile),
        valid = String(value).trim() !== '' && Number.isFinite(n) && n >= values[0] && n <= values[1] && (!whole || Number.isInteger(n)) && (!quest || questRates(profile).includes(n));
      element.classList.toggle('invalid',!valid); input.setAttribute('aria-invalid',String(!valid)); error.hidden = valid;
      if (!valid) { invalid.add(path); error.textContent = quest ? (profile.questPro ? 'Quest Pro: 72, 80 or 90 Hz.' : metaLinkRoute(profile) ? 'Link: 72, 80, 90 or 120 Hz.' : 'Quest 3: 72, 80, 90 or 120 Hz.') : `Enter a ${whole ? 'whole number' : 'value'} from ${values[0]} to ${values[1]}.`; change(); return; }
      invalid.delete(path); value = n; range.value = n; paintRange(range);
    } else if (type === 'select' && typeof choices[0][0] === 'number') value = Number(value);
    else if (type === 'list') value = value.split(/[\n,;]/).map(s => s.trim()).filter(Boolean);
    if (path === 'dcs') dcs = value; else if (path === 'options') options = value; else if (map) map.set(profile,value); else profile[path] = type === 'path' ? empty(value) : value;
    syncSegment(f); if (f.listSummary) renderListSummary(f);
    // Another field showing the same profile value (in other units) follows the edit.
    fields.forEach(o => { if (o !== f && o.prop === f.prop && !invalid.has(o.path)) setFieldValue(o, profile[o.path]); });
    // Only a provider the user selects is remembered (for turning Quad Views back on, or after DLSS is turned off).
    if (path === 'quadViews' && value !== 'None') lastProvider = value;
    change(); if (f.page === 'boost' || f.page === 'helpers') boostChanged();
  });
  // On the Quest 3 VD route the refresh slider snaps to the Quest 3 rates.
  if (range) range.addEventListener('input',() => { if (path === 'headsetRefreshHz' && vdRoute(profile)) range.value = questRefresh(Number(range.value), questRates(profile)); input.value = range.value; input.dispatchEvent(new Event('input',{bubbles:true})); });
  if (type === 'path') $('browse-'+path).addEventListener('click',async () => {
    if (busy) return; setBusy(true);
    try {
      const result = await request('browse',{target:path}); if (!result.path) return;
      // The DLSS 5 runtime is verified and kept as the app's copy; the profile then uses that copy (an empty path).
      if (path === 'neuralRuntimePath') { const saved = await saveRuntime(result.path); input.value = ''; input.dispatchEvent(new Event('input',{bubbles:true})); $('status').textContent = saved.message; }
      else { input.value = result.path; input.dispatchEvent(new Event('input',{bubbles:true})); }
    }
    catch(error) { showError(error); } finally { setBusy(false); updateControls(); }
  });
  // Few short choices are buttons side by side; many, long or found at run time (monitor modes, ear profiles) open as a list.
  if (type === 'select') (choices.length <= 4 && choices.map(c => c[1]).join('').length <= 32 && !['flightDisplayMode','binauralHrtf'].includes(path) ? segmented : picker)(f);
  return f;
}
/** The rows of every group in the catalogue's order, with its subheadings, and each Advanced box's summary. */
function placeFields() {
  const order = f => UI.groupOf[f.path].order;
  fields.sort((a,b) => Object.keys(UI.groups).indexOf(a.group) - Object.keys(UI.groups).indexOf(b.group) || ['main','adv','dev'].indexOf(a.level) - ['main','adv','dev'].indexOf(b.level) || order(a) - order(b));
  let under = null;
  fields.forEach(f => {
    const head = UI.groups[f.group].heads?.[f.path], box = f.element.parentElement;
    if (under?.parentElement !== box) under = null;
    if (head) { under = document.createElement('h3'); under.className = 'rows-head'; under.textContent = head; box.append(under); }
    box.append(f.element); f.head = under;
  });
}
/** The section and tab frames, and each group's boxes: rows-<group>, adv-<group> and dev-<group>. What index.html holds
 *  for a tab (data-after) goes to the end of it, what belongs above a group's rows (data-before) in front of them. */
function buildSections() {
  for (const s of UI.sections.filter(x => x.tabs.length)) {
    const page = document.createElement('section'); page.id = 'page-'+s.id; page.className = 'page'; page.hidden = true; page.setAttribute('aria-labelledby','pageTitle');
    page.innerHTML = (s.tabs.length > 1 ? `<div class="tabs" role="tablist" aria-label="${s.name}">${s.tabs.map(tab => `<button type="button" role="tab" id="tab-${tab}" data-tab="${tab}" aria-controls="panel-${tab}"><span class="tab-dot" aria-hidden="true"></span>${UI.groups[tab].name}</button>`).join('')}</div>` : '')
      + s.tabs.map(tab => `<div class="tab-panel" id="panel-${tab}"${s.tabs.length > 1 ? ` role="tabpanel" aria-labelledby="tab-${tab}"` : ''} hidden><aside class="info" id="info-${tab}"></aside><div class="tab-body">${UI.tabGroups(tab).map((g,i) => groupHtml(g, i > 0)).join('')}</div></div>`).join('');
    $('pages').append(page);
  }
  document.querySelectorAll('[data-after]').forEach(e => $('panel-'+e.dataset.after).querySelector('.tab-body').append(e));
  document.querySelectorAll('[data-before]').forEach(e => $('rows-'+e.dataset.before).before(e));
}
function groupHtml(id, titled) {
  const g = UI.groups[id];
  return `<section class="group" id="group-${id}"${titled ? ` aria-labelledby="groupTitle-${id}"` : ''}>${titled ? `<h2 id="groupTitle-${id}">${g.name}</h2>` : ''}<p class="group-line">${g.line}</p><p class="why group-why" hidden></p><div class="rows" id="rows-${id}"></div>`
    + (g.adv.length || g.dev.length ? `<details class="advanced" id="more-${id}"><summary><b>Advanced</b><small id="moreSummary-${id}"></small></summary><div class="rows" id="adv-${id}"></div><div class="rows" id="dev-${id}" data-dev="1"></div></details>` : '')+'</section>';
}
// ---- In-flight keys: recorded from the keyboard as "virtual-key:modifiers" (Ctrl 1, Alt 2, Shift 4) -----------------
// Profiles of earlier versions hold one of the labels the old menu offered; they keep working (NeuralHotkeys.cs).
// <uses-rules>
const LEGACY_KEYS = {'Off':[0,0],'Ctrl+Shift+F12':[123,5],'Alt+Shift+F12':[123,6],'Ctrl+Alt+Shift+F10':[121,7],'Ctrl+Alt+Shift+F12':[123,7],'Ctrl+Alt+Shift+Home':[36,7],'Ctrl+Alt+Shift+End':[35,7],'Ctrl+Alt+Shift+Insert':[45,7]};
const KEY_NAMES = {8:'Backspace',9:'Tab',13:'Enter',19:'Pause',20:'Caps Lock',27:'Esc',32:'Space',33:'Page Up',34:'Page Down',35:'End',36:'Home',37:'Left',38:'Up',39:'Right',40:'Down',44:'Print Screen',45:'Insert',46:'Delete',106:'Num *',107:'Num +',109:'Num -',110:'Num .',111:'Num /',144:'Num Lock',145:'Scroll Lock',186:';',187:'=',188:',',189:'-',190:'.',191:'/',192:'`',219:'[',220:'\\',221:']',222:"'",226:'\\ (102nd key)'};
function parseKey(value) {
  if (value == null) return null;
  const legacy = Object.keys(LEGACY_KEYS).find(k => k.toLowerCase() === String(value).trim().toLowerCase()); if (legacy) return LEGACY_KEYS[legacy];
  const m = /^(\d{1,3}):([0-7])$/.exec(String(value).trim()); if (!m) return null;
  const vk = Number(m[1]), mods = Number(m[2]); return vk <= 254 && (vk || !mods) ? [vk,mods] : null;
}
/** A joystick button, "joy:VVVV:PPPP:B" (NeuralHotkeys.TryParseJoystick): [vendor, product, button], else null. */
function parseJoy(value) {
  const m = /^joy:([0-9a-f]{4}):([0-9a-f]{4}):(\d{1,2})$/i.exec(String(value ?? '').trim()); if (!m) return null;
  const button = Number(m[3]); return button >= 1 && button <= 32 ? [parseInt(m[1],16), parseInt(m[2],16), button] : null;
}
/** A key or a joystick button is set (NeuralHotkeys.Bound). */
const keyBound = (value, fallback) => Boolean(parseJoy(value ?? fallback) || parseKey(value ?? fallback)?.[0]);
// </uses-rules>
const keyName = vk => vk >= 0x70 && vk <= 0x87 ? 'F'+(vk-0x6F) : (vk >= 48 && vk <= 57) || (vk >= 65 && vk <= 90) ? String.fromCharCode(vk) : vk >= 96 && vk <= 105 ? 'Num '+(vk-96) : KEY_NAMES[vk] || 'Key '+vk;
const modifierNames = mods => [mods & 1 ? 'Ctrl' : null, mods & 2 ? 'Alt' : null, mods & 4 ? 'Shift' : null].filter(Boolean);
const keyLabel = k => !k || !k[0] ? 'Off' : [...modifierNames(k[1]), keyName(k[0])].join('+');
const keyCode = k => k[0]+':'+k[1];
/** The label of a stored key or joystick button ("Joystick button 5"), with the field's default when it is unset. */
const hex4 = n => n.toString(16).toUpperCase().padStart(4,'0');
const joyCode = j => `joy:${hex4(j[0])}:${hex4(j[1])}:${j[2]}`;
const hotkeyText = (value, fallback) => (j => j ? 'Joystick button '+j[2] : keyLabel(parseKey(value ?? fallback) ?? parseKey(fallback)))(parseJoy(value ?? fallback));
/** The same key or button (NeuralHotkeys.Same). */
const sameKey = (a, b) => { const ja = parseJoy(a), jb = parseJoy(b); if (ja || jb) return Boolean(ja && jb && joyCode(ja) === joyCode(jb)); const ka = parseKey(a), kb = parseKey(b); return Boolean(ka && kb && ka[0] && keyCode(ka) === keyCode(kb)); };
const worksAlone = vk => (vk >= 0x70 && vk <= 0x87) || [19,145,45,36,35,33,34].includes(vk);
/** Why a key cannot be used, as NeuralHotkeys.Problem says it; null when it can. */
function keyProblem([vk,mods]) {
  if (!vk) return null;
  if ([16,17,18,20,91,92,93].includes(vk) || (vk >= 160 && vk <= 165)) return 'Hold Ctrl, Alt or Shift together with another key.';
  if (vk === 229) return 'This key has no usable key code. Choose another key.';
  if (['115:2','9:2','27:1','27:2','27:5','32:2','46:3'].includes(vk+':'+mods)) return keyLabel([vk,mods])+' is used by Windows.';
  if (!mods && !worksAlone(vk)) return keyLabel([vk,mods])+' needs Ctrl, Alt or Shift. F-keys, Pause, Scroll Lock, Insert, Home, End, Page Up and Page Down also work alone.';
  return null;
}
const HOTKEYS = {
  neuralToggleKey:{others:['diagnosticOverlayKey','engineToggleKey','pupilShiftToggleKey','depthBoostToggleKey','farDepthToggleKey','colorModeKey'],used:p => p.neuralRendering,name:'DLSS 5',fallback:'Ctrl+Shift+F12'},
  diagnosticOverlayKey:{others:['neuralToggleKey','engineToggleKey','pupilShiftToggleKey','depthBoostToggleKey','farDepthToggleKey','colorModeKey'],used:p => headsetPanelWanted(p),name:'headset panel',fallback:'Alt+Shift+F12'},
  engineToggleKey:{others:['neuralToggleKey','diagnosticOverlayKey','pupilShiftToggleKey','depthBoostToggleKey','farDepthToggleKey','colorModeKey'],used:p => engineRuns(p),name:'Engine Optimizations',fallback:'122:6'},
  pupilShiftToggleKey:{others:['neuralToggleKey','diagnosticOverlayKey','engineToggleKey','depthBoostToggleKey','farDepthToggleKey','colorModeKey'],used:p => usesPupilShift(p),name:'Pupil shift',fallback:'121:5'},
  depthBoostToggleKey:{others:['neuralToggleKey','diagnosticOverlayKey','engineToggleKey','pupilShiftToggleKey','farDepthToggleKey','colorModeKey'],used:p => usesDepthBoost(p),name:'Depth boost',fallback:'121:6'},
  farDepthToggleKey:{others:['neuralToggleKey','diagnosticOverlayKey','engineToggleKey','pupilShiftToggleKey','depthBoostToggleKey','colorModeKey'],used:p => usesFarDepth(p),name:'Far depth',fallback:'119:6'},
  colorModeKey:{others:['neuralToggleKey','diagnosticOverlayKey','engineToggleKey','pupilShiftToggleKey','depthBoostToggleKey','farDepthToggleKey'],used:p => !p.desktop,name:'Color mode',fallback:'Off'},
  // GitHub #68 and #71: cycles Native, Auto and 2× in flight; this key and the headset panel's also take a joystick button.
  frameGenModeKey:{others:['neuralToggleKey','diagnosticOverlayKey','engineToggleKey','pupilShiftToggleKey','depthBoostToggleKey','farDepthToggleKey','colorModeKey'],used:p => !p.desktop && p.frameGen !== 'Off',name:'frame generation',fallback:'Off',joystick:true},
  audioToggleKey:{others:['neuralToggleKey','diagnosticOverlayKey','engineToggleKey','pupilShiftToggleKey','depthBoostToggleKey','farDepthToggleKey','colorModeKey'],used:p => Boolean(p.binauralAudio),name:'3D audio',fallback:'117:6'}
};
// 3D audio's key is a key of its own for every other in-flight key too, and so is the frame generation key.
Object.keys(HOTKEYS).filter(k => k !== 'audioToggleKey').forEach(k => HOTKEYS[k].others.push('audioToggleKey'));
Object.keys(HOTKEYS).filter(k => k !== 'frameGenModeKey').forEach(k => HOTKEYS[k].others.push('frameGenModeKey'));
HOTKEYS.diagnosticOverlayKey.joystick = true;
/** Ctrl+Alt+F8 to F12 and Ctrl+Alt+Page Up/Down, with or without Shift, belong to the engine optimizations module itself. */
const engineReserved = ([vk,mods]) => (mods & 3) === 3 && ((vk >= 0x77 && vk <= 0x7B) || vk === 33 || vk === 34);
const isDcsDefault = k => Boolean(k && k[0] && state?.dcsDefaultKeys?.includes(keyCode(k)));
/** The recorded key, and a note when DCS binds it by default (it still works; DCS reacts too). */
function showHotkey(f, message, kind) {
  if (!f.input.classList.contains('capturing')) f.input.innerHTML = `<kbd>${escape(hotkeyText(f.input.value || null, HOTKEYS[f.path].fallback))}</kbd>`;
  const joy = parseJoy(f.input.value), k = parseKey(f.input.value), note = $('keynote-'+f.path), fallback = parseKey(HOTKEYS[f.path].fallback), reset = $('default-'+f.path);
  // Default shows only while the key differs from its default (an earlier version's spelling of the same key does not).
  if (reset) { reset.hidden = (!k && !joy) || (k && keyCode(k) === keyCode(fallback)) || f.input.classList.contains('capturing'); reset.disabled = f.input.disabled; reset.title = 'Back to '+keyLabel(fallback); }
  if (!message && isDcsDefault(k)) { message = `DCS also uses ${keyLabel(k)} by default.`; kind = 'warn'; }
  if (!message && joy) message = `Device ${hex4(joy[0])}:${hex4(joy[1])}. Works while DCS is in front.`;
  note.textContent = message || ''; note.className = 'hotkey-note' + (kind ? ' '+kind : '');
}
/** Click, then press the combination: Esc cancels, Backspace clears (Off). Keys used by Windows, keys without a
 *  modifier (other than F-keys and the like) and the other in-flight key are refused; a DCS default is accepted with a note. */
function captureHotkey(f) {
  const button = f.input, info = HOTKEYS[f.path];
  let joyTimer = null, joyHeld = null;
  const stop = message => { button.classList.remove('capturing'); button.removeAttribute('aria-pressed'); window.removeEventListener('keydown',onKey,true); window.removeEventListener('keyup',onUp,true); clearTimeout(joyTimer); joyTimer = null; showHotkey(f,message,message ? 'error' : null); };
  const prompt = mods => { button.innerHTML = `<kbd>${escape(mods ? modifierNames(mods).join('+')+'+…' : info.joystick ? 'Press keys or a button…' : 'Press keys…')}</kbd>`; };
  /** A joystick button pressed since capture began (GitHub #71): the buttons held at the start are ignored until released. */
  function pollJoysticks() {
    request('joystickButtons').then(devices => {
      if (!button.classList.contains('capturing')) return;
      // Keyed by the device (winmm id): two identical sticks share vendor and product (review 2026-12-13).
      const dev = d => (d.id ?? -1) >= 0 ? 'id'+d.id : hex4(d.vendor)+':'+hex4(d.product);
      const held = new Map((devices || []).map(d => [dev(d), d.buttons >>> 0]));
      if (joyHeld === null) joyHeld = held;
      else for (const d of devices || []) {
        const id = dev(d), before = joyHeld.get(id) ?? 0, pressed = (d.buttons >>> 0) & ~before;
        joyHeld.set(id, before & (d.buttons >>> 0));
        if (pressed) {
          const next = joyCode([d.vendor, d.product, 31 - Math.clz32(pressed & -pressed) + 1]);
          const taken = info.others.find(o => HOTKEYS[o].used(profile) && sameKey(profile[o] ?? HOTKEYS[o].fallback, next));
          if (taken) { showHotkey(f,`Joystick button ${parseJoy(next)[2]} is already the ${HOTKEYS[taken].name} key.`,'error'); prompt(0); break; }
          const changed = !sameKey(button.value, next);
          stop();
          if (changed) { button.value = next; button.dispatchEvent(new Event('change',{bubbles:true})); }
          showHotkey(f);
          return;
        }
      }
      joyTimer = setTimeout(pollJoysticks, 100);
    }).catch(() => { if (button.classList.contains('capturing')) joyTimer = setTimeout(pollJoysticks, 1000); });
  }
  function onUp(e) { e.preventDefault(); e.stopPropagation(); prompt((e.ctrlKey ? 1 : 0) | (e.altKey ? 2 : 0) | (e.shiftKey ? 4 : 0)); }
  function onKey(e) {
    e.preventDefault(); e.stopPropagation();
    const mods = (e.ctrlKey ? 1 : 0) | (e.altKey ? 2 : 0) | (e.shiftKey ? 4 : 0), vk = e.keyCode;
    if ([16,17,18].includes(vk)) { prompt(mods); return; }
    // The native parsers read virtual keys 1-254 with Ctrl, Alt and Shift only: the Windows key, IME and media keys
    // (no key code, 229 or 255) cannot be recorded.
    const refused = e.metaKey || vk === 91 || vk === 92 ? 'The Windows key cannot be part of an in-flight key.'
      : !vk || vk >= 255 || vk === 229 ? 'This key has no usable key code. Choose another key.' : null;
    if (refused) { showHotkey(f,refused,'error'); prompt(0); return; }
    if (vk === 27 && !mods) { stop(); return; }
    let next = [vk,mods];
    if ((vk === 8 || vk === 46) && !mods) next = [0,0];
    const problem = keyProblem(next);
    if (problem) { showHotkey(f,problem,'error'); prompt(0); return; }
    const taken = info.others.find(o => HOTKEYS[o].used(profile) && (k => k && keyCode(k) === keyCode(next))(parseKey(profile[o] ?? HOTKEYS[o].fallback)));
    if (next[0] && taken) { showHotkey(f,`${keyLabel(next)} is already the ${HOTKEYS[taken].name} key.`,'error'); prompt(0); return; }
    if (next[0] && engineReserved(next)) { showHotkey(f,`${keyLabel(next)} is reserved by Engine Optimizations.`,'error'); prompt(0); return; }
    const current = parseKey(button.value);
    stop();
    // The same combination keeps the profile's own spelling (an earlier version's label stays as it is).
    if (!current || keyCode(current) !== keyCode(next)) { button.value = next[0] ? keyCode(next) : 'Off'; button.dispatchEvent(new Event('change',{bubbles:true})); }
    showHotkey(f);
  }
  $('default-'+f.path).addEventListener('click',() => {
    if (busy || button.disabled) return;
    const next = parseKey(info.fallback), taken = next[0] && info.others.find(o => HOTKEYS[o].used(profile) && (k => k && keyCode(k) === keyCode(next))(parseKey(profile[o] ?? HOTKEYS[o].fallback)));
    if (taken) { showHotkey(f,`${keyLabel(next)} is already the ${HOTKEYS[taken].name} key.`,'error'); return; }
    button.value = info.fallback; button.dispatchEvent(new Event('change',{bubbles:true})); showHotkey(f);
  });
  button.addEventListener('click',() => {
    if (busy || button.disabled) return;
    if (button.classList.contains('capturing')) { stop(); return; }
    button.classList.add('capturing'); button.setAttribute('aria-pressed','true'); prompt(0); $('default-'+f.path).hidden = true;
    $('keynote-'+f.path).textContent = 'Esc cancels · Backspace clears'; $('keynote-'+f.path).className = 'hotkey-note';
    window.addEventListener('keydown',onKey,true); window.addEventListener('keyup',onUp,true);
    if (info.joystick) { joyHeld = null; pollJoysticks(); }
  });
  button.addEventListener('blur',() => { if (button.classList.contains('capturing')) stop(); });
}
// <uses-rules>
/** quad: the bundled Quad Views (VrProfile.UsesBundledQuadViews); a blank layer folder is no folder. */
/** The DLSS 5 file holds two models: version 310.9 does, 310.8 has one. A file the profile names itself has no version here. */
const neuralModels = p => Boolean(p.neuralRuntimePath) || /^310[.,]9[.,]/.test(state?.savedRuntime?.version ?? '');
const nr = p => p.neuralRendering, flow = p => p.frameGen === 'Nvidia', quad = p => p.quadViews === 'QuadViewsFoveated' && !String(p.quadViewsLayerDirectory ?? '').trim();
// Mirrors VrProfile.UsesSymbologyLayer. The file-only override affects only the helmet-only export.
const helmetSymbolsAvailable = p => !p.desktop && p.frameGen !== 'Off' && (p.frameGenHudSymbology || !p.frameGenHelmetSymbologyOff);
/** Frame generation only when needed (VrProfile.UsesAdaptiveCadence): Auto only; a pinned 2× or 3× always generates. */
const usesAdaptiveCadence = p => Boolean(p.frameGen !== 'Off' && !p.desktop && p.frameGenAdaptiveCadence && p.frameGenFactor === 0);
/** Generated frames Native (VrProfile.StartsNative): set up but paused until switched in flight. */
const startsNative = p => Boolean(p.frameGen !== 'Off' && !p.desktop && p.frameGenFactor === 1);
/** The refresh rate divided by this is what DCS should render (FramePacing.CapDivider). */
const capDivider = p => usesAdaptiveCadence(p) || startsNative(p) ? 1 : p.frameGen === 'Off' ? 1 : p.frameGenFactor === 3 ? 3 : 2;
/** The frame generation key works in this flight (VrProfile.UsesFrameGenModeKey); Match refresh then writes the full
 *  refresh rate (FramePacing.WrittenCapDivider). */
const usesFgModeKey = p => Boolean(p.frameGen !== 'Off' && !p.desktop && keyBound(p.frameGenModeKey, 'Off'));
const writtenCapDivider = p => usesFgModeKey(p) ? 1 : capDivider(p);
/** The headset panel is asked for: always with frame generation, else by its own switch. Its settings and its key can
 *  be edited then (no C# twin: it only decides which controls are greyed out). */
const headsetPanelWanted = p => Boolean(!p.desktop && (p.frameGen !== 'Off' || p.headsetPanel));
/** The headset panel can be shown in this flight (VrProfile.UsesHeadsetPanel): without frame generation OFXR is loaded
 *  for it only when its key is set or it is visible at start. */
const usesHeadsetPanel = p => Boolean(!p.desktop && (p.frameGen !== 'Off' || (p.headsetPanel && (p.diagnosticOverlayAtStart || keyBound(p.diagnosticOverlayKey, 'Alt+Shift+F12')))));
/** Periphery stability runs (VrProfile.UsesPeripheryStability) and Far depth runs (VrProfile.UsesFarDepth). */
const usesPeripheryStability = p => Boolean(p.peripheryStability && !p.desktop && quad(p));
/** Hide the focus edge's parts in its Fine-tune fold: [is on, can work in this profile] (as each row's enabled test; the
 *  glide row is hidden on the Quest 3 VD route). */
const HIDE_PARTS = [
  [p => p.quadGazeGlideMs > 0, p => quad(p) && p.gaze === 'EyeTracked' && !noEyes(p)], [p => p.quadEdgeMatch, p => effectiveFovea(p).blend > 0],
  [p => p.quadFocusFadeIn > 0, p => usesFoveatedFg(p)], [p => p.quadKeepHistoryOnSaccade, usesPeripheryStability],
  [p => p.quadBandMatch > 0, p => usesFoveatedFg(p)], [p => p.quadBandMatchColor, p => usesFoveatedFg(p) && p.quadBandMatch > 0]];
/** The focus can follow the head's angle, and does (VrProfile.SupportsHeadFocus, UsesHeadFocus). */
const headFocus = p => !p.desktop && (noEyes(p) || metaLinkRoute(p) || steamVrHeadsetRoute(p)) && quad(p) && p.gaze === 'Fixed';
const usesHeadFocus = p => Boolean(headFocus(p) && p.quadHeadFocus);
const usesFarDepth = p => Boolean(p.farDepth && !p.desktop && quad(p));
/** Even lights can run (any Quad Views provider: the engine module does it), and runs (VrProfile.UsesEvenLights). */
const evenLightsCan = p => !p.desktop && p.quadViews !== 'None';
const usesEvenLights = p => Boolean(evenLightsCan(p) && (p.evenLightsCity !== false || p.evenLightsStars !== false || p.evenLightsSun !== false));
/** The recorders can run on emulated command lists (a recorder is on), and do (VrProfile.UsesRecordersEmulatedLists). */
const emulatedListsCan = p => Boolean(p.engineOptimizations && (p.engineShadowRecorder || p.engineGBufferRecorder));
/** Multi-threading without driver support is on (VrProfile.RecordersEmulatedListsOn): the pilot's choice, or, left
 *  automatic (null), the app's automatic answer (state.gpu.autoEmulatedLists, EmulatedListsAutoOn: AMD-only or
 *  Intel-only graphics), falling back to AMD-only graphics when the bridge does not send it. */
const emulatedListsOn = p => p.engineRecordersEmulatedLists ?? Boolean(typeof state === 'object' && (state?.gpu?.autoEmulatedLists ?? state?.gpu?.amdOnly));
/** Leave out tiny terrain triangles can run (VrProfile.UsesComputeCull), and is on: the pilot's choice, or, left automatic (null),
 *  on a card with room for its 156 MB (VramAdvice.HasRoomForComputeCull). */
const computeCullCan = p => Boolean(p.engineOptimizations && p.engineStateFilter && !p.desktop && p.quadViews !== 'None');
const computeCullOn = p => { const gb = typeof state === 'object' ? state?.gpu?.vramGb : null; return p.engineComputeCull ?? Boolean(gb > 16 || gb === 16 && p.frameGen === 'Off' && !p.neuralRendering); };
const usesRecordersEmulatedLists = p => Boolean(emulatedListsOn(p) && emulatedListsCan(p));
// </uses-rules>
const coverageOwned = p => quad(p) || stereoCheeky(p);
const boost = p => p.cpuBoost;
// Monitor modes as "1920x1080@60" in the select; the profile keeps width, height and refresh.
const displayModeKey = p => `${p.flightDisplayWidth}x${p.flightDisplayHeight}@${p.flightDisplayRefresh}`;
const displayModeLabel = p => `${p.flightDisplayWidth}×${p.flightDisplayHeight} at ${p.flightDisplayRefresh} Hz`;
/** The monitor's own modes in the flight mode list, plus the profile's mode when the monitor does not report it. */
function fillDisplayModes(monitor) {
  const f = fields.find(x => x.path === 'flightDisplayMode'); if (!f || !profile) return;
  const modes = (monitor?.modes || []).map(m => ({flightDisplayWidth:m.width, flightDisplayHeight:m.height, flightDisplayRefresh:m.refresh}));
  const own = displayModeKey(profile), current = monitor ? `${monitor.current.width}x${monitor.current.height}@${monitor.current.refresh}` : null;
  const options = modes.map(m => [displayModeKey(m), displayModeLabel(m) + (displayModeKey(m) === current ? ' · current' : '')]);
  if (!options.some(([k]) => k === own)) options.unshift([own, displayModeLabel(profile) + (monitor ? ' · not reported by this monitor' : '')]);
  f.input.innerHTML = options.map(([v,t]) => `<option value="${v}">${escape(t)}</option>`).join('');
  setFieldValue(f, null);
}
/** Every setting's control: its type, range, when it can change and when it is hidden. Names and texts are in catalog.js. */
function buildFields() {
  field('quadViews', 'select');
  field('gaze', 'select', null, p => p.quadViews !== 'None' || stereoCheeky(p), '', noEyes);
  // The eye-tracking options (here, Eye-focus blur and G vision's Follow my eyes) are hidden on a Quest 3: no eye tracking.
  const tracked = p => quad(p) && p.gaze === 'EyeTracked';
  field('quadSaccadeLead', 'toggle', null, tracked, '', noEyes);
  field('quadSaccadeTail', 'toggle', null, p => tracked(p) && p.quadSaccadeLead, '', noEyes);
  field('quadGazeStabilize', 'toggle', null, tracked, '', noEyes);
  field('quadLostGazeEase', 'toggle', null, p => tracked(p), '', noEyes);
  // Turbo (GitHub #66): for every pilot, greyed out while frame generation is on (VrProfile.UsesQuadTurbo writes it only then).
  field('quadTurbo', 'toggle', null, p => quad(p) && p.frameGen === 'Off');
  field('quadViewsLayerDirectory', 'path', null, p => p.quadViews === 'QuadViewsFoveated');
  field('foveaSource', 'select', null, quad, '', noPimax);
  $('setting-foveaSource').append($('pimaxFovea'));
  // This profile's own focus with bundled Quad Views, edited like Pimax Play's Quick sliders and converted exactly as Pimax converts them.
  const ownFocusHidden = p => p.quadViews !== 'QuadViewsFoveated' || pimaxSource(p);
  field('quadFocusScale', 'number', FOCUS_RANGES.center, quad, '%', ownFocusHidden, {prop:'quadFocusScale',get:p => whole(PIMAX.centerFromDensity(p.quadFocusScale)),set:(p,v) => p.quadFocusScale = PIMAX.densityFromCenter(v)});
  field('pimaxPeripheral', 'number', FOCUS_RANGES.peripheral, quad, '%', ownFocusHidden, {prop:'peripheralScale',get:p => whole(PIMAX.peripheralPercent(p.peripheralScale)),set:(p,v) => p.peripheralScale = PIMAX.peripheryFromPercent(v)});
  field('pimaxHorizontalFov', 'number', FOCUS_RANGES.fov, quad, '%', ownFocusHidden, {prop:'foveaWidth',get:p => whole(PIMAX.quickFromShare(p.foveaWidth)),set:(p,v) => p.foveaWidth = PIMAX.shareFromQuick(v)});
  field('pimaxVerticalFov', 'number', FOCUS_RANGES.fov, quad, '%', ownFocusHidden, {prop:'foveaHeight',get:p => whole(PIMAX.quickFromShare(p.foveaHeight)),set:(p,v) => p.foveaHeight = PIMAX.shareFromQuick(v)});
  field('pimaxVerticalOffset', 'number', [-100,100,1], quad, '', ownFocusHidden, {prop:'quadVerticalOffset',get:p => whole(PIMAX.offsetFromStored(Number(p.quadVerticalOffset) || 0)),set:(p,v) => p.quadVerticalOffset = PIMAX.storedFromOffset(v)});
  field('pimaxHorizontalOffset', 'number', [-100,100,1], p => quad(p) && p.gaze === 'Fixed', '', ownFocusHidden, {prop:'quadHorizontalOffset',get:p => whole(PIMAX.offsetFromStored(Number(p.quadHorizontalOffset) || 0)),set:(p,v) => p.quadHorizontalOffset = PIMAX.storedFromOffset(v)});
  field('quadHideFocusEdge', 'toggle', null, quad);
  // Not only the bundled Quad Views: the engine module tells DCS's four views apart, whoever provides them.
  field('evenLightsCity', 'toggle', null, evenLightsCan); field('evenLightsStars', 'toggle', null, evenLightsCan); field('evenLightsSun', 'toggle', null, evenLightsCan);
  const hiding = p => quad(p) && p.quadHideFocusEdge;
  field('quadGazeGlideMs', 'number', [0,100,5], p => hiding(p) && tracked(p), 'ms', noEyes);
  field('quadEdgeMatch', 'toggle', null, p => hiding(p) && effectiveFovea(p).blend > 0);
  field('quadFocusFadeIn', 'number', [0,3,.5], p => hiding(p) && usesFoveatedFg(p), 'frames');
  field('quadKeepHistoryOnSaccade', 'toggle', null, p => hiding(p) && usesPeripheryStability(p));
  field('quadBandMatch', 'number', [0,1,.05], p => hiding(p) && usesFoveatedFg(p), 'ratio');
  field('quadBandMatchColor', 'toggle', null, p => hiding(p) && usesFoveatedFg(p) && p.quadBandMatch > 0);
  field('quadHeadFocus', 'toggle', null, headFocus, '', p => !headFocus(p));
  const hideHeadAngles = p => !headFocus(p) || !p.quadHeadFocus;
  field('quadHeadYawGain', 'number', [-1,1,.01], headFocus, '×', hideHeadAngles);
  field('quadHeadPitchGain', 'number', [-1,1,.01], headFocus, '×', hideHeadAngles);
  field('quadHeadYawDeadzone', 'number', [0,10,.5], headFocus, '°', hideHeadAngles);
  field('quadHeadPitchDeadzone', 'number', [0,10,.5], headFocus, '°', hideHeadAngles);
  field('quadEdgeBlend', 'number', [0,.5,.01], quad, 'ratio');
  field('quadRoundFocus', 'toggle', null, quad);
  field('quadSharpening', 'number', [0,1,.01], quad, 'ratio');
  field('quadPeripheryContrast', 'number', [0,1,.05], quad, 'ratio');
  field('quadSharpenTaper', 'toggle', null, quad);
  field('neuralRendering', 'toggle');
  field('neuralRuntimePath', 'path', null, nr);
  $('setting-neuralRuntimePath').append($('savedRuntime'));
  field('neuralModel', 'select', null, nr, '', p => !neuralModels(p));
  field('keepOtherDxgi', 'toggle', null, p => Boolean(p.neuralRendering || p.foveatedDlss));
  field('neuralFocusArea', 'select', null, p => nr(p) && p.quadViews === 'QuadViewsFoveated' && p.quadFocusAdapter);
  field('neuralWorkingScale', 'number', [.1,1,.01], nr, 'ratio');
  field('neuralIntensity', 'number', [0,1,.01], nr, 'ratio');
  field('neuralStyle', 'select', null, nr);
  field('quadNeuralEdgeFade', 'toggle', null, p => nr(p) && p.quadViews === 'QuadViewsFoveated' && p.quadFocusAdapter && p.neuralFocusArea >= 100 && effectiveFovea(p).blend > 0);
  // The focus preset: Cheeky's with its Quad Views focus adapter, else the engine module's per-view preset
  // (VrProfile.UsesFocusDlssPreset, on its own or with the periphery's). VR only.
  field('focusDlssPreset', 'select', null, p => ((nr(p) || p.foveatedDlss) && p.quadViews === 'QuadViewsFoveated' && p.quadFocusAdapter) || dlssViewPresetsCan(p) || p.focusDlssPreset !== 0, '', p => p.desktop);
  // The engine module's per-view preset (VrProfile.UsesPeripheryDlssPreset); ProfileValidation says what it still needs.
  field('peripheryDlssPreset', 'select', null, p => dlssViewPresetsCan(p) || p.peripheryDlssPreset !== 'Off', '', p => p.desktop);
  // One switch per part of C#'s DlssParts.All (the engine module's [DLSS] keys), named there.
  // When the canopy frame and aircraft trail fix runs (VrProfile.DlssEdgeRepairLight, only in low light by default): right
  // under that part, in the same list (a greyed-out run then says its reason once).
  // A part DCS takes only when it sets up its DLSS (auto exposure, a creation flag) says so in the visible line:
  // toggled in flight it changes nothing until the next mission load.
  DLSS_PART_LIST.forEach(x => field(x.json, 'toggle', null, usesDlssImprovements));
  field('dlssEdgeRepairLight', 'select', null, p => usesDlssPart(p,'dlssEdgeRepair'));
  field('foveatedDlss', 'toggle', null, null, '', p => p.quadViews !== 'None');
  // Its own presets and periphery (VrProfile.FoveatedDlss*: Cheeky's CenterPreset, PeripheralDlaaPreset and
  // PeripheralDlaaScale), shown only while it is on; the focus choices are the Quad Views focus preset's.
  const srOff = p => !foveatedSr(p);
  field('foveatedDlssCenterPreset', 'select', null, null, '', srOff);
  field('foveatedDlssPeripheryPreset', 'select', null, null, '', srOff);
  field('foveatedDlssPeripheralScale', 'number', [.2,1,.01], null, 'ratio', srOff);
  // Stereo Cheeky (DLSS 5 or Foveated Super Resolution without Quad Views) sizes its own focus as fractions of the view.
  const stereoHidden = p => p.quadViews !== 'None';
  field('foveaWidth', 'number', [.1,1,.01], coverageOwned, 'ratio', stereoHidden);
  field('foveaHeight', 'number', [.1,1,.01], coverageOwned, 'ratio', stereoHidden);
  field('neuralLocalTone', 'number', [0,2,.01], nr, '×');
  field('neuralLocalStructure', 'number', [0,2,.01], nr, '×');
  field('neuralSkinStructure', 'number', [0,2,.01], nr, '×');
  field('neuralColorStrength', 'number', [0,2,.01], nr, '×');
  field('neuralTransferStrength', 'number', [0,2,.01], nr, '×');
  field('neuralPaperWhiteScale', 'number', [.01,8,.01], nr, '×');
  field('neuralDepth', 'select', null, nr);
  field('neuralMotionScaleX', 'number', [-4,4,.01], nr, '×');
  field('neuralMotionScaleY', 'number', [-4,4,.01], nr, '×');
  field('frameGen', 'select');
  field('frameGenFactor', 'select', null, p => p.frameGen !== 'Off');
  field('frameGenAdaptiveCadence', 'toggle', null, p => p.frameGen !== 'Off' && (p.frameGenFactor === 0 || p.frameGenFactor === 1));
  // Right after Only when needed: it decides how much GPU the generated frames take. Greyed out until it can run, but
  // never while it is on (ProfileValidation's foveated-fg-needs says why), so it can be turned off.
  field('frameGenFoveated', 'toggle', null, p => p.frameGen !== 'Off' && (foveatedFgCan(p) || p.frameGenFoveated));
  field('frameGenPassThrough', 'select', null, p => usesAdaptiveCadence(p) || (startsNative(p) && p.frameGenAdaptiveCadence));
  field('frameGenDeepPipeline', 'toggle', null, p => p.frameGen !== 'Off');
  field('frameGenTripleDepthKeep', 'toggle', null, p => p.frameGen !== 'Off' && p.frameGenFactor === 3 && p.frameGenDeepPipeline && p.runtime !== 'SboysSteamVr');
  // A pacing feature with a measured win (R92: leaving the F10 map 40.5 instead of 52.3 ms), so with the pacing settings, not
  // in Diagnostics (options review 2026-12-02). Off by default until a flight decides the default. After the Smoothness
  // buffer, which pilots change more often.
  field('frameGenAsyncArm', 'toggle', null, p => p.frameGen !== 'Off');
  // Developer options only (pilot, 2026-12-05): in DCS the two eyes never overlapped on the GPU (0 of 11,120 pairs) and a
  // pair cost 0.09-0.29 ms more; the parallel-eyes-off profile update set saved trues to false. Shown whenever it is on
  // (REVIEW_R7 #8: a profile the update does not reach, e.g. a 0.7.4 profile imported with a newer date, can still turn
  // it off), hidden when off without Developer options.
  field('frameGenParallelEyes', 'toggle', null, p => p.frameGen !== 'Off', '', p => devHidden(p) && !p.frameGenParallelEyes);
  // frameGenPipelinedDeepHold has no control: it follows the Smoothness buffer (on with it, off without it) and stays in
  // the profile file only (ConfigurationWriters.Ofxr writes pipelined_deep_hold only with frameGenDeepPipeline).
  // frameGenLeaderLeadFixed (OFXR leader_lead_fixed, patch 0133) has no control either: off until a flight shows a gain.
  // frameGenHelmetSymbologyOff (GitHub #64) neither: the helmet symbology layer off, for a live A/B of its cost.
  // The custom limit right under the select that enables it; the refresh rate source before the value it replaces.
  field('fpsLimit', 'select');
  field('renderedFpsCap', 'number', [30,300,.5], p => p.fpsLimit === 'Custom', 'FPS');
  field('refreshFromHeadset', 'toggle', null, null, '', vdRoute);
  // Its help says which value is used while the rate is read from the headset (updateControls).
  field('headsetRefreshHz', 'number', [50,240,.5], p => !followsHeadset(p), 'Hz');
  field('frameGenHelmetSymbols', 'select', null, helmetSymbolsAvailable);
  field('frameGenHudSymbology', 'toggle', null, p => p.frameGen !== 'Off');
  field('smoothCursor', 'toggle', null, p => p.frameGen !== 'Off');
  // Generated-frame quality options (OFXR 0104), NVIDIA only, Developer options only: DLSS improvements removes the trails
  // they were for, so a pilot profile loads them off (VrProfile.ForPilots).
  const nvidia = p => p.frameGen === 'Nvidia', fineTuneHidden = p => devHidden(p) || p.frameGen === 'FidelityFx';
    field('frameGenSkyOcclusion', 'toggle', null, nvidia, '', fineTuneHidden);
    field('frameGenCover', 'toggle', null, nvidia, '', fineTuneHidden);
    field('frameGenHudGuard', 'toggle', null, nvidia, '', fineTuneHidden);
    field('frameGenEdgeChoice', 'toggle', null, nvidia, '', fineTuneHidden);
    field('frameGenMaskBand', 'toggle', null, nvidia, '', fineTuneHidden);
  // NVIDIA Optical Flow only: gone with FidelityFX, greyed out while frame generation is off.
  const fidelity = p => p.frameGen === 'FidelityFx';
  field('nvidiaFlowScale', 'select', null, flow, '', fidelity);
  field('flowPreset', 'select', null, flow, '', fidelity);
  // Offline it made the flow 4-17 % worse on dusk and night frames (fg-lowlight 2026-11-29): shown with Developer options, or while
  // on so it can be turned off (options review 2026-12-02); the profile keeps it either way.
  field('bidirectionalFlow', 'toggle', null, flow, '', p => fidelity(p) || !p.developerOptions && !p.bidirectionalFlow);
  field('showOverlay', 'toggle', null, p => p.frameGen !== 'Off');
  field('diagnosticRecorder', 'toggle', null, p => p.frameGen !== 'Off');
  field('diagnosticFrameRecords', 'toggle', null, p => p.frameGen !== 'Off' && p.diagnosticRecorder);
  field('boostDcsPriority', 'select', null, boost);
  // Pimax route only: BoostPlanner.VrRuntimeServices moves nothing on the SteamVR and Quest 3 VD routes (their compositors stay put).
  field('boostMoveVrRuntime', 'toggle', null, p => boost(p) && !p.desktop && p.runtime === 'Pimax', '', p => p.desktop);
  field('boostBackgroundApps', 'list', null, p => boost(p) && p.boostMoveBackgroundApps);
  const vram = p => p.freeVram;
  field('freeVramApps', 'list', null, vram);
  field('frameGenLowMemory', 'toggle', null, p => !p.desktop && p.frameGen !== 'Off' && !usesFoveatedFg(p), '', p => p.desktop);
  field('pauseTobiiDesktop', 'toggle', null, p => !p.desktop, '', p => p.desktop || noPimax(p));
  field('smallDcsWindow', 'toggle', null, p => !p.desktop, '', p => p.desktop);
  field('unloadMenuHangar', 'toggle', null, p => !p.desktop, '', p => p.desktop);
  field('lowerMonitor', 'toggle', null, p => !p.desktop, '', p => p.desktop);
  field('flightDisplayMode', 'select', null, p => p.lowerMonitor && !p.desktop, '', p => p.desktop, {prop:'flightDisplayMode',get:p => displayModeKey(p),set:(p,v) => { const [w,h,hz] = v.split(/[x@]/).map(Number); p.flightDisplayWidth = w; p.flightDisplayHeight = h; p.flightDisplayRefresh = hz; }});
  const engine = p => p.engineOptimizations;
  field('engineOptimizations', 'toggle');
  field('boostPrefetch', 'select', null, engine);
  // [Model] RecordersEmulatedLists, automatic: on for AMD-only or Intel-only graphics, off elsewhere (untested on NVIDIA without lists) until the pilot turns it on.
  // Shown only where it can matter (EngineOptimizations.ShowsEmulatedListsOption): an AMD-only PC or a module log with DriverCommandLists=0.
  // With driver command lists the module ignores it. Read when DCS starts, so not live.
  field('engineRecordersEmulatedLists', 'toggle', null, emulatedListsCan, '', emulatedListsHidden, {prop:'engineRecordersEmulatedLists',get:emulatedListsOn,set:(p,v) => p.engineRecordersEmulatedLists = v});
  field('engineComputeCull', 'toggle', null, computeCullCan, '', p => p.desktop, {prop:'engineComputeCull',get:computeCullOn,set:(p,v) => p.engineComputeCull = v});
  // AMD CPUs only (MONITORX): greyed out on another CPU, where it does nothing (state.gpu.amdCpu false; null: unknown).
  // A profile that has it on there (made on an AMD PC) can still switch it off; once off it is greyed out.
  // R127 live: no change (the same MWAITX idea as DcsQvCull's pacer). Shown with Developer options, or while on so it can
  // be turned off (options review 2026-12-02); the profile keeps it either way.
  field('engineCpuOptLowPowerPacer', 'toggle', null, lowPowerPacerEditable, '', p => !lowPowerPacerShown(p), null, 'AMD processors only.');
  field('engineCpuOptSoundCull', 'toggle', null, p => !p.binauralAudio, '', null, null, ['Not with 3D headphone audio.','binauralAudio']);
  field('engineShaderCompileWorkers', 'select', null, engine);
  field('engineTimerRefreshUs', 'number', [250,2000,50], p => engine(p) && (p.engineShaderTimeCache || p.engineTaskQueueClock), 'µs');
  field('engineDevPayloadPath', 'path', null, p => engine(p) && p.engineDevMode);
  field('engineDevIniPath', 'path', null, p => engine(p) && p.engineDevMode);
  field('dcs', 'path');
  field('options', 'path');
  // Pupil shift (native/pupil_shift): an OpenXR layer first in the chain; it needs the gaze of eye-tracked Quad Views.
  const pupil = p => p.pupilShift;
  field('eyeDistance', 'select', null, p => !p.desktop);
  field('eyeDistanceMm', 'number', [50,80,.5], p => !p.desktop && p.eyeDistance === 'Manual', 'mm');
  $('setting-eyeDistanceMm').after($('pupilIpd'));
  // Pupil shift and Depth boost follow the eyes: a Quest 3 has no eye tracking (fixed focus), so they are greyed out there.
  field('pupilShift', 'toggle', null, p => !noEyes(p));
  field('pupilShiftEyeRadiusMm', 'number', [5,15,.5], pupil, 'mm');
  field('pupilShiftVirtualImageM', 'number', [.5,5,.1], pupil, 'm');
  const stability = p => p.peripheryStability;
  field('peripheryStability', 'toggle');
  field('peripheryStabilityStrength', 'number', [0,1,.05], stability, 'ratio');
  // Depth boost (same layer, its own switch): the render IPD rises while you look far and returns in the cockpit.
  const depth = p => p.depthBoost, realistic = p => p.depthBoost && p.depthBoostMode !== 'Enhanced', enhanced = p => p.depthBoost && p.depthBoostMode === 'Enhanced';
  // Only the selected mode's strength and distances are shown, so the card never shows two Strength sliders.
  const enhancedMode = p => p.depthBoostMode === 'Enhanced';
  field('depthBoost', 'toggle', null, p => !noEyes(p));
  field('depthBoostMode', 'select', null, depth);
  field('depthBoostRealisticMax', 'number', [1,1.5,.05], realistic, '×', enhancedMode);
  field('depthBoostMax', 'number', [1,2,.05], enhanced, '×', p => !enhancedMode(p));
  field('depthBoostFarStartM', 'number', [50,1000,10], realistic, 'm', enhancedMode);
  field('depthBoostFarFullM', 'number', [60,3000,10], realistic, 'm', enhancedMode);
  field('depthBoostNearM', 'number', [.5,5,.1], depth, 'm');
  // [DepthBoost] MinAglM with the engine's height above the ground ([Perception] AltitudeExport): 0 is off.
  field('depthBoostMinAglM', 'number', [0,3000,10], depth, 'm');
  // Far depth (docs/FAR_DEPTH.md): bundled Quad Views shifts each eye's image with the depth the engine module measures.
  field('farDepth', 'toggle');
  field('farDepthPreset', 'select', null, p => p.farDepth);
  // Visual realism page: the engine module's color modes and [VrFx] effects (installed for them alone too, in its
  // Perception-only mode). Main controls in the cards, the rest in Advanced folds.
  const vrOnly = p => !p.desktop;
  field('colorMode', 'select', null, vrOnly);
  field('panelGamut', 'select', null, colorOn);
  // Only the chosen mode's fine-tuning shows. With the color mode key, the other mode keeps the values set while it was chosen.
  const fixHidden = p => p.colorMode !== 'Fix', enhancedHidden = p => p.colorMode !== 'Enhanced';
  $('setting-panelGamut').after($('colorTuneTip'));
  field('colorFixExposureEv', 'number', [-2,2,.1], fixOn, 'stops', fixHidden);
  field('colorFixNightEv', 'number', [-2,2,.1], fixOn, 'stops', fixHidden);
  field('colorFixSaturation', 'number', [.5,1.5,.05], fixOn, '×', fixHidden);
  field('colorFixWarmth', 'number', [0,1,.05], fixOn, 'ratio', fixHidden);
  field('colorFixAdaptBright', 'number', [0,10,.1], fixOn, 's', fixHidden);
  field('colorFixAdaptDark', 'number', [0,30,.5], fixOn, 's', fixHidden);
  field('colorEnhancedExposureEv', 'number', [-2,2,.1], enhancedOn, 'stops', enhancedHidden);
  field('colorEnhancedNightEv', 'number', [-2,2,.1], enhancedOn, 'stops', enhancedHidden);
  field('colorEnhancedSaturation', 'number', [.5,1.5,.05], enhancedOn, '×', enhancedHidden);
  field('colorEnhancedWarmth', 'number', [0,1,.05], enhancedOn, 'ratio', enhancedHidden);
  field('colorEnhancedAdaptBright', 'number', [0,10,.1], enhancedOn, 's', enhancedHidden);
  field('colorEnhancedAdaptDark', 'number', [0,30,.5], enhancedOn, 's', enhancedHidden);
  field('nightVision', 'toggle', null, enhancedOn);
  field('nightVisionStrength', 'number', [0,1,.05], p => enhancedOn(p) && p.nightVision, 'ratio');
  field('glare', 'toggle', null, enhancedOn);
  field('glareStrength', 'number', [0,1,.05], p => enhancedOn(p) && p.glare, 'ratio');
  field('nightVisionBlue', 'number', [0,1,.05], p => enhancedOn(p) && p.nightVision, 'ratio');
  field('nightVisionBlur', 'number', [0,1,.05], p => enhancedOn(p) && p.nightVision, 'ratio');
  field('nightVisionScotopic', 'number', [.0005,.5,.0005], p => enhancedOn(p) && p.nightVision, 'cd/m²');
  field('nightVisionPhotopic', 'number', [.05,100,.05], p => enhancedOn(p) && p.nightVision, 'cd/m²');
  field('glareThresholdEv', 'number', [0,8,.5], p => enhancedOn(p) && p.glare, 'stops');
  field('glareRadius', 'number', [1,20,1], p => enhancedOn(p) && p.glare, '°');
  field('glareStreak', 'number', [0,1,.05], p => enhancedOn(p) && p.glare, 'ratio');
  // G vision first: every VR pilot can use it; Eye-focus blur needs eye tracking.
  field('gVision', 'toggle', null, vrOnly);
  field('gVisionStrength', 'number', [0,1,.05], gVisionOn, 'ratio');
  field('gVisionMode', 'select', null, gVisionOn);
  field('gVisionTolerance', 'number', [4,10,.5], gVisionOn, 'G');
  // Red-out is drawn only when G vision does the full effect (vrfx EffectiveGvMode 2): Full, or Auto with DCS's G-EFFECT
  // read as None. Auto with the option not read is Complement in the engine (no red-out): greyed out too (REVIEW_R5 #11).
  // Greyed out otherwise, value kept (options review 2026-12-02).
  field('gVisionRedout', 'toggle', null, redoutRuns, '', null, null, p => gVisionOn(p) ? [dcsGEffect() === '' ? 'Set DCS G effect to Full first.' : 'Set DCS G effect to Full, or G-EFFECT to None in DCS.','gVisionMode'] : [`Turn on ${nameOf('gVision')} first.`,'gVision']);
  field('gVisionUseGaze', 'toggle', null, p => gVisionOn(p) && layerGaze(p), '', noEyes);
  field('gazeDof', 'toggle', null, p => layerGaze(p) || Boolean(p.gazeDof), '', noEyes);
  field('gazeDofStrength', 'number', [0,1,.05], usesGazeDof, 'ratio');
  field('gazeDofMaxArcmin', 'number', [1,20,1], usesGazeDof, 'arcmin');
  field('gazeDofSaccadeRelease', 'toggle', null, usesGazeDof);
  field('gazeDofSettleMs', 'number', [0,500,10], usesGazeDof, 'ms');
  field('gazeDofFadeInMs', 'number', [50,1000,10], usesGazeDof, 'ms');
  field('gazeDofToleranceD', 'number', [.1,1,.05], usesGazeDof, 'D');
  field('gazeDofFoveaGuardDeg', 'number', [0,5,.5], usesGazeDof, '°');
  field('gazeDofPupilMm', 'number', [0,8,.5], usesGazeDof, 'mm');
  // Audio page: 3D headphone audio (the engine module's [Audio]; every key applies in flight). The generic HRTF is
  // selected out of the box; Head size is the personalisation everybody gets; a personal SOFA file is an extra.
  const audioOn = usesBinauralAudio;
  field('headCircumferenceCm', 'number', [48,66,.5], audioOn, 'cm');
  $('setting-headCircumferenceCm').append($('headPresets'));
  $('headPresets').addEventListener('click',e => { const b = e.target.closest('[data-head]'); if (!b || b.disabled || busy) return; const f = fieldOf('headCircumferenceCm');
    f.input.value = b.dataset.head; f.input.dispatchEvent(new Event('input',{bubbles:true})); });
  field('binauralHrtf', 'select', null, audioOn);
  $('setting-binauralHrtf').append($('hrtfActions'), $('hrtfNameForm'), $('hrtfReport'));
  $('hrtfImport').addEventListener('click',() => importHrtf());
  $('hrtfRemove').addEventListener('click',() => removeHrtf());
  $('hrtfNameForm').addEventListener('submit',e => { e.preventDefault(); importHrtf($('hrtfNameInput').value.trim()); });
  $('hrtfNameCancel').addEventListener('click',() => { $('hrtfNameForm').hidden = true; });
  field('binauralLateHeadTracking', 'toggle', null, p => audioOn(p) && !p.desktop && state?.headPoseLayer !== false);
  // Cockpit space (docs/COCKPIT_SPACE.md): the cockpit's reflections and a short tail; Off is 3D sound as before.
  field('cockpitSpace', 'select', null, audioOn, '', null, {prop:'cockpitSpace',get:p => String(p.cockpitSpace ?? 1),set:(p,v) => p.cockpitSpace = Number(v)});
  field('binauralNearField', 'toggle', null, audioOn);
  field('cockpitSpaceFamily', 'select', null, spaceOn);
  field('cockpitSpaceCanopy', 'toggle', null, spaceOn);
  field('binauralMaxObjects', 'number', [8,64,1], audioOn, '');
  field('binauralLevelTrimDb', 'number', [-12,6,.5], audioOn, 'dB');
  field('binauralCpuBudgetPercent', 'number', [5,50,1], audioOn, '%');
  field('binauralLogVoices', 'toggle', null, audioOn);
  // The in-headset panel (OFXR): with frame generation always; without it OFXR is loaded only to draw the panel.
  const panelOn = headsetPanelWanted;
  field('headsetPanel', 'toggle', null, p => !p.desktop && p.frameGen === 'Off', '', p => p.frameGen !== 'Off');
  $('setting-headsetPanel').after($('headsetPanelAlways'));
  field('diagnosticOverlayAtStart', 'toggle', null, panelOn);
  field('diagnosticVram', 'toggle', null, panelOn);
  field('headsetPanelPosition', 'select', null, panelOn);
  // Every in-flight key in one card, in the rail's order: capture fields, greyed out while their feature is off in this
  // profile. With Optimizations only, the VR keys are hidden: only the Engine Optimizations key works on a monitor.
  const vrKey = p => p.desktop;
  field('diagnosticOverlayKey', 'hotkey', null, HOTKEYS.diagnosticOverlayKey.used, '', vrKey);
  field('frameGenModeKey', 'hotkey', null, HOTKEYS.frameGenModeKey.used, '', vrKey);
  field('engineToggleKey', 'hotkey', null, HOTKEYS.engineToggleKey.used);
  field('neuralToggleKey', 'hotkey', null, HOTKEYS.neuralToggleKey.used, '', vrKey);
  field('pupilShiftToggleKey', 'hotkey', null, HOTKEYS.pupilShiftToggleKey.used, '', vrKey);
  field('depthBoostToggleKey', 'hotkey', null, HOTKEYS.depthBoostToggleKey.used, '', vrKey);
  field('farDepthToggleKey', 'hotkey', null, HOTKEYS.farDepthToggleKey.used, '', vrKey);
  field('colorModeKey', 'hotkey', null, HOTKEYS.colorModeKey.used, '', vrKey);
  field('audioToggleKey', 'hotkey', null, HOTKEYS.audioToggleKey.used);
  // VR add-ons, a page of its own: other programs' OpenXR layers (OtherLayers.AddOns), one line each, with Off for DCS
  // where its manifest allows it (VrProfile.LayersOffForDcs). On every route: Optimizations only uses the same switches.
  $('addOnList').addEventListener('change', e => {
    const name = e.target.dataset.off; if (!name) return;
    const now = (profile.layersOffForDcs ?? []).filter(n => n.toLowerCase() !== name.toLowerCase()); if (e.target.checked) now.push(name);
    // The page's profile has every setting (JsonData.ProfileNode): empty is the default, saved as nothing.
    profile.layersOffForDcs = now;
    change();
  });
  // VectorXR (an OpenXR layer of another program) is turned off for DCS; this keeps its head rotation (Pivot) on.
  field('keepVectorXrHeadRotation', 'toggle', null, p => !p.desktop, '', p => p.desktop || (!p.keepVectorXrHeadRotation && !vectorXrFound()));
  field('runtimeManifestPath', 'path', null, p => !p.desktop);
  // The switches the catalogue describes completely (needs): an engine part needs no line here.
  for (const [path, o] of Object.entries(UI.settings)) if (o.needs) field(path, 'toggle', null, o.needs.length ? p => o.needs.every(k => p[k]) : null, '', o.shown === 'dev' ? p => devHidden(p) && !p[path] : null, null,
    o.needs.length ? p => { const missing = o.needs.find(k => !p[k]); return missing ? [`Turn on ${nameOf(missing)} first.`, missing] : null; } : null);
  // The Color mode key beeps too, with Engine Optimizations off.
  { const f = fields.find(x => x.path === 'engineBeeps'), withEngine = f.condition; f.condition = p => withEngine(p) || Boolean(!p.desktop && parseKey(p.colorModeKey ?? HOTKEYS.colorModeKey.fallback)?.[0]); }
  placeFields();
  // Why a greyed-out setting waits: [text, the setting to open]. The first rule that fits a field stays.
  const because = (test,why) => fields.filter(test).forEach(f => { if (!f.why) f.why = why; }), at = (...paths) => f => paths.includes(f.path);
  const on = path => [`Turn on ${nameOf(path)} first.`, path], fgOff = p => p.frameGen === 'Off', NEEDS_VR = 'In VR only.';
  const qvWhy = p => p.quadViews !== 'QuadViewsFoveated' ? ['Needs the bundled Quad Views.','quadViews'] : ['Not with an alternative Quad Views.','quadViewsLayerDirectory'];
  const eyes = ['Needs eye tracking.','gaze'], hide = on('quadHideFocusEdge'), color = value => [`Set Color mode to ${value} first.`,'colorMode'];
  because(at(...DLSS_PARTS),on('dlssImprovements'));
  because(at('dlssEdgeRepairLight'),p => on(usesDlssImprovements(p) ? 'dlssEdgeRepair' : 'dlssImprovements'));
  because(at('gaze'),p => p.quadViews === 'None' ? on('quadViews') : null);
  because(at('evenLightsCity','evenLightsStars','evenLightsSun'),p => p.desktop ? NEEDS_VR : on('quadViews'));
  because(at('quadTurbo'),p => !quad(p) ? qvWhy(p) : ['Not with frame generation.','frameGen']);
  because(at('quadSaccadeLead','quadGazeStabilize','quadLostGazeEase'),p => !quad(p) ? qvWhy(p) : eyes);
  because(at('quadSaccadeTail'),p => !quad(p) ? qvWhy(p) : p.gaze !== 'EyeTracked' ? eyes : on('quadSaccadeLead'));
  const foveatedWhy = p => fgOff(p) ? on('frameGen') : p.frameGen !== 'Nvidia' ? ['NVIDIA frame generation only.','frameGen'] : qvWhy(p);
  because(at('quadFocusFadeIn','quadBandMatch','quadBandMatchColor'),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? hide : !usesFoveatedFg(p) ? p.frameGenFoveated ? foveatedWhy(p) : on('frameGenFoveated') : [`Set ${nameOf('quadBandMatch')} above 0 first.`,'quadBandMatch']);
  because(at('quadGazeGlideMs'),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? hide : eyes);
  because(at('quadKeepHistoryOnSaccade'),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? hide : on('peripheryStability'));
  // With Pimax Play's values and its Transition Mode off the edge is hard whatever Focus edge blending says.
  const noEdgeWhy = p => effectiveFovea(p).pimax ? ['Needs Transition Mode in Pimax Play, or your own focus area.','foveaSource'] : [`Set ${nameOf('quadEdgeBlend')} above 0 first.`,'quadEdgeBlend'];
  because(at('quadEdgeMatch'),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? hide : noEdgeWhy(p));
  because(at('pimaxHorizontalOffset'),p => !quad(p) ? qvWhy(p) : ['Needs a fixed focus.','gaze']);
  because(f => f.condition === quad,qvWhy);
  because(at('neuralFocusArea'),p => !nr(p) ? on('neuralRendering') : p.quadViews !== 'QuadViewsFoveated' ? qvWhy(p) : null);
  because(at('quadNeuralEdgeFade'),p => !nr(p) ? on('neuralRendering') : p.quadViews !== 'QuadViewsFoveated' ? qvWhy(p) : p.neuralFocusArea < 100 ? ['Needs DLSS 5 on the whole focus area.','neuralFocusArea'] : effectiveFovea(p).blend > 0 ? null : noEdgeWhy(p));
  because(f => f.condition === nr,on('neuralRendering'));
  because(at('keepOtherDxgi','foveaWidth','foveaHeight'),['Turn on DLSS 5 or Foveated Super Resolution first.','neuralRendering']);
  because(at('focusDlssPreset','peripheryDlssPreset'),qvWhy);
  const auto = ['Set Generated frames to Auto first.','frameGenFactor'];
  because(at('frameGenAdaptiveCadence'),p => fgOff(p) ? on('frameGen') : auto);
  because(at('frameGenPassThrough'),p => fgOff(p) ? on('frameGen') : p.frameGenFactor !== 0 && p.frameGenFactor !== 1 ? auto : on('frameGenAdaptiveCadence'));
  because(at('frameGenHelmetSymbols'),p => p.desktop ? NEEDS_VR : on(fgOff(p) ? 'frameGen' : 'frameGenHudSymbology'));
  because(at('diagnosticFrameRecords'),p => on(fgOff(p) ? 'frameGen' : 'diagnosticRecorder'));
  because(f => f.condition === flow || f.condition === nvidia,p => fgOff(p) ? on('frameGen') : ['NVIDIA frame generation only.','frameGen']);
  because(at('frameGenFoveated'),foveatedWhy);
  because(at('frameGenTripleDepthKeep'),p => fgOff(p) ? on('frameGen') : p.runtime === 'SboysSteamVr' ? 'Not through SteamVR.' : p.frameGenFactor !== 3 ? ['Set Generated frames to 3× first.','frameGenFactor'] : on('frameGenDeepPipeline'));
  because(f => ['framegen','fgimage'].includes(f.group),on('frameGen'));
  because(at('renderedFpsCap'),['Set Frame limit to Custom first.','fpsLimit']);
  because(at('headsetRefreshHz'),['Read from the headset.','refreshFromHeadset']);
  because(at('engineTimerRefreshUs'),p => on(engine(p) ? 'engineShaderTimeCache' : 'engineOptimizations'));
  because(at('engineDevPayloadPath','engineDevIniPath'),p => on(engine(p) ? 'engineDevMode' : 'engineOptimizations'));
  because(at('engineRecordersEmulatedLists'),p => on(engine(p) ? 'engineGBufferRecorder' : 'engineOptimizations'));
  because(at('engineComputeCull'),p => !engine(p) ? on('engineOptimizations') : p.quadViews === 'None' ? on('quadViews') : on('engineStateFilter'));
  because(f => f.condition === engine,on('engineOptimizations'));
  because(at('boostMoveVrRuntime'),p => !boost(p) ? on('cpuBoost') : 'With Pimax Play only.');
  because(at('boostBackgroundApps'),p => on(boost(p) ? 'boostMoveBackgroundApps' : 'cpuBoost'));
  because(f => f.condition === boost,on('cpuBoost'));
  because(f => f.condition === vram,on('freeVram'));
  because(at('frameGenLowMemory'),p => fgOff(p) ? on('frameGen') : ['Foveated frame generation already saves this memory.','frameGenFoveated']);
  because(at('flightDisplayMode'),on('lowerMonitor'));
  because(at('eyeDistanceMm'),['Set Eye distance to Set here first.','eyeDistance']);
  because(at('pupilShift','depthBoost'),NO_EYES);
  because(f => f.condition === pupil,on('pupilShift'));
  because(f => f.condition === stability,on('peripheryStability'));
  because(f => [depth,realistic,enhanced].includes(f.condition),on('depthBoost'));
  because(at('farDepthPreset'),on('farDepth'));
  because(at('panelGamut'),color('Fix or Enhanced'));
  because(f => f.condition === fixOn,color('Fix'));
  because(f => f.condition === enhancedOn,color('Enhanced'));
  because(f => f.path.startsWith('nightVision'),p => enhancedOn(p) ? on('nightVision') : color('Enhanced'));
  because(f => f.path.startsWith('glare'),p => enhancedOn(p) ? on('glare') : color('Enhanced'));
  because(at('gazeDof'),eyes);
  because(f => f.condition === usesGazeDof,p => layerGaze(p) ? on('gazeDof') : eyes);
  because(f => f.condition === gVisionOn,on('gVision'));
  because(at('gVisionUseGaze'),p => gVisionOn(p) ? eyes : on('gVision'));
  because(at('binauralLateHeadTracking'),p => !audioOn(p) ? on('binauralAudio') : p.desktop ? NEEDS_VR : 'Not in this version of DCS Control.');
  because(f => f.condition === spaceOn,p => on(audioOn(p) ? 'cockpitSpace' : 'binauralAudio'));
  because(f => f.condition === audioOn,on('binauralAudio'));
  because(f => f.condition === panelOn,p => p.desktop ? NEEDS_VR : on('headsetPanel'));
  const keyOf = {frameGenModeKey:'frameGen',diagnosticOverlayKey:'headsetPanel',engineToggleKey:'engineOptimizations',neuralToggleKey:'neuralRendering',pupilShiftToggleKey:'pupilShift',farDepthToggleKey:'farDepth',depthBoostToggleKey:'depthBoost',audioToggleKey:'binauralAudio'};
  because(f => f.type === 'hotkey',p => p.desktop ? NEEDS_VR : null);
  Object.entries(keyOf).forEach(([key,path]) => { const f = fields.find(x => x.path === key); const off = [`Works while ${nameOf(path)} is on.`,path], group = UI.groupOf[path].group;
    f.why = p => p[path] === true && groupNeed(group, p) || off; });  // on, but it cannot run on this route: what it needs
  because(f => f.condition && /p\s*=>\s*!p\.desktop|vrOnly/.test(String(f.condition)),NEEDS_VR);
}
/** Home: what reaches the headset, from the same values as the Frame generation tab's numbers. Nothing
 *  when a value is not known (a refresh rate not read yet, DCS's own frame limit not read, autoexec.cfg's limit). */
function homeOutput(p, st) {
  if (!p || p.desktop) return null;
  // The headset's refresh rate when the profile follows it and one was read; the profile's own when it does not follow it.
  const hz = refreshHz(p, st);
  const limit = p.fpsLimit === 'Preserve' && (usesAdaptiveCadence(p) || startsNative(p)) ? 'MatchRefresh' : p.fpsLimit, detected = Number(st?.inventory?.dcsSettings?.['graphics.maxFPS']);
  // Preserve keeps DCS's own maxFPS: unknown until it was read.
  if (!(hz > 0) || (limit === 'Preserve' && !(detected > 0))
    || Boolean(st?.inventory?.autoexecPath && (st.inventory.autoexecMaxFps !== null || st.inventory.autoexecPacingUnknown))) return null;
  const multiplier = p.frameGen !== 'Off' && !startsNative(p) ? (p.frameGenFactor === 3 ? 3 : 2) : 1, target = hz / capDivider(p);
  const cap = limit === 'Preserve' ? detected : limit === 'RuntimeHeadroom' ? null : limit === 'MatchRefresh' ? Math.max(30, hz / writtenCapDivider(p)) : p.renderedFpsCap;
  const n = v => Number(v.toFixed(1)).toLocaleString('en-US');
  return {fps: n(cap === null ? hz : Math.min(hz, cap * multiplier)), hz: n(hz)};
}
// ---- Pimax Play focus values ------------------------------------------------------------------------------------
async function rereadPimax(announce) {
  try {
    const result = await request('pimaxFovea'); if (!state) return;
    const before = state.pimax?.stamp ?? null; state.pimax = result.pimax;
    // A file list made with other Pimax values is out of date; Launch DCS reads the values again anyway.
    if (plan && pimaxSource(profile) && (plan.foveaStamp ?? null) !== (result.pimax.stamp ?? null)) { plan = null; request('changed').catch(()=>{}); renderDiagnostics(); $('status').textContent = "Pimax Play's Quad View values changed. Launch DCS uses the new ones."; }
    else if (announce) $('status').textContent = result.pimax.found ? (before === (result.pimax.stamp ?? null) ? 'Pimax Play values re-read; unchanged.' : 'Pimax Play values re-read. ' + result.pimax.summary) : "Pimax Play's Quad View settings were not found.";
    updateControls();
  } catch (error) { if (announce) showError(error); }
}
/** Set here holds the focus that earlier versions made of Pimax Play's Fine numbers (PimaxFovea.ShowsKept). */
function keepsShownSize(p, pimax) {
  const s = pimax.shownSize, c = pimax.converted, same = (a,b) => Math.abs((Number(a) || 0) - b) < 1e-6;
  return Boolean(s) && quad(p) && !noPimax(p) && p.foveaSource === 'Profile' && same(p.foveaWidth,s.width) && same(p.foveaHeight,s.height)
    && same(p.quadFocusScale,c.focusScale) && same(p.peripheralScale,c.peripheralScale) && same(p.quadVerticalOffset,0) && same(p.quadHorizontalOffset,0);
}
function renderPimax() {
  const box = $('pimaxFovea'), pimax = state?.pimax, mode = profile.quadViews === 'PimaxNative' ? 'native' : pimaxSource(profile) ? 'bundled' : null;
  const kept = !mode && pimax?.found && keepsShownSize(profile, pimax);
  box.hidden = !mode && !kept; if (!pimax) return;
  if (kept) { box.innerHTML = `<p class="fine" id="pimaxKept">This is the size you flew with Pimax Play’s numbers before. For its real size, ${focusShare(pimax.converted.width,pimax.converted.height)}, choose From Pimax Play.</p>`; return; }
  if (!mode) return;
  const reread = '<button type="button" class="button quiet" id="rereadPimax">Re-read</button>';
  if (!pimax.found) { box.innerHTML = `<div class="pimax-head"><div><b>Pimax Play settings not found</b><small>${escape(pimax.path)}</small></div>${reread}</div><p class="fine">${mode === 'bundled' ? "This profile's own focus values are used until Pimax Play's settings can be read. Choose Set here to edit them." : 'Pimax applies its own values.'}</p>`; return; }
  // A preset (Performance, Balanced, Quality, Extreme): its values are built into Pimax and not saved; the measured ones
  // (PimaxPresets) are stated, with the focus size. The Custom page's sliders are not in use, so none are shown.
  // Quad View Off in Pimax (level -1) is not a preset: a warning for Pimax native Quad Views (no focus area), a plain
  // note for bundled (it renders this profile's own values).
  if (pimax.preset || (mode !== 'bundled' && pimax.nativeOff)) {
    const off = mode === 'bundled' ? !!pimax.quadViewsOff : !!(pimax.nativeOff ?? pimax.quadViewsOff), head = off ? 'Pimax · Quad View Off' : `Pimax · Quad View preset ${escape(pimax.presetName)}`;
    const note = mode === 'bundled' ? escape(pimax.presetNote) : off ? escape(pimax.nativeOffWarning ?? '') : 'Pimax native Quad Views applies its preset itself. Nothing is written to Pimax.';
    const warn = mode === 'bundled' ? pimaxUnreadable(pimax) && !off : off, known = !(off && mode !== 'bundled') && pimax.converted?.preset ? pimax.converted : null;
    const size = known ? `<p class="fine" id="pimaxFocusSize">${mode === 'bundled' ? `Focus area: ${focusShare(effectiveFovea(profile).w,effectiveFovea(profile).h)}, ${profile.gaze === 'Fixed' ? 'with a fixed focus' : 'with eye tracking'}.` : `Pimax\'s own Quad Views renders a focus ${focusShare(known.nativeWidth,known.nativeHeight)} with this preset and eye tracking, ${focusShare(known.fixedWidth,known.fixedHeight)} without.`}</p>` : '';
    box.innerHTML = `<div class="pimax-head"><div><b>${head}</b><small title="${escape(pimax.path)}">Saved ${new Date(pimax.modified).toLocaleString('en-GB')}</small></div>${reread}</div><p class="${warn ? 'pimax-note warn' : mode === 'bundled' ? 'pimax-note' : 'fine'}">${note}</p>${size}`; return; }
  // Exactly what Pimax Play's Quad View page shows for the selected mode: its labels, its order, its rounding.
  const open = Boolean(box.querySelector('details.pimax-details')?.open);
  const controls = `<dl class="pimax-controls" aria-label="Pimax Play Quad View settings">${pimax.controls.map(x => `<dt>${escape(x.label)}</dt><dd>${escape(x.value)}</dd>`).join('')}</dl>`;
  const warnings = [pimax.mismatch, mode === 'bundled' ? pimax.capNote : null].filter(Boolean).map(n => `<p class="pimax-note warn">${escape(n)}</p>`).join('');
  let how = `<p class="fine">Pimax native Quad Views applies these values itself. Nothing is written to Pimax.</p>`;
  if (mode === 'bundled') {
    const c = pimax.converted, e = effectiveFovea(profile), r = pimax.eyeResolution, share = v => num(v*100)+'%';
    const pixels = r ? `<dt>Focus per eye at ${r.width} × ${r.height}</dt><dd>${r.focusWidth} × ${r.focusHeight} px</dd>` + (c.clamped ? `<dt>Requested focus per eye</dt><dd>${r.pimaxFocusWidth} × ${r.pimaxFocusHeight} px</dd>` : '') : '';
    const notes = pimax.notes.filter(n => n !== pimax.mismatch && n !== pimax.capNote).map(n => `<p class="pimax-note">${escape(n)}</p>`).join('');
    how = `<details class="pimax-details"${open ? ' open' : ''}><summary>How bundled Quad Views reproduces this</summary><p class="fine">${escape(pimax.sizeNote)}</p>`
      + `<dl class="pimax-values"><dt>Focus share of the view</dt><dd>${share(c.width)} × ${share(c.height)}</dd><dt>Focus pixel density</dt><dd>${num(c.focusScale)}×</dd><dt>Peripheral factor</dt><dd>${num(c.peripheralScale)}</dd><dt>Edge blending</dt><dd>${num(e.blend)}</dd>${pixels}</dl>`
      + (r ? `<p class="fine">${r.width} × ${r.height} is the per-eye resolution the headset runtime recommended in DCS's last session; sizes are rounded to an even pixel count as Pimax's runtime does.</p>` : '')
      + `${notes}<p class="fine">${escape(pimax.explanation)}</p></details>`;
  }
  const place = mode === 'bundled' ? focusPlace(effectiveFovea(profile), profile.gaze) : '';
  box.innerHTML = `<div class="pimax-head"><div><b>Pimax Play · ${escape(pimax.mode)} mode</b><small title="${escape(pimax.path)}">Saved ${new Date(pimax.modified).toLocaleString('en-GB')}</small></div>${reread}</div>${controls}<p class="fine" id="pimaxFocusSize">${mode === 'bundled' ? `Focus area: ${focusShare(pimax.converted.width,pimax.converted.height)}, ${pimax.converted.fromEdges ? 'what the sliders above leave' : 'from the numbers Pimax Play shows'}${place ? `. It sits ${place}` : ''}.` : `Pimax\'s own Quad Views renders a focus ${focusShare(pimax.converted.nativeWidth,pimax.converted.nativeHeight)} with these values.`}</p>${warnings}${how}`;
}
// ---- Saved DLSS 5 runtime -----------------------------------------------------------------------------------------
/** Verifies the file and keeps it as the app's copy; the draft is not changed. */
async function saveRuntime(file) {
  const saved = await request('rememberRuntime',{path:file});
  if (state) { state.savedRuntime = saved.savedRuntime; state.retainedRuntime = saved.retainedRuntime; }
  return saved;
}
async function forgetRuntime() {
  if (busy) return; setBusy(true);
  try { const result = await request('forgetRuntime'); state.savedRuntime = result.savedRuntime; state.retainedRuntime = result.retainedRuntime; change(); $('status').textContent = result.message; }
  catch (error) { showError(error); } finally { setBusy(false); updateControls(); }
}
function renderSavedRuntime() {
  const box = $('savedRuntime'), s = state?.savedRuntime, retained = state?.retainedRuntime, own = profile.neuralRuntimePath;
  $('input-neuralRuntimePath').placeholder = s ? 'Saved copy · version '+(s.version || 'unknown') : 'nvngx_dlssnr.dll';
  // With a saved copy, Change… replaces Browse.
  $('browse-neuralRuntimePath').hidden = Boolean(s);
  box.hidden = !s && !retained; if (box.hidden) { box.innerHTML = ''; return; }
  const kept = retained ? `<p class="fine">The forgotten copy stays at ${escape(retained)} because the applied profile uses it. It is deleted once that profile is no longer applied.</p>` : '';
  if (!s) { box.innerHTML = kept; return; }
  box.innerHTML = `<div class="saved-runtime-head"><div><b>Saved copy · version ${escape(s.version || 'unknown')} · from ${escape(s.originalPath)}</b><small>Kept at ${escape(s.path)} · ${s.modified ? 'NVIDIA\'s file changed by a compatibility patch, not signed by NVIDIA' : 'NVIDIA signature verified'} · saved ${new Date(s.savedAt).toLocaleString('en-GB')}${s.originalExists ? '' : ' · the original file is gone, the copy is still used'}</small>${s.note ? `<small class="saved-runtime-note">${escape(s.note)}</small>` : ''}</div><div class="saved-runtime-actions"><button type="button" class="button secondary" id="changeRuntime"${busy ? ' disabled' : ''}>Change…</button><button type="button" class="button quiet" id="forgetRuntime"${busy ? ' disabled' : ''}>Forget</button></div></div>`
    + (own ? '<p class="fine">This profile uses the file entered above. Clear the field to use the saved copy.</p>' : '') + kept;
}
document.addEventListener('click', e => {
  if (busy) return;
  if (e.target.closest('#changeRuntime')) $('browse-neuralRuntimePath').click();
  else if (e.target.closest('#forgetRuntime')) forgetRuntime();
  else if (e.target.closest('#engineClearCache')) engineAction('engineClearShaderCache');
});
// ---- DCS engine optimizations ----------------------------------------------------------------------------------
let engineTimer, engineSequence = 0, engineStatus = null, engineWarmup = null, engineCache = null;
/** The module's own log, read again every 5 s while the page is open (a test suite reports its end there). */
async function refreshEngine() {
  clearTimeout(engineTimer); engineTimer = null;
  const mine = ++engineSequence;
  try { const result = await request('engineStatus'); if (mine === engineSequence) { engineStatus = result.status; engineWarmup = result.warmup || null; engineCache = result.shaderCache || null; renderEngine();
    const lists = fields.find(f => f.path === 'engineRecordersEmulatedLists'); if (lists && profile) lists.element.hidden = emulatedListsHidden(profile); } }
  catch (error) { if (mine === engineSequence) $('engineStatus').innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
  if (page === 'engine' && mine === engineSequence && !document.hidden) engineTimer = setTimeout(refreshEngine, 5000);
}
const ENGINE_STATE = {'not-installed':'Not installed', installed:'Installed', loaded:'Loaded', failed:'Load failed'};
/** Multi-threaded shadows and G-buffer without driver support: hidden unless it can matter (as
 *  EngineOptimizations.ShowsEmulatedListsOption): AMD-only graphics or the module's last log with DriverCommandLists=0. */
function emulatedListsHidden() { return !(state?.gpu?.amdOnly || engineStatus?.noDriverCommandLists); }
function renderEngine() {
  const s = engineStatus, box = $('engineStatus'); if (!box) return;
  if (!s) { box.innerHTML = '<p class="fine">Select the DCS settings file under Setup first.</p>'; return; }
  const report = s.lastReport ? `<dt>Last test report</dt><dd>${escape(new Date(s.lastReportAt).toLocaleString('en-GB'))}</dd>` : '';
  // The CPU optimizations at the last DCS start (DcsCpuOpt.log, EngineOptimizations.ReadCpuOpt).
  const CPU_STATE = {on: 'On', off: 'Off', waiting: 'Waiting'};
  // A part the running DCS still has on although it is now off here (issue 76): the status is from the last DCS start.
  const CPU_KEY = {'Faster asset decompression': 'engineCpuOptInflate', 'Alternative terrain lookup': 'engineCpuOptTerrain', 'Faster ground vehicle routes': 'engineCpuOptGroundRoutes',
    'Low-power frame pacing': 'engineCpuOptLowPowerPacer', 'Fewer sound updates': 'engineCpuOptSoundCull'};
  const cpuLater = p => p.state !== 'off' && profile && CPU_KEY[p.name] && profile[CPU_KEY[p.name]] === false ? ' · off from the next DCS start' : '';
  const cpuOpt = (s.cpuOpt || []).map(p => `<dt>${escape(p.name)}</dt><dd class="cpu-opt-${escape(p.state)}">${escape(CPU_STATE[p.state] || p.state)}${p.reason ? ': ' + escape(p.reason) : ''}${cpuLater(p)}</dd>`).join('');
  // Depth boost, Visual realism, Far depth, Even lights, frame generation or 3D headphone audio alone installs the module too, with none of the
  // optimizations (its Perception-only mode; VrProfile.UsesEngineModule, EngineModuleRequired).
  const moduleUsed = engineFacts(profile) ? engineFacts(profile).moduleUsed : Boolean(profile && (engineRuns(profile) || usesDepthBoost(profile) || usesVisualRealism(profile) || usesFarDepth(profile) || usesEvenLights(profile) || usesHeadFocus(profile) || (profile.frameGen !== 'Off' && !profile.desktop) || usesBinauralAudio(profile)
    || usesAnyDlssImprovement(profile) || usesDlssViewPresets(profile) || usesCpuOpt(profile) || usesMenuHangarUnload(profile)));
  const change = profile && moduleUsed !== (s.state !== 'not-installed');
  const frameGenOn = Boolean(profile && profile.frameGen !== 'Off' && !profile.desktop);
  // Every feature VrProfile.UsesEngineModule counts: frame generation takes the cockpit outline, depth and motion from it.
  const names = profile ? [usesDepthBoost(profile) ? 'Depth boost' : null, usesVisualRealism(profile) ? 'Color and vision' : null, usesFarDepth(profile) ? 'Far depth' : null, usesEvenLights(profile) ? 'Light fixes' : null, usesHeadFocus(profile) ? 'the head-angle focus' : null,
    frameGenOn ? 'frame generation' : null, usesHudSymbology(profile) ? 'Sharp HUD' : null, usesBinauralAudio(profile) ? '3D headphone audio' : null,
    usesAnyDlssImprovement(profile) ? 'DLSS improvements' : null, usesDlssViewPresets(profile) ? 'the DLSS presets' : null, usesCpuOpt(profile) ? 'the CPU optimizations' : null, usesMenuHangarUnload(profile) ? 'Unload the menu hangar' : null].filter(Boolean) : [];
  const users = names.length > 1 ? names.slice(0, -1).join(', ') + ' and ' + names[names.length - 1] : names.join('');
  const nothing = engineFacts(profile)?.nothingToRun ? '<p class="fine">No part is on, so Engine Optimizations have nothing to run. Turn a part on to use them.</p>' : '';
  // Other features need the module without Engine Optimizations: one line names them.
  const others = profile && !engineRuns(profile) ? users : '';
  const pending = change ? `<p class="fine">${moduleUsed ? 'Launch DCS installs it'+(others ? ' for '+others : '')+'.' : 'Launch DCS removes it.'}</p>` : others ? `<p class="fine">In use by ${others}.</p>` : '';
  const devNote = engineRuns(profile) && profile.engineDevMode ? '<p class="pimax-note warn">Developer mode is on: DCS loads the module and its settings from the developer paths, not the ones this release installs. Turn it off for normal flying.</p>' : '';
  box.innerHTML = devNote + `<div class="engine-state ${escape(s.state)}"><b>${escape(ENGINE_STATE[s.state] || s.state)}</b><span>${escape(s.summary)}</span></div>${pending}${nothing}`
    + s.warnings.map(w => `<p class="pimax-note warn">${escape(w)}</p>`).join('')
    + (s.suiteRunning ? '<p class="pimax-note">The test suite is running in DCS. Keep the view still (in VR, keep the headset on); it takes about 2 minutes.</p>' : '')
    + `<dl class="pimax-values">${cpuOpt}${report}</dl>` + shaderRows();
  $('engineSuite').disabled = busy || s.state !== 'loaded' || s.suiteRunning || !engineRuns(profile) || state?.appliedEngineRuns === false;
  $('engineReport').disabled = busy || !s.lastReport;
  $('engineLog').disabled = busy || !s.logPath;
  renderSuiteNote();
}
/** Shader warm-up (only while DCS runs and it is not done) and the shader cache with its Clear button. */
function shaderRows() {
  const w = engineWarmup, c = engineCache;
  const warm = w && w.total > 0 ? `<div class="engine-row engine-warmup" id="engineWarmup"><span>Shader warm-up: ${w.done} of ${w.total} ready</span><progress max="${w.total}" value="${w.done}"></progress></div>` : '';
  const size = c ? (c.bytes / 1048576).toFixed(c.bytes < 10485760 ? 1 : 0) : '0';
  // The module could not use the app's cache folder at its last start: it keeps the cache in its own folder, which
  // Back to stock DCS removes. Shown so the row's numbers and Clear are understood as that folder's.
  const refused = c && c.refused ? ` <span id="engineCacheRefused">· kept in the engine module's folder (${escape(c.refused)}), so Back to stock DCS removes it</span>` : '';
  const cache = c ? `<div class="engine-row" id="engineCacheRow"><span>Shader cache: ${c.files ? `${c.files} variants, ${size} MB` : 'empty'}${refused}</span><button type="button" id="engineClearCache" class="button quiet"${busy || c.dcsRunning || !c.files ? ' disabled' : ''}${c.dcsRunning ? ' title="Close DCS first"' : ''}>Clear cache</button></div>` : '';
  return warm + cache;
}
/** Above the test suite's buttons: what makes Run test suite available. */
function renderSuiteNote() {
  const note = $('engineSuiteNote'); if (!note || !profile) return;
  const text = !profile.engineOptimizations ? 'Turn on Engine Optimizations to measure them in flight.' : !engineRuns(profile) ? 'Turn a part on to measure Engine Optimizations in flight.'
    : state?.appliedEngineRuns === false ? 'Launch DCS with this profile first: the running DCS has no Engine Optimizations to measure.' : engineStatus?.state !== 'loaded' ? 'Available while DCS runs with Engine Optimizations on.' : '';
  note.textContent = text; note.hidden = !text;
}
let engineActionRunning = false;
async function engineAction(action, data) {
  // One at a time: a double click on the test suite or 3D audio sends one request (audit 2026-12-13).
  if (busy || engineActionRunning) return;
  engineActionRunning = true;
  try { const result = await request(action, data); if (result?.message) $('status').textContent = result.message; refreshEngine(); }
  catch (error) { showError(error); }
  finally { engineActionRunning = false; }
}
// ---- Pupil shift -------------------------------------------------------------------------------------------------
// <uses-rules>
/** The layer is installed only for a VR flight with eye-tracked Quad Views (VrProfile.UsesPupilShift, UsesDepthBoost,
 *  UsesPerceptionLayer: it carries both). */
const eyeTrackedVr = p => Boolean(!p.desktop && p.quadViews !== 'None' && p.gaze === 'EyeTracked');
/** The layer reads the gaze itself (VrProfile.UsesLayerOwnGaze): no Quad Views or a fixed focus, Pimax or Sboys route;
 *  on another SteamVR headset only with an eye-tracked focus chosen. */
const layerOwnGaze = p => Boolean(!p.desktop && (p.runtime === 'Pimax' || p.runtime === 'SboysSteamVr') && (!p.steamVrHeadset || p.runtime !== 'SboysSteamVr' || p.gaze === 'EyeTracked') && (p.quadViews === 'None' || p.gaze === 'Fixed'));
/** The layer has a gaze (VrProfile.UsesLayerGaze): Pupil shift, Eye-focus blur and G vision's gaze can run. */
const layerGaze = p => eyeTrackedVr(p) || layerOwnGaze(p);
const usesPupilShift = p => Boolean(p.pupilShift && layerGaze(p));
/** Foveated frame generation can run: NVIDIA frame generation and the bundled Quad Views, on every route (VrProfile.UsesFoveatedFrameGen). */
const foveatedFgCan = p => Boolean(!p.desktop && p.frameGen === 'Nvidia' && p.quadViews === 'QuadViewsFoveated' && !String(p.quadViewsLayerDirectory ?? '').trim());
/** The settings for working on DCS Control are hidden unless the profile has developerOptions (VrProfile.DeveloperOptions). */
const devHidden = p => !p.developerOptions;
const usesFoveatedFg = p => Boolean(p.frameGenFoveated && foveatedFgCan(p));
/** Low-memory frame generation runs (VrProfile.UsesLowMemoryFrameGen): not with the foveated kind. */
const usesLowMemoryFg = p => Boolean(p.frameGenLowMemory && p.frameGen !== 'Off' && !p.desktop && !usesFoveatedFg(p));
const usesDepthBoost = p => Boolean(p.depthBoost && eyeTrackedVr(p));
/** Sharp HUD runs (VrProfile.UsesHudSymbology): a VR flight with frame generation (no Depth boost needed since 0.7). */
const usesHudSymbology = p => Boolean(p.frameGenHudSymbology && p.frameGen !== 'Off' && !p.desktop);
/** The strength of the selected Depth boost mode (VrProfile.DepthBoostActiveMax). */
const depthMax = p => p.depthBoostMode === 'Enhanced' ? p.depthBoostMax : p.depthBoostRealisticMax;
/** The strength the layer reaches with an eye distance of mm (1 when it is unknown): with the dual camera the world's
 *  eye distance is limited only by the selected strength, the cockpit keeps the real one. */
const depthMaxAt = (p, mm) => mm > 1 ? depthMax(p) : 1;
/** The layer is installed for its features, and for 3D audio's head pose (VrProfile.UsesPerceptionLayer, UsesHeadPosePublish). */
const usesPerceptionLayer = p => usesPupilShift(p) || usesDepthBoost(p) || usesGazePublish(p) || usesDlssViewPresets(p) || usesHeadPosePublish(p);
/** 3D headphone audio runs, in VR or on a monitor (VrProfile.UsesBinauralAudio). */
const usesBinauralAudio = p => Boolean(p.binauralAudio);
/** Cockpit space runs: 3D audio on and a level above Off (VrProfile.CockpitSpace). */
const spaceOn = p => usesBinauralAudio(p) && Number(p.cockpitSpace ?? 1) > 0;
/** The pupil shift layer publishes the head pose for 3D audio's late head tracking: VR only (VrProfile.UsesHeadPosePublish). */
const usesHeadPosePublish = p => Boolean(usesBinauralAudio(p) && p.binauralLateHeadTracking && !p.desktop);
/** The engine module's per-view DLSS presets can run: a VR flight with Quad Views-Foveated (with or without Engine
 *  Optimizations since 0.7.4). */
const dlssViewPresetsCan = p => Boolean(!p.desktop && p.quadViews === 'QuadViewsFoveated');
/** The Periphery DLSS preset runs (VrProfile.UsesPeripheryDlssPreset). The pupil shift layer then hides the driver's
 *  forced preset from DLSS, so it is installed for it too. */
const usesPeripheryDlssPreset = p => Boolean(['E','F','K','M'].includes(p.peripheryDlssPreset) && dlssViewPresetsCan(p));
/** The Focus DLSS preset runs through the engine module (VrProfile.UsesFocusDlssPreset): on its own or with the
 *  periphery's, while Cheeky does not upscale the focus (usesQuadFocus: its CenterPreset then). */
const usesFocusDlssPreset = p => Boolean([5,11,12,13].includes(Number(p.focusDlssPreset)) && dlssViewPresetsCan(p) && !usesQuadFocus(p));
/** Cheeky upscales the Quad Views focus with its adapter (VrProfile.UsesQuadFocus: Foveated Super Resolution is stereo only). */
const usesQuadFocus = p => Boolean(p.neuralRendering && p.quadViews === 'QuadViewsFoveated' && p.quadFocusAdapter);
/** Either per-view preset runs (VrProfile.UsesDlssViewPresets). */
const usesDlssViewPresets = p => usesPeripheryDlssPreset(p) || usesFocusDlssPreset(p);
/** DLSS improvements run (VrProfile.UsesDlssImprovements): the switch alone (VR or monitor, with or without Engine
 *  Optimizations). Each part runs with its
 *  own switch on top and never needs another part (usesDlssPart: VrProfile.UsesDlssEdgeRepair and the other parts' Uses*).
 *  The parts come from C# (DlssParts.All: field name, label, help, live, default), set as window.dcsCatalog before this
 *  script runs; DLSS_PARTS is their field names in the order of the card's fold. */
const DLSS_PART_LIST = (typeof window === 'undefined' ? null : window.dcsCatalog?.dlssParts) ?? [];
const DLSS_PARTS = DLSS_PART_LIST.map(x => x.json);
const usesDlssImprovements = p => Boolean(p.dlssImprovements);
/** The CPU optimizations run, with or without Engine Optimizations (VrProfile.UsesCpuOpt). */
/** Low-power frame pacing (AMD): shown with Developer options or while on (options review 2026-12-02). */
const lowPowerPacerShown = p => Boolean(p.developerOptions || p.engineCpuOptLowPowerPacer);
/** VrProfile.UsesMenuHangarUnload. */
const usesMenuHangarUnload = p => Boolean(p.unloadMenuHangar && !p.desktop);
const usesCpuOpt = p => Boolean(p.engineCpuOptInflate || p.engineCpuOptTerrain || p.engineCpuOptGroundRoutes || p.engineCpuOptLowPowerPacer || (p.engineCpuOptSoundCull && !p.binauralAudio));
const usesDlssPart = (p, part) => Boolean(p[part] && usesDlssImprovements(p));
/** A part of DLSS improvements runs (VrProfile.UsesAnyDlssImprovement). */
const usesAnyDlssImprovement = p => DLSS_PARTS.some(k => Boolean(p[k])) && usesDlssImprovements(p);
/** The frame generation Fine-tune options run (VrProfile.UsesFrameGenFineTune): while Canopy frame and aircraft trails
 *  does not, or with Developer options (a pilot profile has them off: VrProfile.ForPilots). */
const usesFrameGenFineTune = p => Boolean(p.developerOptions) || !usesDlssPart(p, 'dlssEdgeRepair');
// ---- Visual realism (VrProfile.UsesColorMode, UsesGazeDof, UsesGVision, UsesVisualRealism) ---------------------------
/** The color mode key is set: it can switch to any mode in flight, so both modes' values are in use. */
const usesColorKey = p => Boolean(!p.desktop && parseKey(p.colorModeKey ?? 'Off')?.[0]);
const fixOn = p => !p.desktop && (p.colorMode === 'Fix' || usesColorKey(p));
const enhancedOn = p => !p.desktop && (p.colorMode === 'Enhanced' || usesColorKey(p));
const colorOn = p => !p.desktop && (p.colorMode !== 'Off' || usesColorKey(p));
/** Gaze DoF needs the gaze, which the pupil shift layer publishes from the eye-tracked Quad Views focus. */
const usesGazeDof = p => Boolean(p.gazeDof && layerGaze(p));
const gVisionOn = p => Boolean(!p.desktop && p.gVision);
/** DCS's G-EFFECT option (options.lua difficulty.geffect), lower case without quotes; '' when not read. */
const dcsGEffect = () => String(state?.inventory?.dcsSettings?.['difficulty.geffect'] ?? '').replace(/"/g,'').trim().toLowerCase();
/** G-EFFECT read as None: G vision's Auto mode then does the full effect. Not read: the engine's Auto complements DCS
 *  (vrfx EffectiveGvMode with -1), so no red-out. */
const dcsGEffectNone = () => dcsGEffect() === 'none';
/** Red-out runs: G vision on and doing the full effect (Full, or Auto with G-EFFECT None). */
const redoutRuns = p => gVisionOn(p) && (p.gVisionMode === 'Full' || p.gVisionMode === 'Auto' && dcsGEffectNone());
const usesVisualRealism = p => colorOn(p) || usesGazeDof(p) || gVisionOn(p);
/** The layer publishes the gaze for the engine module (VrProfile.UsesGazePublish): eye-focus blur, G vision following the eyes. */
const usesGazePublish = p => usesGazeDof(p) || Boolean(gVisionOn(p) && p.gVisionUseGaze && layerGaze(p));
// </uses-rules>
/** DLSS is known to be off in DCS (ProfileValidation.DcsUsesDlss): neither Upscaling DLSS nor Anti-aliasing DLAA, and
 *  nothing here that Launch DCS turns it on for (Optimizations only runs neither DLSS 5 nor Foveated SR). Not read: false. */
const dcsSetting = key => String(state?.inventory?.dcsSettings?.[key] ?? '').replace(/["']/g,'').trim().toLowerCase();
const dlssOffInDcs = p => { const upscaling = dcsSetting('graphics.Upscaling'); return Boolean(upscaling && upscaling !== 'dlss' && dcsSetting('graphics.AA') !== 'dlaa' && (p.desktop || !nr(p) && !foveatedSr(p))); };
/** What keeps a feature that is on (or a whole tab) from running: [text, setting to open], else null. */
function groupNeed(id, p) {
  if (p && id === 'dlss') return dlssOffInDcs(p) ? ['DLSS is off in DCS, so these settings do nothing now. In DCS, set Anti-aliasing to DLAA or Upscaling to DLSS.'] : null;
  if (!p || p.desktop) return null; const vd = noEyes(p), quadNeed = ['Needs the bundled Quad Views.','quadViews'];
  const eyes = vd ? [NO_EYES] : p.quadViews === 'None' ? ['Needs Quad Views.','quadViews'] : ['Needs eye tracking.','gaze'];
  if (id === 'fsr') return p.quadViews === 'None' ? null : ['Works without Quad Views only.','quadViews'];
  if (id === 'far') return quad(p) ? null : quadNeed;
  if (id === 'stability') return quad(p) ? null : quadNeed;
  if (id === 'depthboost') return eyeTrackedVr(p) ? null : eyes;
  if (id === 'pupil' || id === 'dof') return layerGaze(p) ? null : eyes;
  if (id === 'dlss5') return !p.neuralRuntimePath && state && !state.savedRuntime ? ['The file nvngx_dlssnr.dll is missing.','neuralRuntimePath'] : null;
  return null;
}
/** 3D audio's own ear profile is gone: said on its tab, on a monitor too. */
function audioNeed(p) {
  const name = String(p.binauralHrtf || 'default'), missing = name.toLowerCase() !== 'default' && !(state?.hrtfSets || []).some(s => s.name.toLowerCase() === name.toLowerCase());
  return p.binauralAudio && missing ? [`The ear profile "${name}" is missing, so the generic one is used.`,'binauralHrtf'] : null;
}
/** Eye distance: what DCS renders with now. Then how to check each depth feature in flight, with the key it has. */
function renderPerceptionNotes() {
  const ipd = $('pupilIpd'), p = profile; if (!p) return;
  const mm = p.eyeDistance === 'Manual' ? p.eyeDistanceMm : !p.eyeDistance || p.eyeDistance === 'DcsCustom' ? state?.dcsCustomIpd : null, boosted = usesDepthBoost(p), shifted = usesPupilShift(p) || boosted;
  ipd.hidden = !shifted || (!mm && (!p.eyeDistance || p.eyeDistance === 'DcsCustom'));
  ipd.textContent = mm ? `DCS renders with ${mm} mm${boosted ? `, the world outside with up to ${(mm * depthMaxAt(p, mm)).toFixed(1)} mm` : ''}. DCS's own custom IPD is off while these settings are applied.`
    : `DCS renders with the headset's own eye distance${boosted ? '; Depth boost raises it while you look far' : ''}.${state?.dcsCustomIpd ? ` DCS's custom IPD (${state.dcsCustomIpd} mm) is off while these settings are applied.` : ''}`;
  const key = path => { const k = parseKey(p[path] ?? HOTKEYS[path].fallback); return k && k[0] ? keyLabel(k) : 'no key set'; };
  const lines = [['Pupil shift','pupilShiftToggleKey','look at a switch and move only your eyes. The cockpit stays still. It does not fix lens blur or edge distortion.'],
    ['Depth boost','depthBoostToggleKey','look at a distant aircraft. The world gains depth, the cockpit does not.'],
    ['Far depth','farDepthToggleKey','look at distant terrain or ships. They gain depth, the cockpit does not.']];
  const check = $('perceptionCheck'), html = lines.map(([name,path,text]) => `<li><b>${name} (${escape(key(path))}):</b> ${text}</li>`).join('');
  if (check && check.innerHTML !== html) check.innerHTML = html;
}
let pupilTimer, pupilSequence = 0, pupilStatus = null;
/** The layer's log, read again every 5 s while the page is open (it writes once a second in flight). */
async function refreshPupil() {
  clearTimeout(pupilTimer); pupilTimer = null;
  const mine = ++pupilSequence;
  try { const result = await request('pupilStatus'); if (mine === pupilSequence) { pupilStatus = result.status; renderPupil(); } }
  catch (error) { if (mine === pupilSequence) $('pupilStatus').innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
  if (PUPIL_TABS.includes(page) && mine === pupilSequence && !document.hidden) pupilTimer = setTimeout(refreshPupil, 5000);
}
const PUPIL_STATE = {'not-installed':['Not installed',''], waiting:['Ready: starts with DCS',''], working:['Working','loaded'], 'no-gaze':['No gaze','failed'], off:['Switched off',''], 'not-restored':['Check the log','failed'], disabled:['Off','']};
const DEPTH_STATE = {disabled:['Not running',''], waiting:['Ready: starts with DCS',''], working:['Working','loaded'], probing:['Waiting for both distances',''], 'no-depth':['Cannot measure where you look','failed'], 'no-scene':['Normal depth: waiting for DCS',''], 'no-gaze':['No eye tracking','failed'], off:['Switched off',''], 'no-engine':['Normal depth: waiting for Engine Optimizations',''], 'engine-stopped':['Normal depth: stopped by Engine Optimizations','']};
/** Depth boost's part of the layer's log: the current scale and what it did this flight. */
function depthStatusHtml(d) {
  if (!d) return '';
  const [label, tone] = DEPTH_STATE[d.state] || [d.state,''];
  const l = d.last, distance = m => m < 0 ? '—' : m >= 999 ? (l && l.source === 'depth' ? 'far (999 m or more)' : 'far (no convergence)') : m.toFixed(m < 10 ? 2 : 0)+' m';
  const rows = d.seconds ? [
    ['Depth now / highest this flight', l ? `×${l.scale.toFixed(2)} / ×${d.sessionMaxScale.toFixed(2)}` : '—'],
    ['Looking at', l ? `${l.fixation === 'near' ? 'the cockpit' : l.fixation === 'far' ? 'outside' : 'not known yet'} · ${distance(l.distanceM)}` : '—'],
    ['Distance read from', l ? ({depth:'the scene', vergence:'your eyes'}[l.source] || 'nothing yet') + (l.mode ? ` · ${l.mode === 'enhanced' ? 'Enhanced' : 'Realistic'}` : '') : '—'],
    ['Seconds boosted', `${d.secondsBoosted.toFixed(0)} of ${d.seconds}`],
    ['Seconds looking at the cockpit / outside', `${d.secondsNear.toFixed(0)} / ${d.secondsFar.toFixed(0)}`],
    ['Eye distance: normal / now', l ? `${l.baseIpdMm.toFixed(1)} / ${l.renderIpdMm.toFixed(1)} mm` : '—'],
    ['In-flight switch', d.hotkey ? keyLabel(parseKey(d.hotkey)) : '—'],
  ] : [];
  const report = rows.filter(([k]) => k.startsWith('Eye distance'));
  return `<h3 class="boost-section">Depth boost</h3><div class="engine-state ${tone}"><b>${escape(label)}</b><span>${escape(d.summary)}</span></div>`
    + statusRows(rows.filter(r => !report.includes(r)), report);
}
/** Rows for the status, and rows only a report needs in a closed fold. */
const statusRows = (rows, report) => (rows.length ? `<dl class="pimax-values">${rows.map(([k,v]) => `<dt>${escape(k)}</dt><dd>${escape(v)}</dd>`).join('')}</dl>` : '')
  + (report.length ? `<details class="report-details"><summary>Details for a report</summary><dl class="pimax-values">${report.map(([k,v]) => `<dt>${escape(k)}</dt><dd>${escape(v)}</dd>`).join('')}</dl></details>` : '');
const degrees = r => r ? `${r.min > 0 ? '+' : ''}${r.min.toFixed(0)}° to ${r.max > 0 ? '+' : ''}${r.max.toFixed(0)}°` : '—';
function renderPupil() {
  const s = pupilStatus, box = $('pupilStatus'); if (!box) return;
  if (!s) { box.innerHTML = '<p class="fine">Reading the status…</p>'; $('pupilLog').disabled = true; return; }
  const installed = s.state !== 'not-installed';
  const pending = profile && usesPerceptionLayer(profile) !== installed ? `<p class="fine">${usesPerceptionLayer(profile) ? 'Launch DCS installs it with this profile.' : 'Launch DCS removes it with this profile.'}</p>` : '';
  const [label, tone] = PUPIL_STATE[s.state] || [s.state,''];
  const all = s.seconds ? [
    ['Gaze range, left–right', degrees(s.sessionGazeX)], ['Gaze range, up–down', degrees(s.sessionGazeY)],
    ['Largest pupil shift', s.sessionMaxShiftMm ? s.sessionMaxShiftMm.toFixed(1)+' mm' : '—'],
    ['Seconds with eye tracking', `${s.secondsWithGaze} of ${s.seconds}`],
    ['Self-check passed', s.restoredViews == null ? '—' : s.restoredViews > 0 ? 'Yes' : 'No'],
    ['In-flight switch', s.hotkey ? keyLabel(parseKey(s.hotkey)) : '—'],
    ['Headset views turned outwards', s.last?.cantDeg != null ? s.last.cantDeg.toFixed(1)+'°, straight ahead taken between them' : '—'],
    ['Eye distance: headset / DCS renders', s.last?.runtimeIpdMm != null ? `${s.last.runtimeIpdMm.toFixed(1)} / ${s.last.renderedIpdMm.toFixed(1)} mm` : '—']
  ] : [];
  // The cant, the restored views and the eye distances matter for a report, not for flying.
  const report = all.filter(([k]) => k.startsWith('Image placed') || k.startsWith('Headset views') || k.startsWith('Eye distance')), rows = all.filter(r => !report.includes(r));
  // Open details stay open when the status is read again every 5 s.
  const open = [...box.querySelectorAll('details.report-details')].map(d => d.open);
  box.innerHTML = `<h3 class="boost-section">Pupil shift</h3><div class="engine-state ${tone}"><b>${escape(label)}</b><span>${escape(s.summary)}</span></div>${pending}`
    + s.warnings.map(w => `<p class="pimax-note warn">${escape(w)}</p>`).join('')
    + statusRows(rows, report)
    + depthStatusHtml(s.depth);
  box.querySelectorAll('details.report-details').forEach((d,i) => { d.open = Boolean(open[i]); });
  $('pupilLog').disabled = busy || !s.logPath;
}
// ---- 3D headphone audio --------------------------------------------------------------------------------------------
/** The HRTF choices: the generic set and the pilot's own (state.hrtfSets). A set the profile names that is gone stays
 *  listed as missing, so the profile keeps it (Launch DCS then uses the generic one, and Checks says so). */
function renderHrtfOptions() {
  const f = fields.find(x => x.path === 'binauralHrtf'); if (!f || !profile) return;
  const sets = state?.hrtfSets || [], value = profile.binauralHrtf || 'default';
  const options = [['default','Generic (KU100) · default'], ...sets.map(s => [s.name, s.title && s.title !== s.name ? `${s.name} · ${s.title}` : s.name])];
  if (!options.some(([v]) => v.toLowerCase() === value.toLowerCase())) options.push([value, value+' · missing']);
  const html = options.map(([v,t]) => `<option value="${escape(v)}">${escape(t)}</option>`).join('');
  if (f.input.dataset.options !== html) { f.input.dataset.options = html; f.input.innerHTML = html; }
  f.input.value = options.find(([v]) => v.toLowerCase() === value.toLowerCase())[0];
  const personal = sets.find(s => s.name.toLowerCase() === value.toLowerCase());
  // Import runs the SOFA converter every build ships (DcsVr.Cli hrtf-convert, out of process).
  $('hrtfImport').disabled = busy || !profile.binauralAudio;
  $('hrtfRemove').hidden = !personal; $('hrtfRemove').disabled = busy || !personal;
}
/** What the chosen set is, after an import or for the set selected: the conversion report in plain words. */
function hrtfReportHtml(s, fresh) {
  // The fitted radius is a Woodworth fit of the measured onsets (larger than the head itself): shown as the largest
  // time difference between the ears it stands for, not as a head size.
  const itd = Number(s.maxItdMs).toFixed(2); // HrtfSet.MaxItdMs
  return `<p><b>${escape(fresh ? `Imported "${s.name}"` : s.title || s.name)}</b>: ${s.directions} measured directions, ${(s.sampleRate/1000).toLocaleString('en-US')} kHz`
    + `${s.coverage != null ? `, ${Math.round(s.coverage*100)}% of the sphere covered` : ''}, sound reaches the two ears up to ${itd} ms apart.</p>`
    + (s.warnings?.length ? `<ul>${s.warnings.map(w => `<li>${escape(w)}</li>`).join('')}</ul>` : '<p>No warnings.</p>');
}
function renderHrtfReport() {
  const box = $('hrtfReport'); if (!box || !profile) return;
  // An import's report stays while its set is the one chosen.
  if (box.dataset.fresh && box.dataset.fresh === profile.binauralHrtf && profile.binauralAudio) return;
  delete box.dataset.fresh;
  const s = (state?.hrtfSets || []).find(x => x.name.toLowerCase() === String(profile.binauralHrtf).toLowerCase());
  box.hidden = !s || !profile.binauralAudio; box.classList.toggle('warn', Boolean(s?.warnings?.length));
  const html = s ? hrtfReportHtml(s, false) : '';
  if (box.dataset.html !== html) { box.dataset.html = html; box.innerHTML = html; }
}
/** Imports a SOFA file: the app picks it and converts it once; a name already taken asks for another here. */
async function importHrtf(name) {
  if (busy) return; setBusy(true);
  const form = $('hrtfNameForm'), box = $('hrtfReport');
  try {
    // The offline verification has no file dialog: its smoke test names a fixture file.
    const data = name ? {name} : hrtfFixture ? {fixture:hrtfFixture} : {};
    const r = await request('hrtfImport', data);
    if (r.cancelled) { form.hidden = true; return; }
    if (r.hrtfSets) state.hrtfSets = r.hrtfSets;
    if (r.needName) { form.hidden = false; $('hrtfNameLabel').textContent = r.invalid ? `${r.invalid} Name for this one:` : `You already have "${r.taken}". Name for this one:`; $('hrtfNameInput').value = r.suggested; $('hrtfNameInput').focus(); return; }
    form.hidden = true;
    if (r.refused) { box.hidden = false; box.classList.add('warn'); box.dataset.fresh = profile.binauralHrtf; box.dataset.html = ''; box.innerHTML = `<p>${escape(r.refused)}</p>`; $('status').textContent = 'The SOFA file was not imported.'; return; }
    const f = fields.find(x => x.path === 'binauralHrtf');
    profile.binauralHrtf = r.imported.name; renderHrtfOptions(); f.input.dispatchEvent(new Event('change',{bubbles:true}));
    box.dataset.fresh = r.imported.name; box.dataset.html = ''; box.hidden = false; box.classList.toggle('warn', Boolean(r.imported.warnings?.length)); box.innerHTML = hrtfReportHtml(r.imported, true);
    $('status').textContent = r.message;
  } catch (error) { showError(error); } finally { setBusy(false); updateControls(); }
}
async function removeHrtf() {
  const name = profile?.binauralHrtf; if (busy || !name || name === 'default') return;
  setBusy(true);
  try {
    const r = await request('hrtfDelete', {name}); state.hrtfSets = r.hrtfSets;
    profile.binauralHrtf = 'default'; renderHrtfOptions(); fields.find(x => x.path === 'binauralHrtf').input.dispatchEvent(new Event('change',{bubbles:true}));
    $('status').textContent = r.message;
  } catch (error) { showError(error); } finally { setBusy(false); updateControls(); }
}
let hrtfFixture = null;
let audioTimer, audioSequence = 0, audioStatus = null;
/** The module's audio lines, read again every 5 s while the page is open. */
async function refreshAudio() {
  clearTimeout(audioTimer); audioTimer = null;
  const mine = ++audioSequence;
  try { const result = await request('audioStatus'); if (mine === audioSequence) { audioStatus = result; renderAudio(); } }
  catch (error) { if (mine === audioSequence) $('audioStatus').innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
  if (page === 'audio' && mine === audioSequence && !document.hidden) audioTimer = setTimeout(refreshAudio, 5000);
}
/** DCS's speaker layout ids (options.lua sound.main_layout) as its Audio options name them (Binaural.LayoutName). */
const LAYOUT_NAMES = {'':'Auto', stereo:'Stereo', mono:'Mono', stereo_2_1:'2.1', quadraphonic:'Quadraphonic', suround_5_1:'5.1', surround_5_1:'5.1', suround_7_1:'7.1', surround_7_1:'7.1', spatial_8_1_4_4:'Spatial 8.1.4.4'};
const AUDIO_STATE = {'not-installed':['Not installed',''], disabled:['Off in this profile',''], waiting:['Ready: starts with DCS',''], running:['Running','loaded'], 'switched-off':['Switched off',''], off:['Off','failed']};
function renderAudio() {
  const box = $('audioStatus'); if (!box) return;
  const r = audioStatus, s = r?.status;
  if (!r) { box.innerHTML = '<p class="fine">Reading the status…</p>'; $('audioToggleNow').disabled = true; return; }
  const [label, tone] = s ? AUDIO_STATE[s.state] || [s.state,''] : ['Unknown',''];
  // One pending line: what Launch DCS changes takes the place of a summary that only says it is not running yet.
  const pendingText = profile && Boolean(profile.binauralAudio) !== Boolean(r.applied) ? (profile.binauralAudio ? 'Launch DCS turns it on with this profile.' : 'Launch DCS turns it off with this profile.') : '';
  const asSummary = pendingText && (!s || ['not-installed','disabled','waiting'].includes(s.state));
  const pending = pendingText && !asSummary ? `<p class="fine">${pendingText}</p>` : '';
  const key = parseKey(profile?.audioToggleKey ?? HOTKEYS.audioToggleKey.fallback), keyText = key && key[0] ? keyLabel(key) : null;
  const layout = state?.inventory?.dcsSettings?.['sound.main_layout'], layoutValue = String(layout ?? '').replace(/"/g,'').trim().toLowerCase();
  const rows = s && ['running','switched-off'].includes(s.state) ? [
    ['Sounds in 3D', s.sounds != null ? String(s.sounds) : '—'], ['CPU per sound update, slowest 1%', s.costMs != null ? s.costMs.toFixed(2)+' ms' : '—'],
    ['Ear profile', s.hrtf ? (s.hrtf === 'default' ? 'Generic (KU100)' : s.hrtf === 'personal' ? 'Your own' : s.hrtf) : '—'], ['Head tracking updated between frames', s.headTracking == null ? '—' : s.headTracking ? 'Yes' : 'No'],
    ['Sounds reduced to stay in the CPU budget', s.backoffs ? `${s.backoffs} time${s.backoffs === 1 ? '' : 's'}${s.maxObjectsNow ? ', down to '+s.maxObjectsNow : ''}` : 'No'],
    // Cockpit space, when the module said anything about it (CockpitSpaceStatus).
    ...(s.cockpitSpace?.level ? [['Cockpit space', [s.cockpitSpace.level === 'Test' ? 'Listening test' : s.cockpitSpace.level, s.cockpitSpace.level !== 'Off' && s.cockpitSpace.inside === false ? 'outside view' : null,
      s.cockpitSpace.earlyOffs ? `close reflections left out ${s.cockpitSpace.earlyOffs}× for CPU` : null].filter(Boolean).join(' · ')]] : []),
  ] : [];
  const spaceLine = s?.cockpitSpace?.summary && ['running','switched-off'].includes(s.state) ? `<p class="fine">${escape(s.cockpitSpace.summary)}</p>` : '';
  const lines = s?.lines?.length ? `<details class="report-details"><summary>Log lines</summary><pre class="log-lines">${escape(s.lines.join('\n'))}</pre></details>` : '';
  const open = [...box.querySelectorAll('details.report-details')].map(d => d.open);
  box.innerHTML = `<div class="engine-state ${tone}"><b>${escape(label)}</b><span>${escape(asSummary ? pendingText : s?.summary || 'Select DCS\'s options.lua first.')}</span></div>${pending}`
    + (profile?.binauralAudio && layout !== undefined && layoutValue !== 'stereo' ? `<p class="pimax-note">DCS's speaker layout is ${escape(LAYOUT_NAMES[layoutValue] ?? layoutValue)}. Launch DCS sets it to Stereo while 3D audio is on; Back to stock DCS puts yours back.</p>` : '')
    + (s?.hrtfFallback ? `<p class="pimax-note">Your ear profile${s.hrtfFallback === 'personal' ? '' : ` "${escape(s.hrtfFallback)}"`} could not be used (${escape(s.hrtfFallbackReason || 'refused')}), so the generic one played. Import the SOFA file again.</p>` : '')
    + statusRows(rows, []) + spaceLine + lines
    + `<p class="fine">To compare: ${keyText ? `press <kbd>${escape(keyText)}</kbd> in flight` : 'set a key under Keys and panel'}, or use the button above. Turn your head while a sound plays behind you.</p>`;
  box.querySelectorAll('details.report-details').forEach((d,i) => { d.open = Boolean(open[i]); });
  $('audioToggleNow').disabled = busy || !r.dcsRunning || !r.applied;
  $('audioToggleNow').textContent = s?.state === 'switched-off' ? 'Switch 3D audio on' : 'Switch 3D audio off';
}
async function toggleAudioNow() {
  if (busy) return;
  try { const result = await request('audioToggle'); $('status').textContent = result.message; refreshAudio(); }
  catch (error) { showError(error); }
}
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
let ranSequence = 0, ranCopy = '';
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
/** Copies the table as text; the clipboard API first, the selection copy where it is refused. */
async function copyRan() {
  if (!ranCopy) await refreshRan();
  try { await navigator.clipboard.writeText(ranCopy); }
  catch {
    const area = document.createElement('textarea'); area.value = ranCopy; area.setAttribute('readonly',''); area.className = 'copy-area';
    document.body.appendChild(area); area.select(); try { document.execCommand('copy'); } finally { area.remove(); }
  }
  const button = $('copyRan'); if (button) { button.textContent = 'Copied'; setTimeout(() => { button.textContent = 'Copy'; }, 1500); }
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
  const priority = {Normal:'Normal',AboveNormal:'Above normal',High:'High'}[profile.boostDcsPriority] || profile.boostDcsPriority;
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
      : !profile.refreshFromHeadset ? f.description : hz ? `Read from the headset: ${num(hz)} Hz.` : profile.runtime !== 'Pimax' ? 'SteamVR has no refresh rate set: this value is used.' : 'Not known now, so Match refresh sets no limit. It is read while the headset is on.'; }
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
  renderPimax(); renderFeatures(); renderSavedRuntime();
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
  const now = profile.desktop ? 'Desktop' : headsetOf(profile), wrong = !profile.desktop && Boolean(live) && live !== 'MetaLink' && !running(now), button = $('routeButton');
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
  otherLine.textContent = !otherLine.hidden ? `Your OpenXR runtime is ${other}. Engine Optimizations and CPU Boost work with it; the VR features need Pimax Play, SteamVR, Virtual Desktop or Meta Horizon Link.` : '';
}
/** VectorXR is registered and on in Windows (a line of OtherLayers.AddOns): Keep VectorXR head rotation shows only then,
 *  or while it is on, so it can be turned off. */
const vectorXrFound = () => (state?.addOns ?? []).some(a => a.name.toUpperCase() === 'XR_APILAYER_DIENERTECH_VECTORXR');
/** VR add-ons: the other programs' OpenXR layers (OtherLayers.AddOns) and the Off for DCS switches. */
function renderAddOns() {
  const list = $('addOnList'); if (!list) return;
  const items = state?.addOns ?? [], off = new Set((profile.layersOffForDcs ?? []).map(n => n.toLowerCase()));
  const html = !items.length ? '<p class="fine">None found. Kneeboards, head rotation and similar programs show up here.</p>'
    : items.map(a => `<div class="addon-row ${escape(a.state)}"><div class="addon-text"><b>${escape(a.title)}</b><span class="fine">${escape(a.note)}</span></div>`
      + (a.canTurnOff ? `<label class="addon-off"><input type="checkbox" class="switch" role="switch" data-off="${escape(a.name)}"${off.has(a.name.toLowerCase()) ? ' checked' : ''}${busy ? ' disabled' : ''} aria-label="${escape(a.title)}: off for DCS"><span>Off for DCS</span></label>` : '') + '</div>').join('');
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
      : ['Headset',n(hz)+' Hz' + (profile.refreshFromHeadset && state?.headsetRefresh ? ' · '+escape(state.headsetRefresh.source) : ''),fg ? `Up to ${n(cap === null ? hz : Math.min(hz,cap*multiplier))} FPS with generated frames.` : 'Set this refresh rate in ' + routeOf(profile).software + '.']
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
const derivedField = k => /^uses[A-Z]/.test(k) || ['quadSaccadeLeadMs','quadSaccadeHoldMs','quadSaccadeMaxExtend','depthBoostActiveMax','neuralEdgeFeather','boostHelperElevated'].includes(k);
/** Settings profile.json holds only when set ([JsonIgnore(WhenWritingDefault)] in Models.cs), each with the default a
 *  missing key means: the default written out compares equal to the key left out. */
const SAVED_WHEN_SET = {developerOptions:false,questPro:false,steamVrHeadset:false,metaLink:false,frameGenSkyOcclusion:false,frameGenCover:false,frameGenHudGuard:false,frameGenEdgeChoice:false,frameGenMaskBand:false};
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
// ---- Live mode: while DCS runs, settings its components re-read in flight are written at once -------------------------
// The backend sends the live settings of the applied profile (state.liveFields, from LiveSettings in C#); the page only
// tags those fields and sends the draft a moment after the last edit. Everything else waits for the next launch.
// liveBase: the settings last sent. liveWaits: those of them that DCS does not have (the app's own answer), so they stay
// listed for the next launch.
let liveOn = true, liveTimer = null, liveBase = null, liveWaits = new Set(), liveBusy = null, liveAgain = false, liveStatus = '';
const liveMode = () => Boolean(state?.dcsRunning && state.launchReady && liveOn);
const liveSet = () => new Set(state?.liveFields || []);
const LIVE_HITCH = new Set(['neuralIntensity','neuralLocalTone','neuralLocalStructure','neuralSkinStructure','neuralStyle','neuralModel','neuralAutomaticMask','neuralUiCorrection','nvidiaFlowScale','bidirectionalFlow']);
function renderLive() {
  const on = liveMode(), set = liveSet();
  document.body.classList.toggle('live-mode', on);
  fields.forEach(f => f.element.classList.toggle('live-field', set.has(f.prop)));
  // While DCS flies with these settings each one says whether it changes at once.
  const flying = Boolean(state?.dcsRunning && state.launchReady);
  fields.forEach(f => { const tag = $('live-'+f.path); if (!tag) return; const now = set.has(f.prop) && liveOn; tag.hidden = !flying || f.path === 'dcs' || f.path === 'options'; tag.textContent = now ? 'Live' : 'Next launch'; tag.classList.toggle('now', now); });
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
// DCS can start or close outside the app: Launch and Restore lock while it runs.
async function pollDcs() {
  if (!state || busy || document.hidden) return;
  try { const {dcsRunning, dcsStuck, dcsStuckIds, vramLine, launchNotice, dcsSettings} = await request('dcsStatus');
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
    state.dcsRunning = dcsRunning; liveOn = true; liveBase = null; liveWaits = new Set(); liveStatus = '';
    // DCS starting or closing makes an older error stale, and the scan's DCS row and "DCS is closed" check too.
    $('statusDot').classList.remove('error'); statusByMode = true;
    if (state.inventory) state.inventory.dcsRunning = dcsRunning;
    if (state.readiness?.checks) state.readiness.checks = state.readiness.checks.filter(c => c.id !== 'closed');
    followFlight(); updateControls(); renderPage();
    sendChangedSoon(true); renderOriginals(); updateWorkflow(); renderDashboard(); renderInventory(); renderChecks(); loadFlight(dcsRunning ? 0 : 3000); loadNotices(); } } catch { }
}
setInterval(pollDcs, 4000);
// Back from the taskbar: what happened to DCS meanwhile is shown at once, not at the next turn of the timer. The Engine,
// Pupil and Audio pages stop re-reading their status while the window is hidden, and read it again when it comes back.
document.addEventListener('visibilitychange', () => {
  if (document.hidden) { clearTimeout(engineTimer); clearTimeout(pupilTimer); clearTimeout(audioTimer); engineTimer = pupilTimer = audioTimer = null; return; }
  pollDcs();
  if (!profile) return;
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
  // The other add-ons' lines open their card (Keep VectorXR head rotation sits in it; hidden, the card itself is shown).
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
  'boost-choice':['CPU Boost',{page:'boost',label:'Open'}], 'engine-prefetch':['Terrain prefetch fix',{reveal:'boostPrefetch',label:'Open'}], 'monitor-mode':['Monitor mode',{reveal:'flightDisplayMode',label:'Open'}], 'boost-high-priority':['DCS priority',{reveal:'boostDcsPriority',label:'Open'}],
  'framegen-factor':['Generated frames',{reveal:'frameGenFactor',label:'Open'}], 'flow-preset':['Motion quality',{reveal:'flowPreset',label:'Open'}], 'flow-scale':['Motion resolution',{reveal:'nvidiaFlowScale',label:'Open'}],
  'fps-mode':['Frame limit',{reveal:'fpsLimit',label:'Open'}], 'fps-under-target':['Frame limit',{reveal:'fpsLimit',label:'Open'}], 'adaptive-cadence-cap':['Frame limit',{reveal:'fpsLimit',label:'Open'}],
  'refresh-rate':['Refresh rate',{reveal:'refreshFromHeadset',label:'Open'}], 'external-limiters':['Other FPS limits',null], 'runtime-reprojection':['Motion smoothing',null], 'native-quad-buffer':['Smoothness buffer',{reveal:'frameGenDeepPipeline',label:'Open'}],
  'route-mismatch':['Headset',{page:'setup',label:'Open'}], 'steamvr-not-found':['SteamVR',{guide:'steamvr',label:'Guide'}],
  'gaze-bridge-missing':['Eye tracking',{guide:'gaze',label:'Guide'}], 'runtime':['OpenXR runtime',{page:'setup',label:'Open'}],
  'active-backup':['Applied profile',{page:'recovery',label:'Stock DCS'}], 'deployment':['Files and components',{page:'diagnostics',label:'Review',review:true}],
  'write-access':['Write access to game folders',{action:'grantWriteAccess',label:'Grant access'}], 'write-blocked':['Write access to game folders',null],
  'dlss-gpu':['DLSS 5 graphics card',{page:'dlss',label:'Open'}], 'framegen-gpu':['Frame generation graphics card',{reveal:'frameGen',label:'Open'}],
  'foreign-dxgi':['Another program\'s dxgi.dll',null], 'graphics-addon':['Graphics add-on in DCS',null],
  'tobii-paused':['Desktop Tobii',{action:'resumeTobii',label:'Start Tobii'}],
  'pupil-gaze':['Pupil shift',{page:'pupil',label:'Open'}], 'pupil-radius':['Pupil shift',{reveal:'pupilShiftEyeRadiusMm',label:'Open'}], 'pupil-image':['Pupil shift',{reveal:'pupilShiftVirtualImageM',label:'Open'}],
  'periphery-stability-strength':['Periphery stability',{reveal:'peripheryStabilityStrength',label:'Open'}], 'periphery-stability-provider':['Periphery stability',{page:'foveation',label:'Open'}], 'far-depth-needs':['Far depth',{page:'pupil',label:'Open'}], 'dcs-msaa':['DCS anti-aliasing',null], 'dcs-mirrors-fg':['DCS mirrors',null],
  'pupil-hotkey':['Pupil shift key',{reveal:'pupilShiftToggleKey',label:'Open'}], 'pupil-hotkey-dcs':['Pupil shift key',{reveal:'pupilShiftToggleKey',label:'Open'}],
  'depth-gaze':['Depth boost',{page:'pupil',label:'Open'}], 'depth-max':['Depth boost',{reveal:'depthBoostMax',label:'Open'}], 'depth-near':['Depth boost',{reveal:'depthBoostNearM',label:'Open'}],
  'depth-mode':['Depth boost',{reveal:'depthBoostMode',label:'Open'}], 'depth-realistic-max':['Depth boost',{reveal:'depthBoostRealisticMax',label:'Open'}], 'depth-far':['Depth boost',{reveal:'depthBoostFarStartM',label:'Open'}],
  'depth-hotkey':['Depth boost key',{reveal:'depthBoostToggleKey',label:'Open'}], 'depth-hotkey-dcs':['Depth boost key',{reveal:'depthBoostToggleKey',label:'Open'}],
  'color-hotkey':['Color mode key',{reveal:'colorModeKey',label:'Change'}], 'color-hotkey-dcs':['Color mode key',{reveal:'colorModeKey',label:'Change'}],
  'fg-mode-hotkey':['Frame generation key',{reveal:'frameGenModeKey',label:'Change'}], 'fg-mode-hotkey-dcs':['Frame generation key',{reveal:'frameGenModeKey',label:'Change'}], 'fg-key-cap':['Frame limit',{reveal:'fpsLimit',label:'Open'}], 'visual-gaze':['Eye-focus blur',{page:'foveation',label:'Open'}],
  'foveated-fg-needs':['Foveated frame generation',{reveal:'frameGenFoveated',label:'Open'}],

  'focus-preset':['Focus DLSS preset',{reveal:'focusDlssPreset',label:'Open'}],
  'periphery-preset':['Periphery DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}], 'periphery-preset-needs':['Periphery DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}],
  'periphery-preset-dlss':['DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}], 'dlss-improvements-dlss':['DLSS improvements',{reveal:'dlssImprovements',label:'Open'}], 'fg-dlss-improvements-off':['DLSS improvements',{reveal:'dlssImprovements',label:'Open'}], 'nvidia-dlss-preset':['NVIDIA DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}],
  'neural-area':['DLSS 5 area',{reveal:'neuralFocusArea',label:'Open'}], 'neural-depth':['Depth direction',{reveal:'neuralDepth',label:'Open'}],
  'fovea-width':['Focus width in stereo',{reveal:'foveaWidth',label:'Open'}], 'fovea-height':['Focus height in stereo',{reveal:'foveaHeight',label:'Open'}], 'peripheral-scale':['Periphery resolution',{reveal:'pimaxPeripheral',label:'Open'}],
  'foveated-sr-periphery':['Super Resolution periphery',{reveal:'foveatedDlssPeripheralScale',label:'Open'}], 'foveated-sr-center-preset':['Focus preset',{reveal:'foveatedDlssCenterPreset',label:'Open'}],
  'foveated-sr-periphery-preset':['Periphery preset',{reveal:'foveatedDlssPeripheryPreset',label:'Open'}], 'quad-focus-scale':['Focus resolution',{reveal:'quadFocusScale',label:'Open'}], 'quad-sharpening':['Focus sharpening',{reveal:'quadSharpening',label:'Open'}], 'quad-periphery-contrast':['Periphery contrast',{reveal:'quadPeripheryContrast',label:'Open'}], 'quad-edge-blend':['Focus edge blending',{reveal:'quadEdgeBlend',label:'Open'}], 'quad-gaze-glide':['Smooth small gaze movements',{reveal:'quadGazeGlideMs',label:'Open'}], 'quad-head-yaw-gain':['Horizontal gain',{reveal:'quadHeadYawGain',label:'Open'}], 'quad-head-pitch-gain':['Vertical gain',{reveal:'quadHeadPitchGain',label:'Open'}], 'quad-head-yaw-deadzone':['Horizontal dead zone',{reveal:'quadHeadYawDeadzone',label:'Open'}], 'quad-head-pitch-deadzone':['Vertical dead zone',{reveal:'quadHeadPitchDeadzone',label:'Open'}], 'quad-focus-fade-in':['Focus fade-in',{reveal:'quadFocusFadeIn',label:'Open'}], 'quad-band-match':['Match brightness at the edge',{reveal:'quadBandMatch',label:'Open'}], 'neural-scale':['Working scale',{reveal:'neuralWorkingScale',label:'Open'}], 'neural-intensity':['Intensity',{reveal:'neuralIntensity',label:'Open'}], 'neural-local-tone':['Local contrast',{reveal:'neuralLocalTone',label:'Open'}], 'neural-local-structure':['Fine detail',{reveal:'neuralLocalStructure',label:'Open'}], 'neural-skin-structure':['Skin detail',{reveal:'neuralSkinStructure',label:'Open'}], 'neural-color':['Color strength',{reveal:'neuralColorStrength',label:'Open'}], 'neural-transfer':['Transfer strength',{reveal:'neuralTransferStrength',label:'Open'}], 'neural-paper-white':['White level',{reveal:'neuralPaperWhiteScale',label:'Open'}], 'neural-motion-x':['Horizontal motion scale',{reveal:'neuralMotionScaleX',label:'Open'}], 'neural-motion-y':['Vertical motion scale',{reveal:'neuralMotionScaleY',label:'Open'}], 'rendered-fps-cap':['Custom limit',{reveal:'renderedFpsCap',label:'Open'}], 'far-depth-hotkey':['Far depth key',{reveal:'farDepthToggleKey',label:'Change'}], 'far-depth-hotkey-dcs':['Far depth key',{reveal:'farDepthToggleKey',label:'Change'}], 'far-depth-preset':['Far depth',{reveal:'farDepthPreset',label:'Open'}], 'schema':['Profile file',null], 'profile-id':['Profile name',null], 'profile-name':['Profile name',null], 'enum':['Profile file',null]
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
// ---- Last flight: read from the logs once DCS has exited --------------------------------------------------------------
let flightTimer, flightSequence = 0;
function loadFlight(delay = 0) {
  clearTimeout(flightTimer);
  flightTimer = setTimeout(async () => {
    const mine = ++flightSequence;
    try { const result = await request('lastFlight'); if (mine === flightSequence) { flight = result; renderFlight(); renderFeatures(); } } catch { }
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
  if (f.framegen) {
    // Seconds at each level; 1× is full rate with generation paused (adaptive cadence).
    const g = f.framegen, total = (g.seconds1x || 0) + g.seconds2x + g.seconds3x;
    // With frame generation only when needed, the 1× share is the time DCS kept up on its own: no generated frames ("None").
    const parts = [['None',g.seconds1x || 0],['2×',g.seconds2x],['3×',g.seconds3x]].filter(([,v]) => v > 0);
    // Cadence on without any 1× time (DCS never kept up) is still "Only when needed", not Auto.
    const one = g.seconds1x || 0, mode = g.cadence || one ? 'Only when needed' : g.adaptive ? 'Auto' : 'Fixed';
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
  if (f.dlss5) rows.push(['DLSS 5',f.dlss5.state === 'ran' ? 'Ran' : f.dlss5.state === 'failed' ? 'Failed' : 'Not started',f.dlss5.state === 'failed' ? f.dlss5.error : [f.dlss5.version ? 'runtime '+f.dlss5.version : f.dlss5.state === 'ran' ? null : 'no 3D scene reached', f.dlss5.toggles ? `toggled ${f.dlss5.toggles}×, ${f.dlss5.onAtExit ? 'on' : 'off'} at exit` : null].filter(Boolean).join(' · '),f.dlss5.state === 'failed']);
  if (f.boost) rows.push(['CPU Boost',f.boost.state === 'restored' ? 'Restored' : f.boost.state === 'running' ? 'Running' : f.boost.state,`${f.boost.moved} apps moved, ${f.boost.restored} restored`+(f.boost.errors.length ? ` · ${f.boost.errors.length} need admin rights` : ''),f.boost.errors.length > 0]);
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
  if (f.cap && f.cap.reports && f.cap.cappedReports / f.cap.reports >= 0.5 && !f.framegen && f.cap.divider !== 1)
    rows.push(['Frame rate held',f.cap.fps ? `${capFps(f.cap.fps)} FPS` : 'Capped',`${share(f.cap.cappedReports/f.cap.reports)} of the flight`+(f.cap.refreshHz && f.cap.divider ? ` at ${fmt(f.cap.refreshHz)} Hz / ${f.cap.divider}` : '')+' by the headset software (motion smoothing). CPU and GPU had room to spare, so optimizations cannot raise it. Turn off motion smoothing or raise the refresh rate to go higher.',true]);
  // Eye tracking that did not reach the bundled Quad Views: once the desktop Tobii software has taken the headset's
  // tracker, only a headset restart gives it back.
  if (f.eyeTracking && eyeTrackedVr(profile) && profile.quadViews === 'QuadViewsFoveated')
  {
    const came = f.eyeTracking.supported && !f.eyeTracking.noGaze, fix = {SteamVr:'Turn on eye tracking in the headset\'s software and share it with SteamVR. Without an eye tracker, set Focus movement to Fixed.',
      MetaLink:'Eye tracking over Link needs a Quest Pro and a Meta developer account. Otherwise set Focus movement to Fixed.',
      QuestPro:'Turn on Forward tracking data to PC in Virtual Desktop, then start DCS again.'}[headsetOf(profile)]
      ?? 'Restart the headset in Pimax Play, then start DCS again. Desktop Tobii software can hold its eye tracker.';
    rows.push(['Eye tracking',came ? 'Reached Quad Views' : f.eyeTracking.supported ? 'No gaze arrived' : 'Did not reach Quad Views',came ? 'The focus area followed your eyes.' : 'The focus area stayed in the center. '+fix,!came]);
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
  if (f.frameTime) cells.push([fmt(f.frameTime.p50Ms,1)+' ms','typical DCS frame time','',f.headset ? null : `${fmt(f.frameTime.p50Ms,1)} ms DCS frame time`]);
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
// ---- First-start tour -----------------------------------------------------------------------------------------------
const TOUR = [
  {title:'DCS Control', text:'It writes your settings into DCS, starts it and puts everything back when you want.'},
  {target:'#routeButton', title:'Headset', text:'Choose your headset, or Optimizations only for a monitor or any other headset.'},
  {target:'#featureList', title:'Features', text:'Switch a feature on or off. Its name opens its settings.'},
  {target:'#presetButton', title:'Settings', text:'Presets keep several setups. The number shows what changed since the last launch.'},
  {target:'#searchOpen', title:'Search', text:'Ctrl+K finds every setting, also by words like stutter or dark.'},
  {target:'#launch', title:'Launch DCS', text:'Start DCS here, so your settings are in the flight.'},
  {target:'#nav-help', title:'Help', text:'Checks, problem reports, updates and the way back to stock DCS.'}
];
let tourStep = 0;
function tourSeen(set) { try { if (set) localStorage.setItem('dcsControlTourSeen', '1'); return localStorage.getItem('dcsControlTourSeen') === '1'; } catch { return true; } }
function renderTour() {
  const step = TOUR[tourStep];
  document.querySelectorAll('.tour-target').forEach(e => e.classList.remove('tour-target'));
  const target = step.target ? document.querySelector(step.target) : null;
  // A target inside a page (the features on Home) opens that page first.
  const holder = target?.closest('.page'); if (holder?.hidden) navigate(holder.id.replace(/^page-/,''));
  if (target && !target.hidden) { target.classList.add('tour-target'); target.scrollIntoView({block:'nearest'}); }
  $('tourCount').textContent = `${tourStep + 1} of ${TOUR.length}`;
  $('tourTitle').textContent = step.title; $('tourText').textContent = step.text;
  $('tourBack').hidden = tourStep === 0; $('tourNext').textContent = tourStep === TOUR.length - 1 ? 'Done' : 'Next';
}
// Seen once it opens: closing the app mid-tour does not start it again (Take the tour again does).
function openTour() { tourStep = 0; tourSeen(true); renderTour(); if (!$('tourDialog').open) $('tourDialog').show(); $('tourNext').focus(); }
function closeTour() { document.querySelectorAll('.tour-target').forEach(e => e.classList.remove('tour-target')); tourSeen(true); if ($('tourDialog').open) $('tourDialog').close(); }
function initializeTour() {
  $('tourNext').addEventListener('click', () => { if (tourStep >= TOUR.length - 1) closeTour(); else { tourStep++; renderTour(); } });
  $('tourBack').addEventListener('click', () => { if (tourStep > 0) { tourStep--; renderTour(); } });
  $('tourSkip').addEventListener('click', closeTour);
  // Non-modal, so Esc is not handled by the dialog itself; a modal dialog above it takes Esc first.
  document.addEventListener('keydown', e => { if (e.key === 'Escape' && $('tourDialog').open && !document.querySelector('dialog[open]:modal')) closeTour(); });
  $('tourOpen').addEventListener('click', openTour);
}
function revealSetting(f) {
  if (!f) return; if ($('searchDialog').open) $('searchDialog').close(); navigate(f.page);
  // Focus values that follow Pimax Play are shown in the Pimax block instead of the hidden fields.
  const target = f.element.hidden ? (f.page === 'quad' ? $('pimaxFovea') : $('group-'+f.group)) : f.element;
  for (let box = target.closest('details'); box; box = box.parentElement.closest('details')) box.open = true;
  // A folded list opens, so the found setting shows its programs.
  if (f.listSummary && f.input.hidden && !f.element.hidden) openList(f, true);
  target.scrollIntoView({block:'center'}); target.classList.remove('highlight'); void target.offsetWidth; target.classList.add('highlight');
  // A segmented choice takes focus on its selected option (the select under it is hidden).
  const focusTarget = f.segments ? f.segments.buttons.find(b => b.getAttribute('aria-checked') === 'true' && !b.disabled) || f.segments.buttons.find(b => !b.disabled) : f.picker ?? f.input;
  if (!f.element.hidden && !f.input.disabled && focusTarget) { if (!['INPUT','BUTTON','SELECT','TEXTAREA'].includes(focusTarget.tagName)) focusTarget.tabIndex = -1; focusTarget.focus({preventScroll:true}); }
}
// ---- Updates and What's new ----------------------------------------------------------------------------------------
let updates = null, updateBannerHidden = false, updateError = null, updatePolling = false, updateNotesShown = null;
const shortVersion = v => String(v || '').split('-')[0];
const sizeText = bytes => bytes >= 1048576 ? (bytes/1048576).toFixed(1)+' MB' : Math.max(1,Math.round((bytes || 0)/1024))+' KB';
/** Release notes as plain text: paragraphs, headings and (nested) bullet lists built with text nodes, never innerHTML,
 *  because the notes are untrusted text from GitHub. **bold** shows bold; code marks and links show as their text. */
function notesFragment(markdown) {
  // Release notes as text, never as markup: every node is built here and filled with textContent. The notes' own shape
  // gives the layout: a paragraph that opens with a bold sentence ("**Presets.** A new page…") is an entry with that
  // sentence as its title, a bold line ending in a colon on its own ("**Fixes:**") is a section, the rest is plain
  // paragraphs and bullets. `code` keeps its look; a link shows its text only.
  const out = document.createDocumentFragment(); let lists = [], para = null;
  const inline = (el, text) => {
    const plain = text.replace(/\[([^\]]+)\]\([^)\s]*\)/g,'$1');
    plain.split(/(\*\*.+?\*\*|`[^`]*`)/).forEach(part => {
      if (!part) return;
      const bold = /^\*\*(.+)\*\*$/.exec(part), code = /^`([^`]*)`$/.exec(part);
      if (bold) { const b = document.createElement('b'); b.textContent = bold[1]; el.append(b); }
      else if (code) { const c = document.createElement('code'); c.textContent = code[1]; el.append(c); }
      else el.append(document.createTextNode(part));
    });
    return el;
  };
  const element = (tag, className) => { const el = document.createElement(tag); if (className) el.className = className; return el; };
  for (const raw of String(markdown ?? '').replace(/\r/g,'').split('\n')) {
    const line = raw.replace(/\s+$/,'');
    if (!line.trim()) { lists = []; para = null; continue; }
    const bullet = /^(\s*)[-*+]\s+(.*)$/.exec(line), heading = /^#{1,6}\s+(.*)$/.exec(line);
    if (bullet) {
      let depth = Math.min(Math.floor(bullet[1].length / 2), 3); while (depth && !lists[depth-1]) depth--;
      lists.length = depth + 1; para = null;
      if (!lists[depth]) { const ul = document.createElement('ul'); (depth ? lists[depth-1].lastElementChild : out).append(ul); lists[depth] = ul; }
      lists[depth].append(inline(document.createElement('li'), bullet[2]));
    }
    else if (heading) { lists = []; para = null; out.append(inline(element('h3','note-section'), heading[1])); }
    else if (lists.length && /^\s/.test(line)) inline(lists[lists.length-1].lastElementChild, ' ' + line.trim());
    else if (para) inline(para, ' ' + line.trim());
    else {
      lists = []; const text = line.trim(), section = /^\*\*([^*]+):\*\*$/.exec(text), entry = /^\*\*([^*]+?)[.:]\*\*\s+(\S.*)$/.exec(text);
      if (section) { const h = element('h3','note-section'); h.textContent = section[1]; out.append(h); para = null; }
      else if (entry) {
        const item = element('div','note-item'), title = element('b','note-title'); title.textContent = entry[1];
        para = inline(document.createElement('p'), entry[2]); item.append(title, para); out.append(item);
      }
      else { para = inline(document.createElement('p'), text); out.append(para); }
    }
  }
  return out;
}
/** The banner on Home, the dot on the rail's version, the Updates card (Diagnostics) and the open update dialog. */
function renderUpdates() {
  const u = updates, next = u?.update;
  $('updateBanner').hidden = !next || updateBannerHidden;
  if (next) $('updateBannerText').textContent = `DCS Control ${next.short} is available`;
  $('railUpdate').hidden = !next;
  $('appVersionButton').title = next ? `DCS Control ${next.short} is available. Click for what's new in this version.` : "What's new in this version";
  $('updateAuto').checked = Boolean(u?.enabled);
  const checked = u?.checkedAt ? ` Checked ${new Date(u.checkedAt).toLocaleString('en-GB')}.` : '';
  $('updateCheckStatus').textContent = !u ? '' : u.checking ? 'Checking GitHub…' : next ? `DCS Control ${next.short} is available.${checked}` : u.error ? u.error + checked
    : u.checkedAt ? `You have the latest version (${shortVersion(u.current)}).${checked}` : u.enabled ? 'Not checked yet.' : 'Automatic checks are off. Check now still asks GitHub.';
  $('updateCheckNow').disabled = Boolean(u?.checking || u?.installing);
  renderRollback();
  if ($('updateDialog').open) renderUpdateDialog();
}
function renderUpdateDialog() {
  const u = updates, next = u?.update;
  $('updateTitle').textContent = next ? `DCS Control ${next.short}` : 'DCS Control';
  $('updateMeta').textContent = next ? `Installed: ${shortVersion(u.current)}` + (next.published ? ` · released ${new Date(next.published).toLocaleDateString('en-GB')}` : '') + (next.bytes ? ` · ${sizeText(next.bytes)}` : '') : 'No update is available.';
  if (updateNotesShown !== (next?.version ?? null)) { $('updateNotes').replaceChildren(notesFragment(next ? next.notes || 'No release notes.' : '')); updateNotesShown = next?.version ?? null; }
  $('updatePortable').hidden = !next || !u.portable;
  if (next && u.portable) $('updatePortable').textContent = `This copy runs from ${u.appFolder}. The update installs DCS Control in ${u.installFolder}, with Start menu and desktop shortcuts; afterwards you can delete ${u.appFolder}. Your profiles and backups stay where they are.`;
  const d = u?.downloaded, progress = $('updateProgress');
  $('updateProgressRow').hidden = !u?.installing && !d;
  if (d?.total) progress.value = Math.min(1, d.done / d.total); else progress.removeAttribute('value');
  $('updateProgressText').textContent = d ? sizeText(d.done) + (d.total ? ' of ' + sizeText(d.total) : '') : 'Starting…';
  $('updateStatus').textContent = updateError || u?.message || (next && !next.canInstall ? 'This release has no installer to download: open its release page.' : '');
  $('updateStatus').classList.toggle('error', Boolean(updateError));
  $('updateInstall').disabled = !next?.canInstall || Boolean(u?.installing) || busy;
  // While downloading, closing the dialog cancels the download; once the setup runs there is nothing left to cancel.
  $('updateLater').textContent = u?.handedOff ? 'Close' : u?.installing ? 'Cancel download' : 'Later';
}
/** Asks the backend (at start: only when checks are on and the last check is over 6 hours old; Check now: always). */
async function checkUpdates(force) {
  if (updates) { updates.checking = true; renderUpdates(); }
  try { updates = await request('updateCheck',{force}); }
  catch (error) { if (updates) updates.error = error.message; }
  finally { if (updates) updates.checking = false; renderUpdates(); }
}
async function setUpdateChecks(on) {
  try { updates = await request('updateSettings',{checkForUpdates:on}); } catch (error) { showError(error); }
  renderUpdates();
}
function openUpdateDialog(start) {
  if (!updates?.update) return;
  updateError = null; renderUpdateDialog();
  if (!$('updateDialog').open) $('updateDialog').showModal();
  if (start && updates.update.canInstall) installUpdate();
}
/** Download, signature check and hand-over to the setup; the backend closes DCS Control once the setup runs. */
async function installUpdate() {
  if (!updates?.update?.canInstall || updates.installing) return;
  if (busy) { updateError = 'Finish the current operation first, then update.'; renderUpdateDialog(); return; }
  updateError = null; updates.installing = true; updates.downloaded = null; renderUpdateDialog();
  updatePolling = true;
  const poll = setInterval(() => request('updateStatus').then(r => { if (updatePolling) { updates = r; renderUpdates(); } }).catch(()=>{}), 300);
  try { const r = await request('updateInstall'); updatePolling = false; updates = r; }
  catch (error) { updatePolling = false; updateError = error.message; try { updates = await request('updateStatus'); } catch { updates.installing = false; } }
  finally { updatePolling = false; clearInterval(poll); renderUpdates(); renderUpdateDialog(); }
}
// Go back: the version this installation replaced, one step, from the Updates card. Asked once, in place (like End DCS).
let rollbackArmed = false, rollbackError = null, rollbackDone = null;
function renderRollback() {
  const u = updates, r = u?.rollback, button = $('rollbackButton'), text = $('rollbackText'); if (!button) return;
  const going = Boolean(u?.rollingBack), name = r?.short || 'the previous version';
  // Cancel stops it only until DCS is put back to stock (the backend says when: cancellable).
  const committed = going && (Boolean(u?.handedOff) || u?.cancellable === false);
  button.disabled = !r?.available || busy || committed || (Boolean(u?.installing) && !going);
  button.textContent = committed ? 'Going back…' : going ? 'Cancel' : rollbackArmed ? `Go back to ${name}? Click again` : `Go back to ${name}`;
  const sentence = `DCS goes back to stock and DCS Control restarts as ${r?.short || 'the version before'} with ${r?.fresh ? 'its default settings' : 'the settings you had then'}. Settings and presets made since are kept and come back when you update again, unless a preset with the same name exists by then.`;
  text.textContent = rollbackError || (going && u.message) || rollbackDone || (!r ? '' : !r.available ? r.reason : rollbackArmed ? sentence : 'The previous version can be put back.');
  text.classList.toggle('error', Boolean(rollbackError));
}
async function goBack() {
  if (!updates?.rollback?.available || updates.installing) return;
  if (busy) { rollbackError = 'Finish the current operation first, then go back.'; renderRollback(); return; }
  rollbackError = rollbackDone = null; updates.installing = updates.rollingBack = true; updates.downloaded = null; updates.message = 'Looking for the earlier version…'; renderUpdates();
  updatePolling = true;
  const poll = setInterval(() => request('updateStatus').then(r => { if (updatePolling) { updates = r; renderUpdates(); } }).catch(()=>{}), 300);
  try { const r = await request('updateRollback'); updatePolling = false; updates = r; rollbackDone = r.message; }
  catch (error) {
    updatePolling = false; rollbackError = error.message; updates.installing = updates.rollingBack = false;
    try { updates = await request('updateStatus'); } catch { }
    // DCS may be back to stock already: the page shows what is applied now.
    if (!busy) run('refresh').catch(()=>{});
  }
  finally { updatePolling = false; clearInterval(poll); renderUpdates(); }
}
document.addEventListener('click', e => {
  if (!e.target.closest('[data-rollback]')) { if (rollbackArmed) { rollbackArmed = false; renderRollback(); } return; }
  if (updates?.rollingBack) { if (!updates.handedOff && updates.cancellable !== false) request('updateCancel').catch(()=>{}); return; }
  if (!rollbackArmed) { rollbackArmed = true; rollbackError = rollbackDone = null; renderRollback(); return; }
  rollbackArmed = false; goBack();
});
/** This version's section of the release notes: once at the first start after an update, and from the rail's version. */
async function showWhatsNew(startup) {
  try {
    const r = await request('whatsNew',{startup, feature:UI.introduction?.id});
    if (!r.show) return false;
    if (r.introduce && !(profile?.desktop && UI.groups[UI.introduction.group].vr)) { openIntroduction(); return true; }
    $('whatsNewTitle').textContent = `What's new in DCS Control ${r.short}`;
    $('whatsNewNotes').replaceChildren(notesFragment(r.notes || 'This copy has no release notes. They are on the Releases page on GitHub.'));
    if (!$('whatsNewDialog').open) $('whatsNewDialog').showModal();
    return true;
  } catch (error) { if (!startup) showError(error); return false; }
}
/** The support note on Home, at most once a month (the app decides when), closed with one click. */
let supportPrompt = false;
async function showSupport() {
  try { if ((await request('support',{startup:true})).show) { supportPrompt = true; renderHomeSide(); } } catch {}
}
function renderSupportPrompt() { $('supportBanner').hidden = !supportPrompt; }
function closeSupportPrompt(off) { supportPrompt = false; renderSupportPrompt(); if (off) request('supportOff').catch(showError); }
// ---- Help's cards: what's new, the video and a tip ------------------------------------------------
// The links come from ui\links.json through the app (no network, no page of its own): the page only learns which are set.
let homeLinks = {urls:{}, video:null, tips:[]}, homeNews = null, homeTip = 0;
const linkSet = key => Boolean(homeLinks.urls?.[key]);
const hiddenCards = () => { try { return new Set(JSON.parse(localStorage.getItem('homeHiddenCards') || '[]')); } catch { return new Set(); } };
function setHiddenCards(set) { try { localStorage.setItem('homeHiddenCards', JSON.stringify([...set])); } catch {} renderHomeSide(); }
/** The first bullets of this version's release notes: their bold names, Added first ("Changed:" and "Fixed:" say so). */
function newsBullets(markdown) {
  const out = []; let section = '';
  for (const line of String(markdown ?? '').replace(/\r/g,'').split('\n')) {
    const heading = /^#{1,6}\s+(.*)$/.exec(line); if (heading) { section = heading[1].trim().toLowerCase(); continue; }
    if (!['new','added','changed','fixed'].includes(section)) continue;
    const bold = /^\s*[-*+]\s+\*\*([^*]+?)\*\*/.exec(line); if (!bold) continue;
    const name = bold[1].replace(/[.:]$/,'').trim(), text = section === 'changed' ? 'Changed: ' + name : section === 'fixed' ? 'Fixed: ' + name : name;
    if (!out.some(o => o.endsWith(name))) out.push(text);
    if (out.length >= 4) break;
  }
  return out;
}
async function loadHomeSide() {
  try { homeLinks = await request('supportLinks'); } catch { }
  try { const r = await request('whatsNew',{startup:false}); homeNews = {short:r.short, bullets:newsBullets(r.notes)}; } catch { }
  homeTip = homeLinks.tips?.length ? Math.floor(Math.random() * homeLinks.tips.length) : 0;
  renderHomeSide(); renderSupportMenu();
}
/** A tip from links.json for this profile: {engineToggleKey} and {diagnosticOverlayKey} become the profile's keys (a key
 *  that is off drops the tip); the headset panel's tip only in VR (not with Optimizations only). */
function tipText(tip, p) {
  if (!p) return tip.includes('{') ? null : tip;
  if (tip.includes('{diagnosticOverlayKey}') && p.desktop) return null;
  let off = false;
  const out = tip.replace(/\{(engineToggleKey|diagnosticOverlayKey)\}/g, (_, k) => { if (!keyBound(p[k], 'Off')) off = true; return hotkeyText(p[k], 'Off'); });
  return off || /[{}]/.test(out) ? null : out;
}
function renderHomeSide() {
  const hidden = hiddenCards(), close = (id, label) => `<button type="button" class="icon-button home-card-close" data-hide-card="${id}" aria-label="${label}" title="${label}">×</button>`;
  const card = (id, kicker, title, body, extra = '') => `<section class="home-card ${id}" id="homeCard-${id}" aria-label="${escape(title || kicker)}"${extra}>${close(id, id === 'support' ? 'Close' : 'Hide this card')}<small class="home-kicker">${escape(kicker)}</small>${title ? `<h3>${escape(title)}</h3>` : ''}${body}</section>`;
  const link = (key, text) => linkSet(key) ? `<button type="button" class="link-button" data-link="${key}">${text} ›</button>` : '';
  const cards = [];
  if (homeNews?.bullets.length && !hidden.has('news')) cards.push(card('news',`New in ${homeNews.short}`,"What's new",`<ul>${homeNews.bullets.map(b => `<li>${escape(b)}</li>`).join('')}</ul><div class="home-card-links"><button type="button" class="link-button" data-whats-new>Read more ›</button>${link('releases','All release notes')}</div>`));
  const v = homeLinks.video;
  if (v && linkSet('video') && !hidden.has('video')) cards.push(card('video','Video','',`<button type="button" class="home-video" data-link="video" title="Opens YouTube in your browser"><span class="home-thumb">${v.thumbnail ? `<img src="${escape(v.thumbnail)}" alt="">` : ''}${v.length ? `<i>${escape(v.length)}</i>` : ''}</span><b>${escape(v.title)}</b><small>YouTube · opens in your browser</small></button>`));
  const tips = (homeLinks.tips ?? []).map(t => tipText(t, profile)).filter(Boolean), tip = tips[homeTip % Math.max(1, tips.length)];
  if (tip && !hidden.has('tip')) cards.push(`<div class="home-tip" id="homeCard-tip"><b>Tip</b><span>${escape(tip)}</span>${close('tip','Hide tips')}</div>`);
  if (hidden.size) cards.push('<button type="button" class="link-button home-unhide" data-unhide-cards>Show hidden cards</button>');
  $('homeSide').innerHTML = cards.join('');
  renderSupportPrompt();
}
document.addEventListener('click', e => {
  const t = e.target;
  const hide = t.closest('[data-hide-card]'); if (hide) { const set = hiddenCards(); set.add(hide.dataset.hideCard); setHiddenCards(set); return; }
  if (t.closest('[data-unhide-cards]')) { setHiddenCards(new Set()); return; }
  if (t.closest('[data-whats-new]')) { showWhatsNew(false); return; }
  // The manual: the page's ? opens the section about it, the button on Help the cover.
  if (t.closest('#pageManual,[data-manual]')) { request('manual',{section:t.closest('#pageManual') ? UI.manual[page] ?? null : null}).catch(showError); return; }
  const link = t.closest('[data-link]'); if (link) { request('supportLink',{key:link.dataset.link}).catch(showError); return; }
});
/** The rail's Support: a small menu of the links that are set. */
function renderSupportMenu() {
  $('supportMenu').querySelectorAll('[data-link]').forEach(b => b.hidden = !linkSet(b.dataset.link));
  $('supportMenu').querySelector('hr').hidden = !['patreon','kofi'].some(linkSet) || !['youtube','github'].some(linkSet);
}
// ---- Notices from the project and the DCS build line on Home ---------------------------------------------------------
// The app reads the signed feed (at most every 6 hours) and the logs of the last DCS start; the page only shows what it
// answers. A notice's link is opened by the app from its own copy of the feed, never from an address on the page.
let notices = null, compatPartsOpen = false;
const compatKey = c => c ? [c.kind, c.build, c.count].join(':') : '';
async function loadNotices() { try { notices = await request('notices'); } catch { } renderNotices(); }
function renderNotices() {
  const n = notices, c = n?.compat;
  let hidden = null; try { hidden = localStorage.getItem('compatHidden'); } catch { }
  $('compatBanner').hidden = !c || hidden === compatKey(c);
  $('compatBanner').classList.toggle('unchecked', c?.kind === 'unchecked');
  if (c) {
    $('compatText').textContent = c.text; $('compatText').title = 'DCS ' + c.build;
    const parts = c.parts ?? [], open = compatPartsOpen && parts.length > 0;
    $('compatDetails').hidden = $('compatSep').hidden = !parts.length;
    $('compatDetails').setAttribute('aria-expanded', String(open)); $('compatDetails').textContent = open ? 'Hide details' : 'Details';
    $('compatParts').innerHTML = parts.map(p => `<li>${escape(p)}</li>`).join('') + '<li class="compat-open"><button type="button" class="link-button" data-open-page="engine">Engine Optimizations ›</button></li>';
    $('compatParts').hidden = !open;
  }
  const list = n?.enabled ? n.notices ?? [] : [];
  $('homeNotices').innerHTML = list.map(x => `<section class="home-notice ${escape(x.severity)}" id="notice-${escape(x.id)}" aria-label="${escape(x.title)}">${x.dismissible ? `<button type="button" class="icon-button home-card-close" data-notice-dismiss="${escape(x.id)}" aria-label="Close" title="Close">×</button>` : ''}<b>${escape(x.title)}</b>${x.body ? `<p>${escape(x.body)}</p>` : ''}${x.link ? `<div class="home-card-links"><button type="button" class="link-button" data-notice-open="${escape(x.id)}" title="Opens GitHub in your browser">Read more ›</button></div>` : ''}</section>`).join('');
  $('homeNotices').hidden = !list.length;
  $('noticesAuto').checked = n ? Boolean(n.enabled) : true;
}
function initializeNotices() {
  $('compatDetails').addEventListener('click', () => { compatPartsOpen = !compatPartsOpen; renderNotices(); });
  $('compatHide').addEventListener('click', () => { try { localStorage.setItem('compatHidden', compatKey(notices?.compat)); } catch { } renderNotices(); });
  $('compatUpdates').addEventListener('click', async () => {
    const status = $('compatStatus'); status.hidden = false; status.textContent = 'Checking GitHub…';
    await checkUpdates(true);
    status.textContent = updates?.update ? `DCS Control ${updates.update.short} is available.` : updates?.error || `You have the latest version (${shortVersion(updates?.current)}).`;
  });
  $('noticesAuto').addEventListener('change', async e => {
    try { notices = await request('noticesSettings', {on: e.target.checked}); } catch (error) { showError(error); }
    renderNotices();
  });
  document.addEventListener('click', e => {
    const close = e.target.closest('[data-notice-dismiss]');
    if (close) { request('noticesDismiss', {notice: close.dataset.noticeDismiss}).then(r => { notices = r; renderNotices(); }).catch(showError); return; }
    const open = e.target.closest('[data-notice-open]');
    if (open) request('noticesOpen', {notice: open.dataset.noticeOpen}).catch(showError);
  });
  // The app asks GitHub at most every 6 hours (30 minutes after a failure); the page only asks the app.
  setInterval(loadNotices, 30 * 60 * 1000);
}
function initializeUpdates() {
  $('appVersionButton').addEventListener('click',() => showWhatsNew(false));
  $('whatsNewOpen').addEventListener('click',() => showWhatsNew(false));
  $('whatsNewClose').addEventListener('click',() => $('whatsNewDialog').close());
  $('updateNotesOpen').addEventListener('click',() => openUpdateDialog(false));
  // From an installation Update starts at once; an unzipped copy first says where the update goes.
  $('updateOpen').addEventListener('click',() => openUpdateDialog(!updates?.portable));
  $('updateHide').addEventListener('click',() => { updateBannerHidden = true; renderUpdates(); });
  $('supportOpen').addEventListener('click',() => { closeSupportPrompt(false); request('supportOpen').catch(showError); });
  document.addEventListener('click',e => { if (e.target.closest('[data-support]')) request('supportOpen').catch(showError); });
  $('supportOff').addEventListener('click',() => closeSupportPrompt(true));
  $('supportHide').addEventListener('click',() => closeSupportPrompt(false));
  const leaveUpdate = () => { if (updates?.installing && !updates.handedOff) request('updateCancel').catch(()=>{}); };
  $('updateLater').addEventListener('click',() => { leaveUpdate(); $('updateDialog').close(); });
  $('updateDialog').addEventListener('cancel',leaveUpdate);
  $('updatePage').addEventListener('click',() => request('updatePage').catch(showError));
  $('updateInstall').addEventListener('click',() => installUpdate());
  $('updateCheckNow').addEventListener('click',() => checkUpdates(true));
  $('updateAuto').addEventListener('change',e => setUpdateChecks(e.target.checked));
}
async function initialize() {
  buildSections(); buildNavigation(); buildFields(); buildHome(); initializeLayout(); nameMoreButtons(); navigate('home');
  // Launch and Apply ask once before setting another program's dxgi.dll aside (ReShade, an overlay).
  // The page is busy from the click on, so a double click launches once and nothing waits on an idle page in between.
  ['launch','launch2d','apply'].forEach(id => $(id).addEventListener('click',async () => {
    if (busy) return; setBusy(true);
    let asked;
    try { asked = await askDxgiFresh(id, true); } catch (error) { setBusy(false); showError(error); return; }
    setBusy(false);
    if (!asked) run(id).catch(()=>{});
  }));
  $('cancelDxgi').addEventListener('click',() => { pendingDxgiAction = null; $('dxgiDialog').close(); });
  $('dxgiDialog').addEventListener('cancel',() => { pendingDxgiAction = null; });
  // The choice is the profile's (Keep existing dxgi.dll, DLSS page); the question is asked once per file.
  const decideDxgi = keep => {
    $('dxgiDialog').close(); const dxgi = state?.foreignDxgi; if (dxgi) try { localStorage.setItem('dxgiAck:'+dxgi.sha256,'1'); } catch {}
    if (profile.keepOtherDxgi !== keep) { profile.keepOtherDxgi = keep; showProfile(['keepOtherDxgi']); change(); }
    const action = pendingDxgiAction; pendingDxgiAction = null; if (action) run(action).catch(()=>{});
  };
  $('confirmDxgi').addEventListener('click',() => decideDxgi(true));
  $('asideDxgi').addEventListener('click',() => decideDxgi(false));
  [['importProfile','import'],['saveProfile','save'],['resetNeural','resetNeural'],['export','export'],['prepareSboys','prepareSboys'],['importSboys','importSboys'],['openSboys','openSboys'],['checkReadiness','checkReadiness']].forEach(([id,action]) => $(id).addEventListener('click',() => run(action).catch(()=>{})));
  $('refreshBoostPlan').addEventListener('click',() => refreshBoostPlan(0));
  $('refreshEngine').addEventListener('click',() => refreshEngine());
  $('engineSuite').addEventListener('click',() => engineAction('engineSuite'));
  $('engineReport').addEventListener('click',() => engineAction('engineOpen',{target:'report'}));
  $('engineLog').addEventListener('click',() => engineAction('engineOpen',{target:'log'}));
  $('refreshPupil').addEventListener('click',() => refreshPupil());
  $('refreshAudio').addEventListener('click',() => refreshAudio());
  $('audioToggleNow').addEventListener('click',() => toggleAudioNow());
  $('refreshDlssFocus').addEventListener('click',() => refreshDlssFocus());
  $('refreshRan').addEventListener('click',() => refreshRan());
  $('copyRan').addEventListener('click',() => copyRan().catch(()=>{}));
  $('diagnosticPackage').addEventListener('click',() => run('diagnosticPackage').catch(()=>{}));
  $('pupilLog').addEventListener('click',() => request('pupilOpenLog').catch(showError));
  
  $('refreshFlight').addEventListener('click',() => loadFlight(0));
  initializeUpdates(); initializeNotices(); initializeTour();
  // Ctrl+K search, Ctrl+1 to Ctrl+0 the sections of the rail, Ctrl+Shift+C the checks.
  document.addEventListener('keydown',e => {
    if (!e.ctrlKey || e.altKey) return;
    if (!e.shiftKey && (e.code === 'KeyK' || e.key.toLowerCase() === 'k')) { e.preventDefault(); if (!document.querySelector('dialog[open]:modal')) openSearch(); return; }
    if (e.shiftKey) { if (e.code === 'KeyC' || e.key.toLowerCase() === 'c') { e.preventDefault(); navigate('checks'); } return; }
    const digit = /^Digit([0-9])$/.exec(e.code)?.[1] ?? (/^[0-9]$/.test(e.key) ? e.key : null); if (digit === null) return;
    const section = UI.sections[digit === '0' ? 9 : Number(digit) - 1]; if (!section) return; e.preventDefault(); if (!$('nav-'+section.id).hidden) navigate(section.id);
  });
  try { sync(await request('ready')); loadFlight(); loadHomeSide(); loadNotices(); window.uiReady = true; showWhatsNew(true).then(shown => { if (shown) return; if (!window.offlineFixture && !tourSeen(false)) openTour(); else if (!window.offlineFixture) showSupport(); }); checkUpdates(false); }
  catch(e) { showError(e); }
}
initialize();
/** Takes a profile and DCS paths chosen elsewhere (guided setup) as the draft, exactly like editing them here. */
function adoptDraft(next) {
  profile = clone(next.profile); invalid.clear(); rememberProvider(profile); if (next.dcs !== undefined) dcs = next.dcs ?? ''; if (next.options !== undefined) options = next.options ?? '';
  fields.forEach(f => { if (f.path === 'dcs') setFieldValue(f, dcs); else if (f.path === 'options') setFieldValue(f, options); });
  showProfile(); change(); boostChanged();
}
// Test hooks exercise the same controls and command bridge; the fixture host never starts DCS or opens dialogs.
window.dcsUi = {largeFocus,largeFocusNotice,engineRefusals,loadNotices,showLaunchNotice,refreshDlssFocus,renderNotices,get notices(){return notices;},set notices(v){notices = v; renderNotices();},renderHomeSide,renderSupportMenu,tipText,homeOutput,headsetOf,engineFacts,loadEngineFacts,engineRuns,renderFeatures,renderFlight,set flight(v){flight = v;},newsBullets,get homeLinks(){return homeLinks;},set homeLinks(v){homeLinks = v;},set supportPrompt(v){supportPrompt = v; renderHomeSide();},get supportPrompt(){return supportPrompt;},request,run,pollDcs,takeDcsSettings,renderDashboard,setBusy,askDxgiFirst,askDxgiFresh,checkUpdates,installUpdate,goBack,renderUpdates,set updates(v){updates = v;},setUpdateChecks,notesFragment,get updates(){return updates;},saveRuntime,forgetRuntime,adoptDraft,launchState,checkItems,loadFlight,resetToApplied,parseKey,keyLabel,get flight(){return flight;},get savedDraft(){return savedDraftJson;},set hrtfFixture(v){hrtfFixture = v;},importHrtf,removeHrtf,refreshAudio,get audioStatus(){return audioStatus;},refreshWorkflow:() => { renderOriginals(); updateWorkflow(); renderDashboard(); },applyLive,get liveStatus(){return liveStatus;},runsWith,navigate,openSearch,searchFor,renderSearch,renderChanges,undoLast,putBack,changesBetween,waitingChanges,groupOn,get page(){return page;},get undoSteps(){return undoSteps;},get flightLog(){return flightLog;},set flightLog(v){flightLog = v;},get presetContents(){return presetContents;},draft,sync,showProfile,invalidate:change,fields,withFeatures,featureState,featureNotes,featureSummary,deriveIdentity,FEATURES,HEADSETS,UI,ENGINE_PARTS,HIDE_PARTS,DLSS_PARTS,rereadPimax,refreshBoostPlan,renderBoostPlan,matchesApplied,effectiveFovea,revealSetting,get boostRequests(){return boostSequence;},get statusTimers(){return [engineTimer && 'engine',pupilTimer && 'pupil',audioTimer && 'audio'].filter(Boolean);},engineShaderRows:(w,c) => { engineWarmup = w; engineCache = c; return shaderRows(); },get profile(){return profile;},get plan(){return plan;},get invalid(){return invalid;},get state(){return state;}};
// More / Less: shows or hides a setting's (or a card's) detail text; every page load starts with it folded.
document.addEventListener('click', e => {
  const b = e.target.closest('.more-toggle'); if (!b) return; const detail = $(b.getAttribute('aria-controls')); if (!detail) return;
  const open = b.getAttribute('aria-expanded') !== 'true'; b.setAttribute('aria-expanded',String(open)); detail.hidden = !open; b.textContent = open ? 'Less' : 'More';
});
document.addEventListener('click', e => { const b = e.target.closest('.compare-open'); if (b) openCompare(b.dataset.compare); });
$('compareRange').addEventListener('input', e => slideCompare(Number(e.target.value))); for (const id of ['compareClose','introDone']) $(id).addEventListener('click', () => $('compareDialog').close());
$('compareDialog').addEventListener('close', () => { if (!$('compareDialog').open) for (const side of ['off','on']) $('compare-'+side).removeAttribute('src'); });
$('introPictures').addEventListener('click', e => { const b = e.target.closest('[data-intro]'); if (!b) return; $('introPictures').querySelectorAll('button').forEach(x => x.setAttribute('aria-pressed',String(x === b))); comparePictures(b.dataset.intro); });
$('introSettings').addEventListener('click', () => { $('compareDialog').close(); navigate(UI.introduction.group); });
$('introNotes').addEventListener('click', () => { $('compareDialog').close(); showWhatsNew(false); });
// Keep this size: on the Coverage preview's warning and on Home's line.
document.addEventListener('click', e => { if (e.target.closest('[data-keep-focus]')) keepLargeFocus(); });
document.addEventListener('click', e => { const stage = e.target.closest('[data-open-page]'); if (stage && !busy) navigate(stage.dataset.openPage); });
document.addEventListener('click', e => {
  const b = e.target.closest('[data-turn-on]'); if (!b || busy) return; const f = fields.find(x => x.path === b.dataset.turnOn); if (!f || f.input.disabled) return;
  f.input.checked = true; f.input.dispatchEvent(new Event('change',{bubbles:true})); f.input.focus();
});
document.addEventListener('click', e => {
  const link = e.target.closest('[data-reveal]'); if (!link || busy) return;
  const f = fields.find(x => x.path === link.dataset.reveal); revealSetting(f);
  if (link.dataset.browseAfter && f?.type === 'path' && !f.input.disabled) $('browse-'+f.path).click();
});
document.addEventListener('click', e => { if (e.target.closest('#rereadPimax') && !busy) rereadPimax(true); });
document.addEventListener('click', e => {
  const route = e.target.closest('#routeMenu [data-route]');
  if (!route || busy) return;
  const target = route.dataset.route;
  if (target === 'Desktop') {
    if (profile.desktop) return;
    // Optimizations only: the VR settings stay in the profile and come back with the Pimax or Sboys route.
    profile.desktop = true;
  } else {
    if (!profile.desktop && target === headsetOf(profile)) return;
    profile.desktop = false;
    // Switching route keeps every feature and setting (Virtual Desktop starts from the Quest 3 focus values); Pimax
    // native Quad Views becomes the bundled provider off the Pimax route.
    switchRoute(profile, target);
  }
  resolveFeatures(profile); Object.assign(profile, deriveIdentity(profile));
  change(); boostChanged();
});
let detectedProfile = null, detectedRefresh;
$('detectSetup').addEventListener('click', async () => {
  if (busy) return; setBusy(true);
  try {
    const result = await request('detect', draft()); detectedProfile = result.profile; detectedRefresh = result.headsetRefresh;
    if (state && result.activeRoute) { state.activeRoute = result.activeRoute; updateControls(); }
    $('detectActive').textContent = result.active;
    $('detectList').innerHTML = result.detected.length
      ? result.detected.map(d => `<div class="detect-row"><b>${escape(d.label)}</b><span>${escape(d.value)}</span><small>${escape(d.source)}</small></div>`).join('')
      : '<p class="fine">No settings to import were found.</p>';
    $('detectNotes').innerHTML = result.notes.map(n => `<p>${escape(n)}</p>`).join('');
    $('confirmDetect').disabled = result.detected.length === 0;
    $('detectDialog').showModal();
  } catch (error) { showError(error); } finally { setBusy(false); }
});
$('cancelDetect').addEventListener('click', () => $('detectDialog').close());
$('confirmDetect').addEventListener('click', () => {
  $('detectDialog').close(); if (!detectedProfile) return;
  if (state && detectedRefresh !== undefined) state.headsetRefresh = detectedRefresh;
  profile = clone(detectedProfile); detectedProfile = null; invalid.clear(); rememberProvider(profile); showProfile(); change(); boostChanged();
});
// Orange fill on slider tracks, as in the launcher.
function paintRange(range) { const min = Number(range.min), max = Number(range.max), value = Number(range.value); range.style.setProperty('--fill', (max > min ? (value - min) / (max - min) * 100 : 0) + '%'); }
document.addEventListener('input', e => { if (e.target.type === 'range') paintRange(e.target); });
// Review files builds the read-only file list for the current draft.
['reviewPlan','reviewPlanHere'].forEach(id => $(id).addEventListener('click', () => run('preview').catch(()=>{})));
// The top bar shows the status on one line; the whole sentence is its tooltip.
new MutationObserver(() => { $('status').title = $('status').textContent; }).observe($('status'),{childList:true,characterData:true,subtree:true});
// ---- Presets: named copies of the settings, kept by the app. Every edit is saved as it is made — into the draft, and
// into the active preset when there is one — so nothing here has an "unsaved" state or a Save button. The Presets page
// manages them; the button in the top bar switches.
// presetEdit: the name being typed ({mode:'new'} or {mode:'rename'|'duplicate',name}); presetArmed: a second click
// that is being asked for ({kind:'delete',name}); presetMessage: what went wrong, next to where it happened.
let presetEdit = null, presetArmed = null, presetMessage = null, presetCardsKey = '';
function presetSavedMark(text) { const mark = $('presetSaved'); mark.textContent = text; mark.classList.toggle('pending', text !== 'Saved'); }
const presetWhen = iso => { const d = new Date(iso); return Number.isNaN(d.getTime()) ? '' : d.toLocaleString('en-GB',{day:'numeric',month:'short',hour:'2-digit',minute:'2-digit'}); };
function renderPresets() {
  const presets = state?.presets || {items:[],active:null,details:[]}, details = presets.details || [];
  $('presetName').textContent = presets.active || (matchesApplied() ? 'As launched' : 'No preset'); $('presetButton').classList.toggle('none',!presets.active);
  if (!$('presetSaved').textContent) presetSavedMark('Saved');
  $('presetList').innerHTML = presets.items.length
    ? presets.items.map(name => { const on = name === presets.active, line = details.find(d => d.name === name)?.summary; return `<button type="button" role="menuitemradio" class="mi" data-preset="${escape(name)}" aria-checked="${on}">${on ? icon('check') : '<i></i>'}<span><b>${escape(name)}</b>${line ? `<small>${escape(line)}</small>` : ''}</span></button>`; }).join('')
    : '<p class="menu-note">No presets yet.</p>';
  $('presetUndoAll').hidden = !state?.appliedDraft || matchesApplied(); $('presetCompareOpen').hidden = presets.items.length < 2;
  $('presetCurrentTitle').textContent = presets.active ? presets.active : 'No preset';
  $('presetCurrentText').textContent = (presets.active ? 'In use. Changes are saved in it. ' : 'The settings on screen are in no preset. ')+profile.name;
  $('presetPageForm').hidden = presetEdit?.mode !== 'new';
  const pageNote = presetMessage?.where === 'page' ? presetMessage.text : ''; $('presetPageNote').textContent = pageNote; $('presetPageNote').hidden = !pageNote;
  $('presetCount').textContent = details.length ? details.length === 1 ? '1 preset' : details.length+' presets' : '';
  const key = JSON.stringify([details,presets.active,presetEdit,presetArmed,presetMessage,busy]); if (key === presetCardsKey) return;
  const typing = $('presetCards').querySelector('.preset-card-form input'), typed = typing && presetCardsKey.includes(JSON.stringify(presetEdit)) ? typing.value : null; presetCardsKey = key;
  $('presetCards').innerHTML = details.length ? details.map(d => {
    const active = d.name === presets.active, editing = presetEdit?.name === d.name ? presetEdit.mode : null, armed = presetArmed?.name === d.name ? presetArmed.kind : null, note = presetMessage?.where === d.name ? presetMessage.text : '';
    const form = editing ? `<form class="preset-form preset-card-form" data-preset-form="${editing}"><input type="text" maxlength="40" spellcheck="false" autocomplete="off" aria-label="${editing === 'rename' ? 'New name' : 'Name of the copy'}" value="${escape(editing === 'rename' ? d.name : (d.name+' copy').slice(0,40))}"><button class="button primary" type="submit">${editing === 'rename' ? 'Rename' : 'Create copy'}</button><button class="button quiet" type="button" data-preset-cancel>Cancel</button></form>` : '';
    return `<div class="preset-card${active ? ' active' : ''}" data-name="${escape(d.name)}"><div class="preset-card-row"><div class="preset-card-main"><div class="preset-card-title"><b>${escape(d.name)}</b>${active ? '<span class="tag good">In use</span>' : ''}</div><p class="preset-card-summary">${escape(d.summary || 'The file of this preset cannot be read.')}</p><small>Changed ${escape(presetWhen(d.modified))}</small></div>
      <div class="preset-card-actions">${active || !d.summary ? '' : `<button type="button" class="button secondary" data-act="use">Use</button><button type="button" class="button quiet" data-act="changes">See changes</button>`}<button type="button" class="button quiet" data-act="rename">Rename</button><button type="button" class="button quiet" data-act="duplicate">Duplicate</button><button type="button" class="button quiet${armed === 'delete' ? ' danger' : ''}" data-act="delete">${armed === 'delete' ? 'Delete? Click again' : 'Delete'}</button></div></div>${form}${note ? `<p class="preset-error" role="alert">${escape(note)}</p>` : ''}</div>`;
  }).join('') : '<p class="fine">A preset is a named copy of all settings.</p>';
  $('presetCards').querySelectorAll('button').forEach(b => b.disabled = busy);
  const input = $('presetCards').querySelector('.preset-card-form input'); if (input) { input.focus(); if (typed === null) input.select(); else input.value = typed; }
}
function presetState(edit, armed = null, message = null) { presetEdit = edit; presetArmed = armed; presetMessage = message; renderPresets(); }
async function presetCommand(action, extras, where) {
  if (busy) return false;
  if (action === 'presetLoad') preVdFocus = null;
  if (invalid.size) { presetState(presetEdit,null,{where,text:'Correct the marked values first.'}); return false; }
  setBusy(true); clearTimeout(changedTimer); changedTimer = null; changedGeneration++;
  try { await flushDraft(); const result = await request(action,draft(extras)); presetEdit = presetArmed = presetMessage = null; sync(result); if (page === 'presets') loadPresetContents(); else presetContents = null; return true; }
  catch (error) { presetArmed = null; presetMessage = {where,text:error.message}; if (where === 'menu') showError(error); return false; }
  finally { setBusy(false); updateControls(); renderPresets(); }
}
/** Switching replaces the settings on screen: when they are in no preset (and are not the applied ones), ask once. */
async function presetUse(name, where) {
  if (busy) return false;
  if (!state.presets.active && !matchesApplied() && !await ask(`Use ${name}`,'<p>The current settings are in no preset and will be replaced.</p>','Use')) return false;
  return presetCommand('presetLoad',{name},where);
}
$('presetList').addEventListener('click',e => { const item = e.target.closest('[data-preset]'); if (item && item.dataset.preset !== state.presets.active) presetUse(item.dataset.preset,'menu'); });
$('inventoryFiles').closest('details').addEventListener('toggle', () => { requestInventoryHashes(); if (inventoryHashing) renderInventory(); });
document.addEventListener('keydown', e => { if (e.key === 'Escape' && (presetEdit || presetArmed) && !document.querySelector('dialog[open]:modal')) presetState(null); });
// The Presets page.
$('presetPageNew').addEventListener('click',() => { presetState(presetEdit?.mode === 'new' ? null : {mode:'new'}); if (presetEdit) { $('presetPageInput').value = ''; $('presetPageInput').focus(); } });
$('presetPageForm').addEventListener('submit',async e => { e.preventDefault(); const name = $('presetPageInput').value.trim(); if (!name) { presetState(presetEdit,null,{where:'page',text:'Give the preset a name.'}); return; } await presetCommand('presetSave',{name},'page'); });
$('page-presets').addEventListener('click',async e => {
  if (e.target.closest('[data-preset-cancel]')) { presetState(null); return; }
  const button = e.target.closest('[data-act]'); if (!button) return; const name = button.closest('[data-name]').dataset.name, act = button.dataset.act;
  if (act === 'use') await presetUse(name,name);
  else if (act === 'changes') await previewPreset(name);
  else if (act === 'rename' || act === 'duplicate') presetState(presetEdit?.name === name && presetEdit.mode === act ? null : {mode:act,name});
  // Deleting asks once, in place: the second click deletes.
  else if (act === 'delete') { if (presetArmed?.kind === 'delete' && presetArmed.name === name) await presetCommand('presetDelete',{name},name); else presetState(null,{kind:'delete',name}); }
});
$('presetCards').addEventListener('submit',async e => {
  const form = e.target.closest('[data-preset-form]'); if (!form) return; e.preventDefault();
  const name = form.closest('[data-name]').dataset.name, to = form.querySelector('input').value.trim(); if (!to) { presetState(presetEdit,null,{where:name,text:'Give the preset a name.'}); return; }
  await presetCommand(form.dataset.presetForm === 'rename' ? 'presetRename' : 'presetDuplicate',{name,to},name);
});
// Title-bar buttons: the window has no Windows frame, so the page provides them.
// Close saves the last edit first (its 700 ms save may still be waiting).
document.querySelectorAll('[data-window]').forEach(button => button.addEventListener('click',() => (button.dataset.window === 'close' ? closeAfterFlush() : request('window',{op:button.dataset.window})).then(r => { const max = document.querySelector('[data-window="maximize"]'); max.setAttribute('aria-label',r.maximized ? 'Restore' : 'Maximize'); max.title = r.maximized ? 'Restore' : 'Maximize'; }).catch(showError)));
// The window's Closing handler (WebWindow) calls closeAfterFlush; draftTest is the web smoke's.
Object.assign(window.dcsUi, {closeAfterFlush, draftTest});
Object.defineProperties(window.dcsUi, {commandsStarted:{get:() => commandsStarted}, commandDone:{get:() => commandDone}});
