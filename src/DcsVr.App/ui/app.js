'use strict';
const $ = id => document.getElementById(id);
const pages = [
  ['overview','Home','What runs when you launch, and your last flight.','Status at a glance','M3.5 16.5a8.5 8.5 0 1 1 17 0 M12 16.5l4.2-5.8 M6.3 11.4l1.1.7 M12 8.2v1.3 M17.7 11.4l-1.1.7 M13.3 16.5a1.3 1.3 0 1 1-2.6 0 1.3 1.3 0 0 1 2.6 0Z M5 20h14'],
  ['presets','Presets','Save and switch between profiles.','Your saved setups','M6 3.5h12a1 1 0 0 1 1 1V21l-7-4.2L5 21V4.5a1 1 0 0 1 1-1Z'],
  ['guide','Feature guide','Features, requirements and performance impact.','What to expect','M5 4h10l4 4v12H5Z M15 4v4h4 M8 12h8 M8 15.5h8 M8 9h4'],
  ['engine','Engine Optimizations','Reduce CPU load in DCS on a monitor or in VR.','CPU work inside DCS','M12 8.8a3.2 3.2 0 1 0 0 6.4 3.2 3.2 0 0 0 0-6.4Z M12 3v2.6 M12 18.4V21 M3 12h2.6 M18.4 12H21 M5.6 5.6l1.9 1.9 M16.5 16.5l1.9 1.9 M5.6 18.4l1.9-1.9 M16.5 7.5l1.9-1.9','Engine'],
  ['boost','CPU Boost','DCS priority, background apps and video memory.','CPU, VRAM & monitor','M6 6h12v12H6Z M9 3v3M15 3v3M9 18v3M15 18v3M3 9h3M3 15h3M18 9h3M18 15h3 M12.8 8.5 10.2 12.3h3.6l-2.6 3.7'],
  ['foveation','Quad Views','Render the focus area at higher resolution than the periphery.','Foveated rendering','M3 8V5a2 2 0 0 1 2-2h3 M16 3h3a2 2 0 0 1 2 2v3 M21 16v3a2 2 0 0 1-2 2h-3 M8 21H5a2 2 0 0 1-2-2v-3 M6 12c1.6-2.7 3.6-4 6-4s4.4 1.3 6 4c-1.6 2.7-3.6 4-6 4s-4.4-1.3-6-4Z M14 12a2 2 0 1 1-4 0 2 2 0 0 1 4 0Z'],
  ['dlss','DLSS','DLSS 5, upscaling presets and Foveated Super Resolution.','Neural rendering','M10 3c.6 3.8 2.2 5.4 6 6-3.8.6-5.4 2.2-6 6-.6-3.8-2.2-5.4-6-6 3.8-.6 5.4-2.2 6-6Z M18 14c.3 1.8 1.1 2.6 3 3-1.9.4-2.7 1.2-3 3-.3-1.8-1.1-2.6-3-3 1.9-.4 2.7-1.2 3-3Z'],
  ['framegen','Frame generation','Set frame generation and the DCS frame limit.','Generation & limit','M3 10h11v10H3Z M6.5 10V6.5h11v10H14 M10 6.5V3h11v10h-3.5'],
  ['pupil','Perception','Eye distance, Pupil shift, Depth boost and Far depth.','Eyes & depth','M2.5 12c2.2-3.7 5.4-5.5 9.5-5.5s7.3 1.8 9.5 5.5c-2.2 3.7-5.4 5.5-9.5 5.5S4.7 15.7 2.5 12Z M14.5 12a2.5 2.5 0 1 1-5 0 2.5 2.5 0 0 1 5 0Z M17 3.5l2.5 2.5L17 8.5 M19.5 6h-5'],
  ['visual','Visual realism','Headset color, lighting and vision effects. Off by default.','Color, night & G','M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18Z M12 3v18 M12 7h5 M12 11h7 M12 15h6'],
  ['audio','Audio','3D headphone audio for VR and monitor play. Off by default.','3D headphone audio','M4.5 14.5v-2a7.5 7.5 0 0 1 15 0v2 M4.5 14h3v6h-3Z M16.5 14h3v6h-3Z'],
  ['osd','Keys & headset panel','In-flight shortcuts and the VR overlay.','Keys & headset panel','M3 5h18v11H3Z M8 20h8 M12 16v4 M6 8.5h6 M6 11.5h9'],
  ['setup','DCS & headset','DCS installation, launcher and OpenXR runtime.','Paths & launcher','M3 9a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2v6a2 2 0 0 1-2 2h-4.2l-1.8-2.4h-2L9.2 17H5a2 2 0 0 1-2-2Z M9.5 12a1.5 1.5 0 1 1-3 0 1.5 1.5 0 0 1 3 0Z M17.5 12a1.5 1.5 0 1 1-3 0 1.5 1.5 0 0 1 3 0Z'],
  ['addons','VR add-ons','Programs that add to VR in every game, such as kneeboards or head rotation.','Kneeboards, head rotation…','M8.5 3.5h7v4h-7Z M12 7.5v3 M4 10.5h16v4H4Z M6 14.5v6 M18 14.5v6 M12 14.5v6'],
  ['diagnostics','Checks','Preflight checks and files changed at launch.','Checks & files','M9 3.5h6v3H9Z M9 5H6.5A1.5 1.5 0 0 0 5 6.5v13A1.5 1.5 0 0 0 6.5 21h11a1.5 1.5 0 0 0 1.5-1.5v-13A1.5 1.5 0 0 0 17.5 5H15 M8.5 13.5l2.5 2.5 4.5-5'],
  ['support','Help & support','Headset panel messages, a diagnostic package for your report, and app updates.','Problems, reports, updates','M12 3.5a8.5 8.5 0 1 0 0 17 8.5 8.5 0 0 0 0-17Z M9.6 9.4a2.5 2.5 0 1 1 3.4 2.3c-.6.3-1 .8-1 1.5v.6 M12 16.4v.2'],
  ['recovery','Stock DCS','Restore the original DCS files and settings.','Undo every change','M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9 M4.5 4.5V9H9 M12 8.5v3.5l2.5 1.8']
];
/** Pages of the VR features, hidden in Optimizations only (no VR). The DLSS page stays: DLSS improvements work on a
 *  monitor too, and its VR-only cards are hidden there (DLSS_VR_CARDS). */
const VR_PAGES = ['foveation','framegen','pupil','visual'];
/** The DLSS page's parts for VR only (DLSS 5, Foveated Super Resolution, the stereo focus, DLSS 5's advanced controls):
 *  hidden on a monitor, where the page keeps DLSS improvements. */
const DLSS_VR_CARDS = ['dlssMissing','dlssControls','dlssProcessing','foveatedDlssControls','stereoFocusControls','neuralAdvanced'];
/** Ctrl shortcuts by page, fixed so pilots keep them when the rail order changes. */
const PAGE_KEYS = {overview:['Ctrl','1'],guide:['Ctrl','2'],engine:['Ctrl','3'],boost:['Ctrl','4'],foveation:['Ctrl','5'],dlss:['Ctrl','6'],framegen:['Ctrl','7'],pupil:['Ctrl','8'],visual:['Ctrl','9'],osd:['Ctrl','0'],diagnostics:['Ctrl','Shift','C']};
// The features on Home (Image chain and Performance rows); each feature has its own page. First what every pilot can use (monitor or any
// headset), then the VR features for Pimax (and Sboys).
const FEATURES = [
  ['engine','Engine Optimizations','CPU work inside DCS','engine'],
  ['boost','CPU Boost','CPU scheduling','boost'],
  ['quad','Quad Views','foveated rendering · VR','foveation'],
  ['dlss','DLSS 5','neural rendering · VR','dlss'],
  ['framegen','Frame generation','generated frames · VR','framegen']
];
// <uses-rules>
/** The engine optimizations a profile turns on (Engine Optimizations page). */
const ENGINE_PARTS = ['engineShaderTimeCache','enginePartitionBoost','engineCostWeights','engineShadowInstancing','engineFrameHeap','engineTaskQueueClock','engineModelAllocator','engineTextureDedupe','engineEffectBufferSkip','enginePlainCounter','engineStateFilter','engineShadowRecorder','engineGBufferRecorder'];
// The Engine page's GPU savings (their own fold), in its order: Cache distant shadows and Skip hidden water (off by
// default), then Faster terrain and shader paths, Faster distant trees, Packed distant trees, Faster object culling and
// Skip unused effects (on by default); Cull hidden distant trees (off, Developer options) after Packed distant trees.
const GPU_SAVINGS = ['engineShadowCache','engineWaterSkip','engineFastShaderPaths','engineBillboardSpread','engineBillboardPack','engineTreeCull','engineAsubGpuGrid','engineIdleEffectSkip'];
// Cache distant shadows saves nothing in flight and costs 0.03 to 0.08 ms (MEASUREMENTS cascade-cache-exact): shown only
// with Developer options, or while a profile still has it on so it can be turned off (options review, 0.7.6).
const shadowCacheShown = p => !!(p.developerOptions || p.engineShadowCache);
// Cull hidden distant trees ([D3D] TreeCull=2, Q66): its low-flight guard is still owed, so shown only with Developer options,
// or while a profile has it on so it can be turned off.
const treeCullShown = p => !!(p.developerOptions || p.engineTreeCull);
// Leave out empty terrain items ([D3D] EmptyItemSkip=1): its flights through mission changes and restarts are still owed, so
// shown only with Developer options, or while a profile has it on so it can be turned off.
// Not counted in the fold's "N of M on" (a developer part, like the ones under Developer options): DEV_PARTS.
const DEV_PARTS = ['engineEmptyItemSkip'];
const emptyItemSkipShown = p => !!(p.developerOptions || p.engineEmptyItemSkip);
const gpuSavingsShown = p => GPU_SAVINGS.filter(k => (k !== 'engineShadowCache' || shadowCacheShown(p)) && (k !== 'engineTreeCull' || treeCullShown(p)));
// </uses-rules>
let state, profile, dcs = '', options = '', page = 'overview', busy = false, plan = null;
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
const profileQuick = p => `${whole(PIMAX.quickFromShare(p.foveaWidth))}% × ${whole(PIMAX.quickFromShare(p.foveaHeight))}% · ${whole(PIMAX.centerFromDensity(p.quadFocusScale))}% · ${whole(PIMAX.peripheralPercent(p.peripheralScale))}%`;
function request(action, data = {}) {
  return new Promise((resolve,reject) => {
    if (!window.chrome?.webview) { reject(new Error('Open this interface in DCS Control to connect to its local services.')); return; }
    const id = String(++sequence);
    // A file dialog, a Windows prompt or a download waits for the pilot as long as it takes.
    const timer = NO_TIMEOUT.has(action) ? null : setTimeout(() => { pending.delete(id); reject(new Error(action === 'checkReadiness' ? 'No answer after 2 minutes. Check the status before you try again.' : 'No answer after 2 minutes. Check the status, or press Check this PC on the Checks page, before you try again.')); },120000);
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
  draftSaving = sent; sent.catch(() => {}).finally(() => { if (draftSaving === sent) draftSaving = null; });
  return sent;
}
/** Saves a pending edit now (before a preset is switched, renamed or created: the edit belongs to the preset it was made in),
 *  and waits for a save already on its way. Throws when the edit could not be saved: the caller stops. */
async function flushDraft() {
  clearTimeout(draftTimer);
  if (profile && !invalid.size) { const d = draft(), json = JSON.stringify(d); if (json !== savedDraftJson || draftDetach) sendDraft(d, json).catch(() => {}); }
  if (!draftSaving) return;
  try { await draftSaving; }
  catch (error) { throw new Error('Your last change could not be saved, so this was stopped. '+error.message); }
}
/** Closes the window once the last edit is saved (a save that fails does not keep the window open). */
function closeAfterFlush() { return flushDraft().catch(() => {}).then(() => { draftTest.sent?.push('window'); return request('window',{op:'close'}); }); }
function showError(error) { $('status').textContent = error.message; $('statusTitle').textContent = 'Needs attention'; $('statusDot').classList.add('error'); $('toast').textContent = error.message; $('toast').hidden = false; clearTimeout(toastTimer); toastTimer = setTimeout(() => $('toast').hidden = true,9000); }
// The command in progress, for the web smoke: commandsStarted counts them, commandDone resolves when the last one ended.
let commandsStarted = 0, commandDone = Promise.resolve(), commandEnded = null;
function setBusy(value) {
  if (value && !busy) { commandsStarted++; commandDone = new Promise(resolve => commandEnded = resolve); }
  else if (!value && commandEnded) { const ended = commandEnded; commandEnded = null; ended(); }
  busy = value; document.body.classList.toggle('busy',value);
  // The right-hand panel (route, features, setup) is outside #pages but must lock too: a feature switched during a
  // request would be silently replaced by the reply.
  document.querySelectorAll('#pages button, #pages input, #pages select, #pages textarea, .panel-top button, .panel-top input').forEach(el => { if (value) { el.dataset.wasDisabled = String(el.disabled); el.disabled = true; } else if (el.dataset.wasDisabled) { el.disabled = el.dataset.wasDisabled === 'true'; delete el.dataset.wasDisabled; } });
  ['importProfile','saveProfile'].forEach(id => $(id).disabled = value);
  // Controls whose state changed during the command (a reply, an update check) must not get the old one back.
  if (!value && state) { $('openSboys').disabled = !state.sboysReady; renderOriginals(); renderUpdates(); renderAddOns(); }
  updateWorkflow();
  // A Live edit that came while a command ran goes now (unless the settings were replaced or Live went off meanwhile).
  if (!value && livePending) liveResume();
}
/** The short state of the draft, in the top bar and on Home. */
const STATE_WORDS = {running:'DCS is running', ready:'Ready to fly', changes:'Changes apply at launch', invalid:'Check numeric values'};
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
function showPlan() { navigate('diagnostics'); $('planCard').scrollIntoView({block:'start'}); }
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
  if (page === 'pupil') { renderPupilNeeds(); renderPupil(); }
  if (page === 'foveation') renderStabilityNeeds();
  if (page === 'visual') renderVisualNeeds();
  if (page === 'audio') { renderAudioNeeds(); renderAudio(); }
  if (page === 'guide') renderGuide();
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
  // Quest 3 has no eye tracking and no Pimax Play: the Virtual Desktop route uses a fixed focus and its own values.
  if (p.runtime === 'VirtualDesktop') { p.gaze = 'Fixed'; p.foveaSource = 'Profile'; }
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
const ROUTES = {Pimax:{name:'Pimax',id:'pimax',software:'Pimax Play'}, SboysSteamVr:{name:'Sboys',id:'sboys',software:'SteamVR'}, VirtualDesktop:{name:'Quest 3 VD',id:'vd',software:'Virtual Desktop'}};
const routeOf = p => ROUTES[p.runtime] || ROUTES.Pimax;
const vdRoute = p => p.runtime === 'VirtualDesktop';
// <uses-rules>
/** Quest 3 starting focus values, the same as C# HeadsetRoute.WithQuest3Focus (fixed focus 0.55 × 0.75, periphery 0.40). */
const QUEST3_FOCUS = {foveaSource:'Profile', gaze:'Fixed', foveaWidth:.55, foveaHeight:.75, peripheralScale:.4, quadFocusScale:1, quadEdgeBlend:.2};
/** Quest 3 refresh rates in Virtual Desktop, the only ones the VD route accepts (C# ProfileValidation.Quest3RefreshHz); its slider snaps to them. */
const QUEST3_REFRESH = [72, 80, 90, 120];
/** The Quest 3 rate nearest to hz (144 becomes 120). */
const questRefresh = hz => QUEST3_REFRESH.reduce((best, r) => Math.abs(r - hz) < Math.abs(best - hz) ? r : best);
// </uses-rules>
/** The focus values (and refresh rate) a profile had before it switched to Virtual Desktop, so leaving VD gives them back (this session only). */
// A session value, not keyed by the profile object: every reply replaces that object (audit 2026-12-13). A preset load
// or an import clears it.
let preVdFocus = null;
/** Switches the headset route. Virtual Desktop starts from the Quest 3 focus values and the nearest Quest 3 refresh rate; leaving it gives back the
 *  focus the profile had before VD. A profile that started on VD follows Pimax Play again, with eye tracking on the Pimax route only (on Sboys
 *  it depends on the Sboys version: Read settings from this PC finds it). Every other setting is kept. */
function switchRoute(p, target) {
  if (target === p.runtime) return;
  const leavingVd = vdRoute(p);
  if (target === 'VirtualDesktop') preVdFocus = (Object.fromEntries([...Object.keys(QUEST3_FOCUS), 'headsetRefreshHz'].map(k => [k, p[k]])));
  p.runtime = target; p.runtimeManifestPath = null;
  if (vdRoute(p)) Object.assign(p, QUEST3_FOCUS, {headsetRefreshHz: questRefresh(p.headsetRefreshHz)});
  else if (leavingVd) {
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
  if (pimaxSource(p) && c) return {w:fixed ? c.fixedWidth : c.width,h:fixed ? c.fixedHeight : c.height,focus:c.focusScale,periphery:c.peripheralScale,blend:c.transition ? p.quadEdgeBlend : 0,offset:0,side:0,pimax:true};
  // What is written: bundled Quad Views caps each axis at 0.9; stereo Cheeky uses at least 0.2. The vertical offset is
  // Quad Views' own (up is positive, the view is 2 high) and one of the profile's own values: none with Pimax Play's.
  const cap = quad(p) ? .9 : 1, low = stereoCheeky(p) ? CHEEKY_MIN : 0, fit = v => Math.max(low, Math.min(cap, v));
  return {w:fit(p.foveaWidth),h:fit(p.foveaHeight),focus:p.quadFocusScale,periphery:foveatedSr(p) ? p.foveatedDlssPeripheralScale : Math.max(low,p.peripheralScale),blend:p.quadEdgeBlend,offset:quad(p) ? Math.max(-.5, Math.min(.5, Number(p.quadVerticalOffset) || 0)) : 0,
    // The horizontal offset moves a fixed focus sideways, mirrored per eye (positive outward): the preview shows the left eye.
    side:quad(p) && p.gaze === 'Fixed' ? Math.max(-.5, Math.min(.5, Number(p.quadHorizontalOffset) || 0)) : 0,pimax:false};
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
    const area = p.quadFocusAdapter ? (p.neuralFocusArea < 100 ? `Middle ${p.neuralFocusArea}% of the focus area` : 'Whole focus area') : 'Whole view';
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
  const helpers = [p.freeVram ? 'video memory freed' : null, vr && !vdRoute(p) && p.pauseTobiiDesktop ? 'desktop Tobii paused' : null, vr && p.smallDcsWindow ? 'small DCS window' : null, vr && p.lowerMonitor ? `monitor at ${p.flightDisplayWidth}×${p.flightDisplayHeight}` : null];
  if (!p.cpuBoost) return ['Windows runs DCS as usual', ...helpers].filter(Boolean).join(' · ');
  const apps = p.boostMoveBackgroundApps ? (p.boostBackgroundApps || []).length : 0;
  return ['DCS at ' + (PRIORITY[p.boostDcsPriority] || p.boostDcsPriority), apps ? `${apps} app${apps > 1 ? 's' : ''} moved aside` : null, ...helpers].filter(Boolean).join(' · ');
}
/** Short notes under a feature, only when they matter: [kind, text, field to reveal, link label]. */
function featureNotes(p) {
  const notes = {engine:[],boost:[],quad:[],dlss:[],framegen:[]}, cheeky = p.neuralRendering || p.foveatedDlss;
  // Only when the provider the user picked (Pimax native) was replaced.
  if (p.quadViews === 'QuadViewsFoveated' && lastProvider === 'PimaxNative' && !nativeAllowed(p))
    notes.quad.push(['info',cheeky && p.runtime === 'Pimax' ? "Pimax's own can't run with DLSS 5." : "Pimax's own needs the Pimax route."]);
  if (p.quadViews === 'QuadViewsFoveated' && cheeky && p.quadViewsLayerDirectory) notes.quad.push(['needs','DLSS 5 needs the built-in Quad Views.','quadViewsLayerDirectory','Open']);
  if (pimaxSource(p) && state?.pimax && !state.pimax.found) notes.quad.push(['needs','Pimax Play values not found.','foveaSource','Open']);
  // The app keeps a verified copy of the runtime file, so it is asked for only when there is neither that copy nor a file of the profile's own.
  if (p.neuralRendering && !p.neuralRuntimePath && !state?.savedRuntime) notes.dlss.push(['needs','Runtime file missing.','neuralRuntimePath','Select file']);
  if ((p.cpuBoost && p.boostElevated) || (p.pauseTobiiDesktop && !p.desktop && !vdRoute(p))) notes.boost.push(['info','Asks for administrator rights (UAC) at launch.']);
  // A card with 16 GB or less (C# VramAdvice): the lighter choice, here and in Guided setup. Nothing on larger cards.
  const gb = state?.gpu?.lowVram && !p.desktop ? state.gpu.vramGb : null;
  // Short like every note here (the smoke keeps them within 40 characters); Checks says the rest.
  if (gb && p.neuralRendering) notes.dlss.push(['info',`${gb} GB card: DLSS 5 adds about 1.5 GB.`]);
  if (gb && p.frameGen !== 'Off') notes.framegen.push(foveatedFgCan(p) && !p.frameGenFoveated
    ? ['info',`${gb} GB card: Foveated FG can save VRAM.`,'frameGenFoveated','Open']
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
function noteHtml([kind,text,path,action]) { return `<div class="feature-note ${kind}"><span>${escape(text)}</span>${path ? `<button class="link-button" data-reveal="${path}"${action === 'Select file' ? ' data-browse-after="1"' : ''}>${escape(action)} →</button>` : ''}</div>`; }
function renderFeatures() {
  const on = featureState(profile), notes = featureNotes(profile);
  FEATURES.forEach(([key]) => {
    const item = $('feature-'+key); item.classList.toggle('on',on[key]);
    // On a monitor or with another headset only the optimizations are features here.
    item.hidden = Boolean(profile.desktop) && !['engine','boost'].includes(key);
    if (key === 'quad') $('featureGroup-vr').hidden = Boolean(profile.desktop);
    const box = $('featureCheck-'+key); box.checked = on[key]; box.disabled = busy;
    const summary = featureSummary(key,profile); $('featureSummary-'+key).textContent = summary;
    // The Engine module is installed in Saved Games: it also runs when DCS starts without DCS Control.
    $('featureSummary-'+key).title = summary + (key === 'engine' && engineRuns(profile) ? '. Also runs when DCS starts without DCS Control.' : '');
    $('featureNotes-'+key).innerHTML = notes[key].map(noteHtml).join('');
  });
  renderHomeOutput(); renderPresets();
  // Undo changes is in the status above (renderDashboard), once.
}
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
  $('status').textContent = 'Back to the installed settings.'+(preset ? ` Preset ${preset} is unchanged.` : '');
}
function change() {
  // The draft's Engine facts belong to the draft as it was: none until the reply to this edit (applyChanged).
  if (state) state.engine = null;
  resolveFeatures(profile);
  // Pimax native comes back once nothing forces the bundled provider any more (DLSS off, Pimax route again).
  if (profile.quadViews === 'QuadViewsFoveated' && lastProvider === 'PimaxNative' && nativeAllowed(profile) && !profile.quadViewsLayerDirectory) profile.quadViews = 'PimaxNative';
  Object.assign(profile, deriveIdentity(profile));
  if (profile.frameGen !== 'Off') lastFrameGen = profile.frameGen;
  showProfile(FEATURE_FIELDS);
  plan = null; $('statusDot').classList.remove('error');
  if (state) { state.readiness = null; renderEdits(); }
  $('status').textContent = 'Settings changed. Launch DCS applies them; Review files lists what it will write.';
  sendChangedSoon(); updateControls(); saveDraftSoon(); renderPage(); liveSoon();
}
/** "What happens at launch" depends only on the Boost settings and the route: refreshed for those edits, not every edit. */
function boostChanged() { if (page === 'boost') refreshBoostPlan(); }
// Fields the checklist and the route switch can change; other fields only change through their own input.
const FEATURE_FIELDS = ['quadViews','neuralRendering','foveatedDlss','frameGen','cpuBoost','engineOptimizations','pauseTobiiDesktop','runtimeManifestPath'];
/** Shows profile values in the fields (all, or only `paths`), never overwriting an entry the user is correcting. */
function showProfile(paths) {
  fields.forEach(f => { if (f.path === 'dcs' || f.path === 'options' || invalid.has(f.path) || (paths && !paths.includes(f.path))) return; setFieldValue(f, profile[f.path]); });
}
/** Help text as [lead, detail]: the lead shows, the detail waits behind a More button (a plain string is a lead alone). */
// One sentence stays on screen under a setting's name; the rest waits behind More. A long lead of several sentences is
// split here, so every page reads the same way (a pair such as "On: … Off: …" stays together).
const SENTENCE_BREAK = /(?<=[.!?])\s+(?=[A-Z0-9(])/;
const helpParts = text => {
  let [lead, detail] = Array.isArray(text) ? [text[0], text[1] || ''] : [text, ''];
  const parts = String(lead).split(SENTENCE_BREAK);
  if (parts.length > 1 && lead.length > 70 && !lead.includes('<') && !/^\w[\w ]*:/.test(parts[1])) { lead = parts[0]; detail = parts.slice(1).join(' ')+(detail ? ' '+detail : ''); }
  return [lead, detail];
};
// More always stays on the line of the lead's last word, never alone on a line: a setting's lead ends with a word joiner
// (.setting-help>p::after), a card's last word and More share one nowrap span. nameMoreButtons() adds the title to its name.
const moreButton = id => `<button type="button" class="more-toggle" aria-expanded="false" aria-controls="${id}">More</button>`;
const gluedMore = (lead, id) => { const cut = lead.lastIndexOf(' ') + 1; return `${lead.slice(0,cut)}<span class="more-glue">${lead.slice(cut)}${moreButton(id)}</span>`; };
/** Every More button (settings, card subtitles, the static cards) is named with its own text plus the title it belongs to,
 *  so a screen reader says "More Smoothness buffer" rather than only "More". */
function nameMoreButtons() {
  document.querySelectorAll('.more-toggle:not([aria-labelledby])').forEach(b => {
    const id = b.getAttribute('aria-controls'), title = b.closest('.setting')?.querySelector('.setting-label') || b.closest('.card-heading')?.querySelector('h2'); if (!id || !title) return;
    if (!title.id) title.id = id+'-title'; b.id = id+'-toggle'; b.setAttribute('aria-labelledby',`${b.id} ${title.id}`);
  });
}
let cardMoreCount = 0;
function card(parent,title,subtitle) {
  const panel = document.createElement('div'); panel.className = 'card';
  const [lead, detail] = helpParts(subtitle), more = detail ? 'more-card-'+(++cardMoreCount) : '';
  panel.innerHTML = `<div class="card-heading"><div><h2>${title}</h2><p class="fine">${more ? gluedMore(lead,more) : lead}</p>${more ? `<p class="setting-more" id="${more}" hidden>${detail}</p>` : ''}</div></div>`; $(parent).append(panel); return panel;
}
/** A run of simple switches, drawn as one compact list inside a card or a fold. */
function toggleList(parent) { const list = document.createElement('div'); list.className = 'toggle-list'; parent.append(list); return list; }
/** What a card's feature still needs, at the top of the card, with buttons to the settings that give it (showNeeds). */
function needsNote(panel,id) {
  const box = document.createElement('div'); box.className = 'pimax-note warn card-note'; box.id = id; box.hidden = true;
  panel.querySelector(':scope > .card-heading').after(box); return box;
}
/** need: [text, [button id, setting path, label]...] or null; `waits` adds that the feature does not run until then. */
function showNeeds(id, need, waits) {
  const box = $(id); if (!box) return; box.hidden = !need;
  const html = need ? `<p>${escape(need[0])}${waits ? ' Until then it does not run.' : ''}</p><div class="inline-actions">${need.slice(1).map(([bid,path,label]) => `<button type="button" class="button secondary" id="${bid}" data-reveal="${path}">${escape(label)}</button>`).join('')}</div>` : '';
  if (box.dataset.html !== html) { box.dataset.html = html; box.innerHTML = html; }
}
/** What an eye-tracked feature (Pupil shift, Depth boost, Eye-focus blur) needs for a gaze, with the setting that gives it. */
const gazeNeed = (p, bid, own) => p.desktop || (own && layerOwnGaze(p)) ? null : p.quadViews === 'None' ? ['Needs Quad Views.',[bid,'quadViews','Turn on Quad Views']]
  : p.gaze !== 'EyeTracked' ? ['Needs an eye-tracked focus area.',[bid,'gaze','Set Focus movement']] : null;
/** A closed disclosure inside a card for settings that are real but rarely changed. Search and links open it. */
/** `value` (profile => text) shows the fold's current state in its closed summary (updateControls). */
const foldValues = [];
function disclosure(panel,title,subtitle,value) {
  const box = document.createElement('details'); box.className = 'advanced';
  box.innerHTML = `<summary>${title}<small>${subtitle}</small>${value ? '<span class="fold-value"></span>' : ''}</summary>`; panel.append(box);
  if (value) foldValues.push({box,value}); return box;
}
/** A field's value as its control shows it, for fold summaries. */
/** A Fine-tune fold's closed value: "Defaults", or brightness in stops and saturation in percent. */
const tuneSummary = (ev,sat) => { const b = Number(profile[ev] ?? 0), c = Number(profile[sat] ?? 1);
  return `Brightness ${b > 0 ? '+' : b < 0 ? '−' : '±'}${num(Math.abs(b))} · Saturation ${Math.round(c*100)}%`; };
const shown = path => { const f = fields.find(x => x.path === path), v = f.map ? f.map.get(profile) : profile[path];
  return f.type === 'number' ? num(v)+(f.unit === 'ratio' ? '×' : f.unit === '°' ? '°' : f.unit ? ' '+f.unit : '') : f.type === 'select' ? f.input.selectedOptions[0]?.textContent.split(' · ')[0] : v ? 'on' : 'off'; };
/** A select with 2 to 4 short choices drawn as a segmented radio group. The select stays the field's input and its
 *  only source of truth; the buttons follow it (syncSegment). labels: {option value: short text}. */
function segmented(f, labels = {}) {
  const select = f.input, path = f.path, label = f.element.querySelector(`label[for="${select.id}"]`);
  select.classList.add('seg-native'); select.tabIndex = -1; select.setAttribute('aria-hidden','true');
  label.id = 'label-'+path; label.removeAttribute('for'); f.element.classList.add('has-seg');
  const group = document.createElement('div'); group.className = 'segmented'; group.id = 'seg-'+path; group.setAttribute('role','radiogroup');
  // A choice that cannot be picked now says why in a line under the group (a disabled button cannot take focus for its tooltip).
  const note = document.createElement('span'); note.className = 'seg-note'; note.id = 'segnote-'+path; note.hidden = true;
  group.setAttribute('aria-labelledby','label-'+path); group.setAttribute('aria-describedby',((select.getAttribute('aria-describedby') || '')+' '+note.id).trim());
  const buttons = [...select.options].map(o => {
    const b = document.createElement('button'); b.type = 'button'; b.setAttribute('role','radio'); b.dataset.value = o.value; b.title = o.textContent;
    b.textContent = labels[o.value] ?? o.textContent.split(/ · | \(/)[0];
    // The default dot, unless the label already says Default.
    if (/recommended|default/i.test(o.textContent) && !/^default$/i.test(b.textContent)) b.classList.add('is-default'); return b;
  });
  group.append(...buttons); select.after(group); group.after(note); f.segments = {group,buttons,note};
  const choose = b => { if (!b || b.disabled) return; if (select.value !== b.dataset.value) { select.value = b.dataset.value; select.dispatchEvent(new Event('change',{bubbles:true})); } syncSegment(f); };
  group.addEventListener('click',e => choose(e.target.closest('button')));
  group.addEventListener('keydown',e => {
    const enabled = buttons.filter(b => !b.disabled); if (!enabled.length) return;
    const at = Math.max(0, enabled.indexOf(e.target.closest('button'))), n = enabled.length;
    const next = {ArrowLeft:at-1,ArrowUp:at-1,ArrowRight:at+1,ArrowDown:at+1,Home:0,End:n-1}[e.key]; if (next === undefined) return;
    e.preventDefault(); const target = enabled[(next+n)%n]; choose(target); target.focus();
  });
  syncSegment(f); return f;
}
function syncSegment(f) {
  if (!f.segments) return; const {group,buttons} = f.segments, select = f.input;
  buttons.forEach((b,i) => { const o = select.options[i]; b.setAttribute('aria-checked',String(o.value === select.value)); b.disabled = select.disabled || o.disabled; b.title = o.textContent; });
  const stop = buttons.find(b => b.getAttribute('aria-checked') === 'true' && !b.disabled) || buttons.find(b => !b.disabled);
  buttons.forEach(b => b.tabIndex = b === stop ? 0 : -1); group.setAttribute('aria-disabled',String(select.disabled));
  // While the setting itself can change, a choice that cannot be picked shows the reason its option text gives ("· not with DLSS 5").
  const why = select.disabled ? [] : buttons.filter((b,i) => b.disabled && select.options[i].textContent.includes(' · ')).map(b => `${b.textContent}: ${b.title.split(' · ').slice(1).join(' · ')}.`);
  const text = why.join(' '); if (f.segments.note.textContent !== text) f.segments.note.textContent = text; f.segments.note.hidden = !text;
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
/** `map` shows a profile value in other units ({get(profile), set(profile,value)}); the profile keeps its own value until edited.
 *  `why` says what makes a greyed-out setting editable: a text, [text, path of a setting to open], or a function of the profile. */
function field(panel,path,title,description,type,values,condition,unit='',hide=null,map=null,why=null) {
  const element = document.createElement('div'); element.className = 'setting'; element.id = 'setting-'+path;
  const id = 'input-'+path; let inputMarkup;
  // The lead stays visible; the detail is in the page (and read by screen readers) behind More.
  const [lead, detail] = helpParts(description), described = 'help-'+path+(detail ? ' more-'+path : '');
  const help = `<div class="setting-help"><p id="help-${path}">${lead}</p>${detail ? moreButton('more-'+path) : ''}</div>${detail ? `<p class="setting-more" id="more-${path}" hidden>${detail}</p>` : ''}<span class="why" id="why-${path}" hidden></span>`;
  // A switch's label holds only its title: the More button cannot sit inside a label.
  if (type === 'toggle') inputMarkup = `<div class="switch-row"><div class="switch-text"><label class="setting-label" id="label-${path}" for="${id}">${title}</label>${help}</div><input id="${id}" class="switch" type="checkbox" role="switch" aria-describedby="${described}"></div>`;
  else {
    inputMarkup = `<label class="setting-label" id="label-${path}" for="${id}">${title}</label>${help}`;
    if (type === 'select') inputMarkup += `<select id="${id}" aria-describedby="${described}">${values.map(([v,t]) => `<option value="${v}">${t}</option>`).join('')}</select>`;
    if (type === 'number') inputMarkup += `<div class="setting-number"><input id="range-${path}" type="range" min="${values[0]}" max="${values[1]}" step="${values[2]}" aria-label="${plainTitle(title)} slider"><input id="${id}" class="number-input" type="text" inputmode="decimal" autocomplete="off" spellcheck="false" min="${values[0]}" max="${values[1]}" aria-describedby="${described} error-${path}"><span class="number-unit">${unit === 'ratio' ? '×' : unit}</span></div><span id="error-${path}" class="input-error" hidden></span>`;
    if (type === 'path') inputMarkup += `<div class="path-row"><input id="${id}" type="text" spellcheck="false" aria-describedby="${described}"><button class="button secondary" id="browse-${path}">Browse</button></div>`;
    // A list starts folded into a one-line summary; Edit opens the textarea.
    if (type === 'list') inputMarkup += `<button type="button" class="list-summary" id="listsum-${path}" aria-expanded="false" aria-controls="${id}" aria-labelledby="label-${path} listsum-${path}"><span class="list-summary-text"></span><span class="list-summary-action">Edit</span></button><textarea id="${id}" class="list-input" rows="5" spellcheck="false" aria-describedby="${described}" hidden></textarea>`;
    if (type === 'hotkey') inputMarkup += `<div class="hotkey-row"><div class="hotkey-line"><button type="button" id="${id}" class="hotkey-capture" aria-describedby="${described} keynote-${path}"></button><button type="button" id="default-${path}" class="button quiet hotkey-default" hidden>Default</button></div><span id="keynote-${path}" class="hotkey-note" role="status"></span></div>`;
  }
  element.innerHTML = inputMarkup; panel.append(element); const input = $(id), range = $('range-'+path), error = $('error-'+path);
  input.setAttribute('aria-describedby',((input.getAttribute('aria-describedby') || '')+' why-'+path).trim());
  const f = {path,prop:map?.prop ?? path,title,description:lead,detail,type,values,condition,unit,element,input,range,error,hide,map,why,whyElement:$('why-'+path),page:panel.closest('.page').id.slice(5)}; fields.push(f);
  if (type === 'hotkey') captureHotkey(f);
  if (type === 'list') { element.classList.add('has-list'); f.listSummary = $('listsum-'+path); f.listSummary.addEventListener('click',() => openList(f, f.input.hidden)); }
  input.addEventListener(type === 'toggle' || type === 'select' || type === 'hotkey' ? 'change' : 'input', () => {
    let value = type === 'toggle' ? input.checked : input.value;
    if (type === 'number') {
      // "0,5" (a decimal comma, typed on many European keyboards and number pads) reads as 0.5.
      // A whole-number step (the slider's) takes whole numbers only: the profile stores some of these as integers.
      const n = Number(String(value).trim().replace(',', '.')), whole = Number.isInteger(values[2]), quest = path === 'headsetRefreshHz' && vdRoute(profile),
        valid = String(value).trim() !== '' && Number.isFinite(n) && n >= values[0] && n <= values[1] && (!whole || Number.isInteger(n)) && (!quest || QUEST3_REFRESH.includes(n));
      element.classList.toggle('invalid',!valid); input.setAttribute('aria-invalid',String(!valid)); error.hidden = valid;
      if (!valid) { invalid.add(path); error.textContent = quest ? 'Quest 3: 72, 80, 90 or 120 Hz.' : `Enter a ${whole ? 'whole number' : 'value'} from ${values[0]} to ${values[1]}.`; change(); return; }
      invalid.delete(path); value = n; range.value = n; paintRange(range);
    } else if (type === 'select' && typeof values[0][0] === 'number') value = Number(value);
    else if (type === 'list') value = value.split(/[\n,;]/).map(s => s.trim()).filter(Boolean);
    if (path === 'dcs') dcs = value; else if (path === 'options') options = value; else if (map) map.set(profile,value); else profile[path] = type === 'path' ? empty(value) : value;
    syncSegment(f); if (f.listSummary) renderListSummary(f);
    // Another field showing the same profile value (in other units) follows the edit.
    fields.forEach(o => { if (o !== f && o.prop === f.prop && !invalid.has(o.path)) setFieldValue(o, profile[o.path]); });
    // Only a provider the user selects is remembered (for turning Quad Views back on, or after DLSS is turned off).
    if (path === 'quadViews' && value !== 'None') lastProvider = value;
    change(); if (f.page === 'boost') boostChanged();
  });
  // On the Quest 3 VD route the refresh slider snaps to the Quest 3 rates.
  if (range) range.addEventListener('input',() => { if (path === 'headsetRefreshHz' && vdRoute(profile)) range.value = questRefresh(Number(range.value)); input.value = range.value; input.dispatchEvent(new Event('input',{bubbles:true})); });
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
  return f;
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
  [p => p.quadGazeGlideMs > 0, p => quad(p) && p.gaze === 'EyeTracked' && !vdRoute(p)], [p => p.quadEdgeMatch, p => effectiveFovea(p).blend > 0],
  [p => p.quadFocusFadeIn > 0, p => usesFoveatedFg(p)], [p => p.quadKeepHistoryOnSaccade, usesPeripheryStability],
  [p => p.quadBandMatch > 0, p => usesFoveatedFg(p)], [p => p.quadBandMatchColor, p => usesFoveatedFg(p) && p.quadBandMatch > 0]];
const usesFarDepth = p => Boolean(p.farDepth && !p.desktop && quad(p));
/** The recorders can run on emulated command lists (a recorder is on), and do (VrProfile.UsesRecordersEmulatedLists). */
const emulatedListsCan = p => Boolean(p.engineOptimizations && (p.engineShadowRecorder || p.engineGBufferRecorder));
/** Multi-threading without driver support is on (VrProfile.RecordersEmulatedListsOn): the pilot's choice, or, left
 *  automatic (null), the app's automatic answer (state.gpu.autoEmulatedLists, EmulatedListsAutoOn: AMD-only or
 *  Intel-only graphics), falling back to AMD-only graphics when the bridge does not send it. */
const emulatedListsOn = p => p.engineRecordersEmulatedLists ?? Boolean(typeof state === 'object' && (state?.gpu?.autoEmulatedLists ?? state?.gpu?.amdOnly));
const usesRecordersEmulatedLists = p => Boolean(emulatedListsOn(p) && emulatedListsCan(p));
// </uses-rules>
const coverageOwned = p => quad(p) || stereoCheeky(p);
const boost = p => p.cpuBoost;
// Monitor modes as "1920x1080@60" in the select; the profile keeps width, height and refresh.
const profileDefaults = {flightDisplayWidth:1920, flightDisplayHeight:1080, flightDisplayRefresh:60};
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
function buildFields() {
  // Quad Views page: provider and focus movement (with what follows the eyes) first, then the focus area's size and shape;
  // its sharpness has its own card under the coverage preview.
  let c = card('foveationControls','Foveated rendering','Set the Quad Views provider and focus tracking.');
  segmented(field(c,'quadViews','Quad Views provider',['Bundled Quad Views supports all DCS Control features.', 'Pimax native uses Quad Views from Pimax Play and is available on the Pimax route with DLSS 5 off.'],'select',[['None','Off'],['QuadViewsFoveated','Bundled Quad Views (recommended)'],['PimaxNative','Pimax native Quad Views']]),{None:'Off',QuadViewsFoveated:'Bundled',PimaxNative:'Pimax native'});
  segmented(field(c,'gaze','Focus movement','Eye tracked follows your gaze. Fixed keeps the focus area centered.','select',[['EyeTracked','Eye tracked'],['Fixed','Fixed (centered)']],p => p.quadViews !== 'None' || stereoCheeky(p),'',vdRoute),{EyeTracked:'Eye tracked',Fixed:'Fixed'});
  // The eye-tracking options (here, Eye-focus blur and G vision's Follow my eyes) are hidden on Quest 3 VD: no eye tracking.
  const tracked = p => quad(p) && p.gaze === 'EyeTracked';
  // The four eye-tracking refinements in one fold: greyed out with a fixed focus, gone on Quest 3 VD (data-hide), so a
  // pilot without eye tracking sees one line instead of four disabled rows. Its value counts the ones on.
  const GAZE_OPTIONS = ['quadSaccadeLead','quadSaccadeTail','quadGazeStabilize','quadLostGazeEase'];
  let more = disclosure(c,'Eye-tracking options','How the focus area follows your eyes.',p => !tracked(p) ? 'Eye tracked only' : `${GAZE_OPTIONS.filter(k => p[k]).length} of ${GAZE_OPTIONS.length} on`);
  more.dataset.hide = 'gaze';
  let toggles = toggleList(more);
  field(toggles,'quadSaccadeLead','Anticipate fast eye movements',['Moves the focus area ahead of fast eye movements.', 'This reduces the delay after a glance, especially with frame generation. The focus area briefly loses some sharpness.'],'toggle',null,tracked,'',vdRoute);
  field(toggles,'quadSaccadeTail','Anticipate the end of a glance',['Keeps the focus area ahead of the eye until it settles.', 'The focus area returns to its normal size as soon as your gaze settles.'],'toggle',null,p => tracked(p) && p.quadSaccadeLead,'',vdRoute);
  field(toggles,'quadGazeStabilize','Stabilize focus at rest',['Filters eye-tracker movement under half a degree.', 'This reduces shimmer along the focus edge while you look at a fixed point.'],'toggle',null,tracked,'',vdRoute);
  field(toggles,'quadLostGazeEase','Smooth return to center',['Returns the focus area to center over 150 ms when tracking is lost.', 'The focus area follows your gaze as soon as tracking resumes.'],'toggle',null,p => tracked(p),'',vdRoute);
  // Turbo (GitHub #66): for every pilot, greyed out while frame generation is on (VrProfile.UsesQuadTurbo writes it only then).
  field(c,'quadTurbo','Turbo mode',['DCS starts the next frame while the headset still shows the last one.', 'More FPS when the CPU limits your frame rate. Shows older frames when you turn your head.'],'toggle',null,p => quad(p) && p.frameGen === 'Off');
  more = disclosure(c,'Alternative provider','Use a different Quad Views build for testing.',p => p.quadViews !== 'QuadViewsFoveated' ? 'Not used' : p.quadViewsLayerDirectory ? p.quadViewsLayerDirectory.split(/[\\/]/).filter(Boolean).pop() : 'Bundled'); more.dataset.dev = '1';
  field(more,'quadViewsLayerDirectory','Alternative Quad Views provider','Select the folder of an alternate Quad Views build. An empty field uses the bundled provider, which DLSS 5 requires.','path',null,p => p.quadViews === 'QuadViewsFoveated');
  c = card('focusControls','Focus area','Set the size and resolution of the focus area.');
  segmented(field(c,'foveaSource','Focus area source',['Use Pimax Play’s Quad View settings or enter your own values below.', 'Pimax Play values are read at launch. In Set here, 30 means 30% of the view. Presets use a smaller focus area with eye tracking than with fixed focus.'],'select',[['PimaxPlay','From Pimax Play (recommended)'],['Profile','Set here']],quad,'',vdRoute),{PimaxPlay:'From Pimax Play',Profile:'Set here'});
  const pimaxBox = document.createElement('div'); pimaxBox.id = 'pimaxFovea'; pimaxBox.className = 'pimax-fovea'; pimaxBox.hidden = true; c.append(pimaxBox);
  // This profile's own focus with bundled Quad Views, edited like Pimax Play's Quick sliders and converted exactly as Pimax converts them.
  const ownFocusHidden = p => p.quadViews !== 'QuadViewsFoveated' || pimaxSource(p);
  field(c,'quadFocusScale','Center resolution','Resolution inside the focus area. Above 100% increases detail and GPU load.','number',FOCUS_RANGES.center,quad,'%',ownFocusHidden,{prop:'quadFocusScale',get:p => whole(PIMAX.centerFromDensity(p.quadFocusScale)),set:(p,v) => p.quadFocusScale = PIMAX.densityFromCenter(v)});
  field(c,'pimaxPeripheral','Peripheral resolution',['Lower values reduce GPU load outside the focus area.', 'Bundled Quad Views requires at least 16%.'],'number',FOCUS_RANGES.peripheral,quad,'%',ownFocusHidden,{prop:'peripheralScale',get:p => whole(PIMAX.peripheralPercent(p.peripheralScale)),set:(p,v) => p.peripheralScale = PIMAX.peripheryFromPercent(v)});
  field(c,'pimaxHorizontalFov','Horizontal FOV','Focus area width as a percentage of the view, using Pimax Play Quick mode units.','number',FOCUS_RANGES.fov,quad,'%',ownFocusHidden,{prop:'foveaWidth',get:p => whole(PIMAX.quickFromShare(p.foveaWidth)),set:(p,v) => p.foveaWidth = PIMAX.shareFromQuick(v)});
  field(c,'pimaxVerticalFov','Vertical FOV','Focus area height as a percentage of the view, using Pimax Play Quick mode units.','number',FOCUS_RANGES.fov,quad,'%',ownFocusHidden,{prop:'foveaHeight',get:p => whole(PIMAX.quickFromShare(p.foveaHeight)),set:(p,v) => p.foveaHeight = PIMAX.shareFromQuick(v)});
  field(c,'pimaxVerticalOffset','Vertical offset',['Moves the focus area vertically. Negative values move it down.', '100 equals one quarter of the view height. For cockpit gauges, try −10 to −20. With fixed focus, the offset is relative to the center.'],'number',[-100,100,1],quad,'',ownFocusHidden,{prop:'quadVerticalOffset',get:p => whole(PIMAX.offsetFromStored(Number(p.quadVerticalOffset) || 0)),set:(p,v) => p.quadVerticalOffset = PIMAX.storedFromOffset(v)});
  field(c,'pimaxHorizontalOffset','Horizontal offset',['Moves the fixed focus area sideways. Negative values move it inward.', 'Both eyes move as a mirror image: inward is toward the nose. 100 equals one quarter of the view width.'],'number',[-100,100,1],p => quad(p) && p.gaze === 'Fixed','',ownFocusHidden,{prop:'quadHorizontalOffset',get:p => whole(PIMAX.offsetFromStored(Number(p.quadHorizontalOffset) || 0)),set:(p,v) => p.quadHorizontalOffset = PIMAX.storedFromOffset(v)});
  // Quad Views 0035-0037: one switch hides the focus edge when the eyes move (on by default); its parts, Soft focus edge
  // among them, in Fine-tune below, all off while it is off (ConfigurationWriters.QuadViews).
  field(c,'quadHideFocusEdge','Hide the focus edge',['Reduces visible flashes along the focus edge after a quick glance.', 'Fine-tune lets you adjust the blend and other edge controls.'],'toggle',null,quad);
  const hiding = p => quad(p) && p.quadHideFocusEdge;
  // Its value counts the parts that can work in this profile (HIDE_PARTS: a greyed-out or hidden part is left out).
  more = disclosure(c,'Fine-tune','How the focus edge is hidden.',p => { if (!hiding(p)) return 'Off'; const usable = HIDE_PARTS.filter(([,can]) => can(p));
    return usable.length ? `${usable.filter(([on]) => on(p)).length} of ${usable.length} on` : 'None in use'; });
  field(more,'quadGazeGlideMs','Smooth small gaze movements',['Smooths small focus movements without delaying quick glances.', '0 turns smoothing off.'],'number',[0,100,5],p => hiding(p) && tracked(p),'ms',vdRoute);
  field(more,'quadEdgeMatch','Soft focus edge',['Blends focus detail into the lower-resolution periphery.', 'The edge is less visible, with slightly less detail in the blend band.'],'toggle',null,p => hiding(p) && effectiveFovea(p).blend > 0);
  field(more,'quadFocusFadeIn','Focus fade-in',['Fades in newly exposed detail over the specified number of frames.', '0 turns fade-in off. Requires foveated frame generation.'],'number',[0,3,.5],p => hiding(p) && usesFoveatedFg(p),'frames');
  field(more,'quadKeepHistoryOnSaccade','Keep periphery stability during glances','Keeps periphery stability active during fast eye movements.','toggle',null,p => hiding(p) && usesPeripheryStability(p));
  field(more,'quadBandMatch','Match brightness at the edge',['Matches brightness where the focus area meets the periphery.', 'Useful when DLSS 5 changes the brightness in the focus area. 0 turns matching off. Requires foveated frame generation.'],'number',[0,1,.05],p => hiding(p) && usesFoveatedFg(p),'ratio');
  field(more,'quadBandMatchColor','Match edge color','Also matches color across the focus edge.','toggle',null,p => hiding(p) && usesFoveatedFg(p) && p.quadBandMatch > 0);
  // How the edge fades and the shape: set once, folded. The value gives the edge in use (hard with Pimax Play's
  // Transition Mode Off, whatever Focus edge blending says).
  more = disclosure(c,'Shape and edge','Focus shape and edge blending.',p => { const e = effectiveFovea(p);
    return `${p.quadRoundFocus ? 'Round' : 'Rounded rectangle'} · ${e.blend > 0 ? 'Edge '+num(e.blend) : e.pimax ? 'Hard edge (Pimax Play)' : 'Hard edge'}`; });
  field(more,'quadEdgeBlend','Focus edge blending',['A wider blend gives a softer edge and a smaller area at full detail.', 'If Pimax Play supplies the settings and Transition Mode is off, the edge is hard.'],'number',[0,.5,.01],quad,'ratio');
  field(more,'quadRoundFocus','Round focus area',['Uses a circular focus area. When off, it uses a rounded rectangle with more corner coverage.', 'The central DLSS 5 area follows the same shape.'],'toggle',null,quad);
  c = card('sharpnessControls','Sharpness','Sharpen the focus area and periphery with minimal GPU cost.');
  field(c,'quadSharpening','Focus sharpening','Sharpens detail inside the focus area. 0 turns sharpening off.','number',[0,1,.01],quad,'ratio');
  field(c,'quadPeripheryContrast','Periphery contrast',['Restores contrast outside the focus area. 0 turns it off.', 'High values add shimmer. Periphery stability reduces it.'],'number',[0,1,.05],quad,'ratio');
  field(c,'quadSharpenTaper','Reduce sharpening near the edge','Gradually reduces sharpening toward the focus edge.','toggle',null,quad);
  // DLSS page: DLSS 5 (on/off, runtime file, the dxgi switch) and its image, then DCS's DLSS (presets, auto exposure, the
  // trail fixes), then Foveated Super
  // Resolution (stereo only) with the focus area it uses without Quad Views.
  c = card('dlssControls','DLSS 5','Requires the NVIDIA DLSS 5 runtime.');
  field(c,'neuralRendering','Use DLSS 5','Enables NVIDIA neural rendering. With Quad Views, it applies to the focus area.','toggle');
  field(c,'neuralRuntimePath','Runtime file',['Select nvngx_dlssnr.dll, NVIDIA’s DLSS 5 file, version 310.8 or 310.9.', 'It is not nvngx_dlss.dll, the DLSS file games ship. 310.9 is faster. 310.8 has had more testing. Patched runtimes can support RTX 20, 30 and 40 cards. Leave the field empty to use the saved, verified copy.'],'path',null,nr);
  const savedBox = document.createElement('div'); savedBox.id = 'savedRuntime'; savedBox.className = 'saved-runtime'; savedBox.hidden = true; $('setting-neuralRuntimePath').append(savedBox);
  field(c,'keepOtherDxgi','Keep existing dxgi.dll',['Keeps ReShade or another dxgi.dll-based overlay active with DLSS 5.', 'With this off, DCS Control temporarily sets the existing DLL aside. Back to stock DCS restores it.'],'toggle',null,p => Boolean(p.neuralRendering || p.foveatedDlss));
  // Area first (the biggest GPU cost), then resolution, then the look.
  c = card('dlssProcessing','DLSS 5 image','Area and scale affect GPU load. Intensity and style control the result.');
  field(c,'neuralFocusArea','DLSS 5 area',['Sets how much of the focus area DLSS 5 processes.', 'The rest uses standard DLSS. Times are for both eyes on an RTX 5090 at 1764×2480 per eye and full working scale.'],'select',[[100,'Whole focus area · 10.8 ms · default'],[90,'Central 90% · about 9.3 ms (estimated)'],[80,'Central 80% · 7.9 ms'],[70,'Central 70% · 6.4 ms'],[50,'Central 50% · 4.8 ms']],p => nr(p) && p.quadViews === 'QuadViewsFoveated' && p.quadFocusAdapter);
  field(c,'neuralWorkingScale','Working scale','Internal DLSS 5 resolution. Lower values reduce GPU load and detail.','number',[.1,1,.01],nr,'ratio');
  field(c,'neuralIntensity','Intensity','Sets how much of the DLSS 5 result is blended into the image. 1 is full strength.','number',[0,1,.01],nr,'ratio');
  segmented(field(c,'neuralStyle','Model style','Selects the DLSS 5 image style.','select',[['Standard','Standard · default'],['Natural','Natural'],['Cinematic','Cinematic']],nr),{Standard:'Standard',Natural:'Natural',Cinematic:'Cinematic'});
  more = disclosure(c,'Advanced','Edge blending and processing order.',p => !nr(p) ? 'Off' : [!p.quadNeuralEdgeFade && 'No edge fade', !p.neuralBeforeUpscaling && 'Output resolution'].filter(Boolean).join(' · ') || 'Defaults');
  toggles = toggleList(more);
  field(toggles,'quadNeuralEdgeFade','Fade DLSS 5 at the focus edge','Fades DLSS 5 color, tone and detail near the focus edge.','toggle',null,p => nr(p) && p.quadViews === 'QuadViewsFoveated' && p.quadFocusAdapter && p.neuralFocusArea >= 100 && effectiveFovea(p).blend > 0);
  field(toggles,'neuralBeforeUpscaling','Process at render resolution','Processing before upscaling is faster. Turn this off for more detail at higher GPU cost.','toggle',null,nr);
  // DCS's own DLSS: the presets (the focus area first, then around it), then DLSS improvements and its parts.
  c = card('dlssPresets','DLSS','Upscaling presets, and fixes for trails when you move.');
  // The focus preset: Cheeky's with its Quad Views focus adapter, else the engine module's per-view preset
  // (VrProfile.UsesFocusDlssPreset, on its own or with the periphery's). VR only.
  field(c,'focusDlssPreset','Focus DLSS preset','DLSS upscaling preset for the focus area. K, L and M offer more detail at higher GPU cost.','select',[[0,'Same as DCS · default'],[11,'K'],[12,'L'],[13,'M'],[5,'E']],p => ((nr(p) || p.foveatedDlss) && p.quadViews === 'QuadViewsFoveated' && p.quadFocusAdapter) || dlssViewPresetsCan(p) || p.focusDlssPreset !== 0,'',p => p.desktop);
  // The engine module's per-view preset (VrProfile.UsesPeripheryDlssPreset); ProfileValidation says what it still needs.
  field(c,'peripheryDlssPreset','Periphery DLSS preset',['Uses another DLSS preset outside the focus area. E or F is lighter and can add shimmer; M leaves fewer trails and costs more.', 'Requires the bundled Quad Views and DLSS upscaling in DCS. Changes made in flight apply at the next mission.'],'select',[['Off','Off · default'],['E','E (recommended)'],['F','F'],['M','M · fewer trails, heavier']],p => dlssViewPresetsCan(p) || p.peripheryDlssPreset !== 'Off','',p => p.desktop);
  // DLSS improvements (VrProfile.UsesDlssImprovements): one switch, in VR and on a monitor, with or without Engine
  // Optimizations; its parts in the fold below, each on its own (none needs another), greyed out while the switch is
  // off. Its value counts the parts on.
  field(c,'dlssImprovements','DLSS improvements',['Cleaner DLSS when you move: fewer trails behind canopy frames, aircraft and lights.', 'Requires DLSS upscaling in DCS. Works in flight.'],'toggle');
  more = disclosure(c,'Parts','Turn each improvement on or off.',p => !usesDlssImprovements(p) ? 'Off' : `${DLSS_PARTS.filter(k => p[k]).length} of ${DLSS_PARTS.length} on`);
  more.id = 'dlssParts';
  toggles = toggleList(more);
  // One toggle per part of C#'s DlssParts.All (the engine module's [DLSS] keys), with its label and help from there.
  // When the canopy frame and aircraft trail fix runs (VrProfile.DlssEdgeRepairLight, only in low light by default): right
  // under that part, in the same list (a greyed-out run then says its reason once).
  // A part DCS takes only when it sets up its DLSS (auto exposure, a creation flag) says so in the visible line, not
  // behind More: toggled in flight it changes nothing until the next mission load (pilot, 2026-12-06).
  const dlssPart = x => field(toggles,x.json,x.label,x.live ? x.help : x.help+' Applies at the next mission load.','toggle',null,usesDlssImprovements);
  DLSS_PART_LIST.filter(x => x.json === 'dlssEdgeRepair').forEach(dlssPart);
  segmented(field(toggles,'dlssEdgeRepairLight','Fix canopy and aircraft trails',['Low light only runs the fix at dusk and at night.', 'By day DLSS handles these edges itself, and the fix can leave a faint trail behind a fast aircraft. Always runs it in any light.'],'select',[['LowLight','Low light only · default'],['Always','Always']],p => usesDlssPart(p,'dlssEdgeRepair')),{LowLight:'Low light only',Always:'Always'});
  DLSS_PART_LIST.filter(x => x.json !== 'dlssEdgeRepair').forEach(dlssPart);
  // Hidden with Quad Views (updateControls): there DLSS 5 builds on DCS's own DLSS of the focus views.
  c = card('foveatedDlssControls','Foveated Super Resolution','Available with Quad Views off. Works with or without DLSS 5.');
  field(c,'foveatedDlss','Use Foveated Super Resolution',['Uses full-quality DLSS in the focus area and a lighter mode outside it.', 'Available in stereo with Quad Views off.'],'toggle',null,null,'',p => p.quadViews !== 'None');
  // Its own presets and periphery (VrProfile.FoveatedDlss*: Cheeky's CenterPreset, PeripheralDlaaPreset and
  // PeripheralDlaaScale), shown only while it is on; the focus choices are the Quad Views focus preset's.
  const srOff = p => !foveatedSr(p);
  field(c,'foveatedDlssCenterPreset','Focus preset','DLSS preset for the focus area. K, L and M offer more detail at higher GPU cost.','select',[[0,'Same as DCS · default'],[11,'K'],[12,'L'],[13,'M'],[5,'E']],null,'',srOff);
  field(c,'foveatedDlssPeripheryPreset','Periphery preset','DLSS preset outside the focus area. E is the lightest; K, L and M cost more.','select',[[5,'E · default'],[11,'K'],[12,'L'],[13,'M']],null,'',srOff);
  field(c,'foveatedDlssPeripheralScale','Periphery resolution','Resolution outside the focus area, as a share of what DCS renders. Lower values reduce GPU load.','number',[.2,1,.01],null,'ratio',srOff);
  c = card('stereoFocusControls','Focus area without Quad Views','Set the size of the full-resolution area in stereo VR.');
  // Stereo Cheeky (DLSS 5 or Foveated Super Resolution without Quad Views) sizes its own focus as fractions of the view.
  const stereoHidden = p => p.quadViews !== 'None';
  field(c,'foveaWidth','Focus width','Width of the full-detail area. 1 uses the full width.','number',[.1,1,.01],coverageOwned,'ratio',stereoHidden);
  field(c,'foveaHeight','Focus height','Height of the full-detail area. 1 uses the full height.','number',[.1,1,.01],coverageOwned,'ratio',stereoHidden);
  let column = document.createElement('div'); column.className = 'column'; column.id = 'neuralLeft'; $('neuralControls').append(column);
  column = document.createElement('div'); column.className = 'column'; column.id = 'neuralRight'; $('neuralControls').append(column);
  c = card('neuralLeft','Structure & appearance','Defaults: 1×, masks off.');
  field(c,'neuralLocalTone','Local tone','Adjusts local contrast.','number',[0,2,.01],nr,'×');
  field(c,'neuralLocalStructure','Local structure','Adjusts fine-detail reconstruction.','number',[0,2,.01],nr,'×');
  field(c,'neuralSkinStructure','Skin structure','Adjusts skin detail where the model’s mask applies.','number',[0,2,.01],nr,'×');
  field(c,'neuralAutomaticMask','Automatic mask','Lets the model choose which areas to process.','toggle',null,nr);
  field(c,'neuralUiCorrection','UI correction','Adjusts how the model handles HUD and cockpit text.','toggle',null,nr);
  c = card('neuralRight','Color & transfer','Defaults: 1×.');
  field(c,'neuralColorStrength','Color strength','Color reconstruction strength.','number',[0,2,.01],nr,'×');
  field(c,'neuralTransferStrength','Transfer strength','Transfer response strength.','number',[0,2,.01],nr,'×');
  field(c,'neuralPaperWhiteScale','Paper white scale','White-level multiplier.','number',[.01,8,.01],nr,'×');
  field(c,'neuralBrightnessMatch','Match brightness','Keeps the DLSS 5 area as bright as the view around it.','toggle',null,nr);
  c = card('neuralRight','Depth & motion guides','Override DCS depth and motion inputs for testing.'); c.dataset.dev = '1';
  segmented(field(c,'neuralDepth','Depth convention','Changes how DLSS 5 interprets depth data.','select',[['Game','Follow the game · default'],['Normal','Normal depth'],['Reversed','Reversed depth']],nr),{Game:'Game',Normal:'Normal',Reversed:'Reversed'});
  field(c,'neuralMotionScaleX','Motion scale X','Horizontal motion vector multiplier.','number',[-4,4,.01],nr,'×');
  field(c,'neuralMotionScaleY','Motion scale Y','Vertical motion vector multiplier.','number',[-4,4,.01],nr,'×');
  // The static Advanced image controls fold: how many model corrections are away from their defaults.
  { const ones = ['neuralLocalTone','neuralLocalStructure','neuralSkinStructure','neuralColorStrength','neuralTransferStrength','neuralPaperWhiteScale','neuralMotionScaleX','neuralMotionScaleY'];
    foldValues.push({box:$('neuralAdvanced'),value:p => { const n = ones.filter(k => Number(p[k]) !== 1).length + ['neuralAutomaticMask','neuralUiCorrection','neuralBrightnessMatch'].filter(k => p[k]).length + (p.neuralDepth !== 'Game' ? 1 : 0);
      return n ? `${n} changed` : 'All at defaults'; }}); }
  // Frame generation page. Left: how many frames are generated. Right: the DCS frame limit, how generated frames look,
  // then one fold for troubleshooting.
  c = card('framegenControls','Frame generation','Generate intermediate frames to match the headset refresh rate.');
  segmented(field(c,'frameGen','Method',['Selects the frame generation method. NVIDIA requires an RTX card. FidelityFX supports other cards.','Turning frame generation on or off applies at the next DCS start.'],'select',[['Off','Off'],['Nvidia','NVIDIA Optical Flow · RTX cards'],['FidelityFx','FidelityFX Optical Flow · other cards']]),{Off:'Off',Nvidia:'NVIDIA',FidelityFx:'FidelityFX'});
  segmented(field(c,'frameGenFactor','Generated frames',['Auto switches between 2× and 3×. Fixed 2× or 3× lets DCS render at half or a third of the refresh rate. Native shows only DCS\'s own frames until you switch to Auto or 2× with the frame generation key or Live mode.', '3× can add latency and smear during sideways motion. To use the full refresh rate when DCS can keep up, enable Only when needed. Native needs DCS\'s frame limit at the refresh rate, so in flight it can only follow a start with Match refresh or no lower limit.'],'select',[[0,'Auto · default'],[2,'2× · one generated frame'],[3,'3× · two generated frames'],[1,'Native · no generated frames']],p => p.frameGen !== 'Off'),{0:'Auto',2:'2×',3:'3×',1:'Native'});
  field(c,'frameGenAdaptiveCadence','Only when needed',['Generates frames when DCS falls below the refresh rate.', 'Requires Auto (or Native, for Auto after you switch). If Frame limit is set to Keep, DCS Control sets it to the headset refresh rate.'],'toggle',null,p => p.frameGen !== 'Off' && (p.frameGenFactor === 0 || p.frameGenFactor === 1));
  // Right after Only when needed: it decides how much GPU the generated frames take. Greyed out until it can run, but
  // never while it is on (ProfileValidation's foveated-fg-needs says why), so it can be turned off.
  field(c,'frameGenFoveated','<span class="tag">EXPERIMENTAL</span> Foveated frame generation',['Generates frames separately inside and outside the focus area. A small focus area can save GPU time and VRAM.', 'Requires bundled Quad Views and NVIDIA frame generation. A large focus area can cost more. Expect a brief pause on the loading screen.'],'toggle',null,p => p.frameGen !== 'Off' && (foveatedFgCan(p) || p.frameGenFoveated));
  // When to stop generating and how frames are buffered: the defaults suit most pilots.
  more = disclosure(c,'Advanced','Frame buffering and when to skip generation.',p => p.frameGen === 'Off' ? 'Off' : [p.frameGenPassThrough !== 'Balanced' && 'Stop generating: '+shown('frameGenPassThrough'), !p.frameGenDeepPipeline && 'No smoothness buffer', p.frameGenAsyncArm && 'Prepare in the background', p.frameGenParallelEyes && 'Generate both eyes in parallel'].filter(Boolean).join(' · ') || 'Defaults');
  segmented(field(more,'frameGenPassThrough','Stop generating',['Sets how readily native DCS frames pass through at full refresh. Applies at the next DCS start.', 'Steady waits for spare capacity. Balanced tries when DCS can sustain the refresh rate. Prefer refresh rate tries sooner and resumes generation when frames arrive late.'],'select',[['Steady','Steady'],['Balanced','Balanced · default'],['PreferRefresh','Prefer refresh rate']],p => usesAdaptiveCadence(p) || (startsNative(p) && p.frameGenAdaptiveCadence)),{Steady:'Steady',Balanced:'Balanced',PreferRefresh:'Prefer refresh rate'});
  field(more,'frameGenDeepPipeline','Smoothness buffer',['Buffers one extra frame to smooth uneven frame times.', 'Adds about 11 ms at 90 Hz while generating frames. In 3×, buffering engages when frames keep arriving late.'],'toggle',null,p => p.frameGen !== 'Off');
  // A pacing feature with a measured win (R92: leaving the F10 map 40.5 instead of 52.3 ms), so with the pacing settings, not
  // in Diagnostics (options review 2026-12-02). Off by default until a flight decides the default. After the Smoothness
  // buffer, which pilots change more often.
  field(more,'frameGenAsyncArm','Prepare in the background',['Gets the view back sooner after the F10 map or another view change.', 'Frame generation gets ready on another thread while DCS’s own frames go to the headset.'],'toggle',null,p => p.frameGen !== 'Off');
  // Developer options only (pilot, 2026-12-05): in DCS the two eyes never overlapped on the GPU (0 of 11,120 pairs) and a
  // pair cost 0.09-0.29 ms more; the parallel-eyes-off profile update set saved trues to false. Shown whenever it is on
  // (REVIEW_R7 #8: a profile the update does not reach, e.g. a 0.7.4 profile imported with a newer date, can still turn
  // it off), hidden when off without Developer options.
  field(more,'frameGenParallelEyes','Generate both eyes in parallel',['Uses one GPU queue per eye. Slower in DCS: turn it off.', 'Once off, it is under Developer options.'],'toggle',null,p => p.frameGen !== 'Off','',p => devHidden(p) && !p.frameGenParallelEyes);
  // frameGenPipelinedDeepHold has no control: it follows the Smoothness buffer (on with it, off without it) and stays in
  // the profile file only (ConfigurationWriters.Ofxr writes pipelined_deep_hold only with frameGenDeepPipeline).
  // frameGenLeaderLeadFixed (OFXR leader_lead_fixed, patch 0133) has no control either: off until a flight shows a gain.
  // frameGenHelmetSymbologyOff (GitHub #64) neither: the helmet symbology layer off, for a live A/B of its cost.
  // The custom limit right under the select that enables it; the refresh rate source before the value it replaces.
  c = card('pacingControls','DCS frame limit','Applied at launch. Back to stock DCS restores the original limit.');
  segmented(field(c,'fpsLimit','Frame limit',['Match refresh caps DCS at the rate needed by the headset and frame generation.', 'Keep uses the DCS cap unless Only when needed is active. Custom sets a cap in FPS.'],'select',[['Preserve','Keep the current DCS limit'],['MatchRefresh','Match refresh (recommended)'],['RuntimeHeadroom','Very high (300 FPS)'],['Custom','Custom limit']]),{Preserve:'Keep',MatchRefresh:'Match refresh',RuntimeHeadroom:'300 FPS',Custom:'Custom'});
  field(c,'renderedFpsCap','Custom limit','Maximum FPS rendered by DCS, before frame generation.','number',[30,300,.5],p => p.fpsLimit === 'Custom','FPS');
  field(c,'refreshFromHeadset','Use the headset\'s refresh rate','Uses the rate the headset runs at now (Pimax Play), or the one set in SteamVR.','toggle',null,null,'',vdRoute);
  // Its help says which value is used while the rate is read from the headset (updateControls).
  field(c,'headsetRefreshHz','Headset refresh rate','Refresh rate used for frame pacing.','number',[50,240,.5],p => !followsHeadset(p),'Hz');
  field(c,'disableDcsVSync','Disable desktop VSync','Prevents monitor VSync from limiting DCS. Headset sync is unchanged.','toggle');
  c = card('pacingControls','Image quality','Control artifacts in generated frames.');
  segmented(field(c,'frameGenHelmetSymbols','Helmet symbols',['Reduces double images during head turns with Sharp HUD on or off.', 'Best covers the whole sharp area of Quad Views. Faster saves video memory but can occasionally cut off symbols at the edge of the sharp area during fast head turns. Off restores the 0.7.7 behavior.'],'select',[['Best','Best · default'],['Faster','Faster'],['Off','Off']],helmetSymbolsAvailable));
  field(c,'frameGenHudSymbology','<span class="tag">EXPERIMENTAL</span> Sharp HUD',['Keeps the HUD sharper during fast motion.', 'Helmet symbols work independently. Updates symbols at DCS’s HUD rate, about 20 Hz. Uses about 0.15 ms of GPU time and 160 MB of VRAM.'],'toggle',null,p => p.frameGen !== 'Off');
  field(c,'smoothCursor','Smooth mouse cursor','Interpolates cursor position in generated frames. Click positions are unchanged.','toggle',null,p => p.frameGen !== 'Off');
  // Generated-frame quality options (OFXR 0104), NVIDIA only: Developer options only (data-dev). None showed a visible
  // gain in flight and DLSS improvements removes the trails they were for, so a pilot profile loads them off
  // (VrProfile.ForPilots). Hidden with FidelityFX as the Optical flow fold is; the fold is gone when all its settings are
  // (data-hide).
  { const nvidia = p => p.frameGen === 'Nvidia', fineTuneHidden = p => p.frameGen === 'FidelityFx', ones = ['frameGenSkyOcclusion','frameGenCover','frameGenHudGuard','frameGenEdgeChoice','frameGenMaskBand'];
    more = disclosure(c,'Fine-tune','Reduces artifacts around your aircraft in external views. NVIDIA only. Off by default.',p => { const n = nvidia(p) ? ones.filter(k => p[k]).length : 0; return n ? n+' on' : 'All off'; }); more.dataset.hide = 'flow'; more.dataset.dev = '1'; more.id = 'frameGenFineTune';
    toggles = toggleList(more);
    field(toggles,'frameGenSkyOcclusion','Reduce aircraft trails against the sky',['Reduces ghosting behind aircraft against the sky, especially at night.', 'The HUD and smoke keep their usual blend.'],'toggle',null,nvidia,'',fineTuneHidden);
    field(toggles,'frameGenCover','Keep distant aircraft whole',['Reduces ghosting on distant aircraft by extending motion across the whole aircraft.', 'Applies at the next DCS start.'],'toggle',null,nvidia,'',fineTuneHidden);
    field(toggles,'frameGenHudGuard','Stabilize the HUD against the sky','Reduces smearing of HUD markings and dark aircraft against the sky.','toggle',null,nvidia,'',fineTuneHidden);
    field(toggles,'frameGenEdgeChoice','Sharper moving edges','Reduces artifacts where objects with different motion meet.','toggle',null,nvidia,'',fineTuneHidden);
    field(toggles,'frameGenMaskBand','Reduce artifacts at cockpit edges','Uses DCS motion data up to the cockpit frame.','toggle',null,nvidia,'',fineTuneHidden); }
  // NVIDIA Optical Flow only: gone with FidelityFX, greyed out while frame generation is off.
  const fidelity = p => p.frameGen === 'FidelityFx';
  more = disclosure(c,'Optical flow','Motion estimation for NVIDIA frame generation.',() => `${shown('nvidiaFlowScale')} · ${shown('flowPreset')}${profile.bidirectionalFlow ? ' · Both ways' : ''}`); more.dataset.hide = 'flow';
  segmented(field(more,'nvidiaFlowScale','Optical flow resolution',['Higher resolution estimates motion in more detail and uses more GPU.', 'With foveated frame generation, this applies to the focus area. The periphery uses its own resolution.'],'select',[[50,'50% · default'],[75,'75%'],[100,'100% · full']],flow,'',fidelity),{50:'50%',75:'75%',100:'100%'});
  segmented(field(more,'flowPreset','Optical flow quality','Slower presets analyze motion more closely and use more GPU time.','select',[['Fast','Fast'],['Medium','Medium · default'],['Slow','Slow · most analysis']],flow,'',fidelity),{Fast:'Fast',Medium:'Medium',Slow:'Slow'});
  // Offline it made the flow 4-17 % worse on dusk and night frames (fg-lowlight 2026-11-29): shown with Developer options, or while
  // on so it can be turned off (options review 2026-12-02); the profile keeps it either way.
  field(more,'bidirectionalFlow','Bidirectional flow','Estimates motion in both directions. Uses more GPU.','toggle',null,flow,'',p => fidelity(p) || !p.developerOptions && !p.bidirectionalFlow);
  more = disclosure(c,'Diagnostics','Overlay and frame generation logs.',p => `${['showOverlay','diagnosticRecorder','diagnosticFrameRecords'].filter(k => p[k]).length} of 3 on`);
  toggles = toggleList(more);
  field(toggles,'showOverlay','FPS counter',['Keeps the frame generation FPS counter on screen all the time.', 'The headset panel can be shown and hidden in flight.'],'toggle',null,p => p.frameGen !== 'Off');
  field(toggles,'diagnosticRecorder','Frame generation log','Writes a frame generation log during flight.','toggle',null,p => p.frameGen !== 'Off');
  field(toggles,'diagnosticFrameRecords','Log every frame','Adds one log entry per frame. The log can grow to 1 GB.','toggle',null,p => p.frameGen !== 'Off' && p.diagnosticRecorder);
  // CPU Boost page: started with Launch DCS, undone when DCS exits.
  c = card('boostControls','CPU Boost','Applied at launch and reverted when DCS exits.');
  field(c,'cpuBoost','CPU Boost','Prioritizes DCS and assigns selected background processes to other cores.','toggle');
  segmented(field(c,'boostDcsPriority','DCS priority','Above normal is recommended. High can leave too little CPU time for audio, input and headset services.','select',[['Normal','Normal'],['AboveNormal','Above normal · recommended'],['High','High']],boost),{Normal:'Normal',AboveNormal:'Above normal',High:'High'});
  // What moves aside while DCS runs; the count leaves out the VR runtime row where it cannot work (Pimax route only).
  more = disclosure(c,'Other programs','CPU priority and core assignment for background apps.',p => { if (!boost(p)) return 'Off'; const keys = [!p.desktop && p.runtime === 'Pimax' && 'boostMoveVrRuntime','boostMoveBackgroundApps','boostElevated'].filter(Boolean); return `${keys.filter(k => p[k]).length} of ${keys.length} on`; });
  // Pimax route only: BoostPlanner.VrRuntimeServices moves nothing on the SteamVR and Quest 3 VD routes (their compositors stay put).
  field(more,'boostMoveVrRuntime','Move Pimax services to other cores','Keeps Pimax runtime and headset services off the main DCS cores.','toggle',null,p => boost(p) && !p.desktop && p.runtime === 'Pimax','',p => p.desktop);
  field(more,'boostMoveBackgroundApps','Move background apps','Runs listed programs at below-normal priority on slower cores while DCS runs.','toggle',null,boost);
  field(more,'boostBackgroundApps','Background apps','Use the names shown in Task Manager’s Details tab, one per line. Omit .exe. Wildcards * and ? are supported.','list',null,p => boost(p) && p.boostMoveBackgroundApps);
  field(more,'boostElevated','Administrator rights',['Allows CPU Boost to move system services. Windows asks for permission at launch.', 'DCS still runs under your user account.'],'toggle',null,boost);
  // Flight helpers: each one on its own, with or without CPU Boost; started with Launch DCS, undone when DCS exits.
  // At the top of the right column, above the plan; the VR-only helpers are hidden with Optimizations only.
  c = card('helperControls','Flight helpers','Optional changes applied at launch and reverted when DCS exits.');
  field(c,'freeVram','Free VRAM before flight',['Closes selected programs at launch to free video memory.', 'Programs receive a normal close request first.'],'toggle');
  const vram = p => p.freeVram;
  field(c,'freeVramApps','Programs to close',['Use process names from Task Manager, one per line, without .exe. Wildcards * and ? are supported.', 'Leave voice chat and recording tools out of the list if you use them in flight.'],'list',null,vram);
  more = disclosure(c,'Close and reopen','How apps are closed and whether they reopen.',p => !vram(p) ? 'Off' : [p.freeVramReopen ? 'Reopened after the flight' : 'Not reopened', p.freeVramForce && 'Ended if stuck'].filter(Boolean).join(' · '));
  toggles = toggleList(more);
  field(toggles,'freeVramReopen','Reopen after DCS exits','Restarts the programs closed at launch.','toggle',null,vram);
  field(toggles,'freeVramForce','Force close unresponsive programs',['Force-closes listed programs that ignore the close request; unsaved work is lost.', 'Programs get 5 seconds to close on their own first.'],'toggle',null,vram);
  field(c,'pauseTobiiDesktop','Pause the desktop Tobii eye tracker',['Pauses a desktop Tobii Eye Tracker 5 or 4C while DCS runs, so it leaves the headset’s eye tracking alone.', 'Requires administrator permission.'],'toggle',null,p => !p.desktop,'',p => p.desktop || vdRoute(p));
  field(c,'smallDcsWindow','Smaller VR mirror window',['Sets the desktop DCS window to 1280×720 to reduce GPU and VRAM use.', 'Headset resolution is unchanged. Back to stock DCS restores the previous window settings.'],'toggle',null,p => !p.desktop,'',p => p.desktop);
  field(c,'lowerMonitor','Switch monitor mode during flight',['Uses the display mode below while DCS runs.', 'Windows restores the original mode on exit or restart. HDR is unchanged.'],'toggle',null,p => !p.desktop,'',p => p.desktop);
  field(c,'flightDisplayMode','Monitor mode in flight','Select a mode supported by the main monitor. 1920×1080 at 60 Hz is a good starting point.','select',[[displayModeKey(profileDefaults),displayModeLabel(profileDefaults)]],p => p.lowerMonitor && !p.desktop,'',p => p.desktop,
    {prop:'flightDisplayMode',get:p => displayModeKey(p),set:(p,v) => { const [w,h,hz] = v.split(/[x@]/).map(Number); p.flightDisplayWidth = w; p.flightDisplayHeight = h; p.flightDisplayRefresh = hz; }});
  // Engine Optimizations page: the DcsQvCull module, installed in Saved Games with the profile.
  const engine = p => p.engineOptimizations;
  c = card('engineControls','Engine Optimizations',['Reduce CPU overhead while preserving image quality.','In CPU-bound tests FPS rose by about 20% in a light scene and 35–44% in a heavy one. Expect little change when the graphics card or the refresh rate is the limit.']);
  field(c,'engineOptimizations','Enable Engine Optimizations',['Applies to every DCS launch, including Steam and desktop shortcuts.', 'The module runs from Saved Games. Back to stock DCS removes it. Each part finds the DCS code it needs and stays off if it can’t.'],'toggle');
  // [Model] RecordersEmulatedLists, automatic: on for AMD-only or Intel-only graphics, off elsewhere (untested on NVIDIA without lists) until the pilot turns it on.
  // Shown only where it can matter (EngineOptimizations.ShowsEmulatedListsOption): an AMD-only PC or a module log with DriverCommandLists=0.
  // With driver command lists the module ignores it. Read when DCS starts, so not live.
  field(c,'engineRecordersEmulatedLists','Multi-threading without driver support',['Runs Multi-threaded G-buffer and Multi-threaded shadows on graphics drivers without support for them, with a smaller expected gain.', 'On by default with AMD or Intel graphics. Applies at the next DCS start.'],'toggle',null,emulatedListsCan,'',emulatedListsHidden,{prop:'engineRecordersEmulatedLists',get:emulatedListsOn,set:(p,v) => p.engineRecordersEmulatedLists = v});
  // The parts, biggest measured gain first, folded: all on is the tested set.
  // The fold counts like the Engine row on the Overview: the terrain prefetch fix is one more part when it skips repeats.
  more = disclosure(c,'Individual optimizations','Toggle each optimization separately for troubleshooting.',p => `${ENGINE_PARTS.filter(k => p[k]).length + (p.boostPrefetch === 'Skip' ? 1 : 0)} of ${ENGINE_PARTS.length + 1} on`);
  more = toggleList(more);
  field(more,'engineGBufferRecorder','Multi-threaded G-buffer','Moves G-buffer recording to worker threads. FPS rose 22–24% in external view on DCS 2.9.30 with driver command lists.','toggle',null,engine);
  field(more,'engineModelAllocator','Model data allocator','Gives model threads separate memory pools, so they wait less on each other.','toggle',null,engine);
  field(more,'engineShaderTimeCache','Streaming timer cache','Reads the clock less often during texture streaming.','toggle',null,engine);
  field(more,'engineTaskQueueClock','Task queue clock cache','Reads the clock less often at the start of each frame.','toggle',null,engine);
  segmented(field(more,'boostPrefetch','Terrain prefetch fix','Skips repeated memory prefetch requests from terrain threads.','select',[['Off','Off'],['Observe','Observe · count only'],['Skip','Skip repeats · recommended']],engine),{Off:'Off',Observe:'Observe',Skip:'Skip'});
  field(more,'engineShadowRecorder','Multi-threaded shadows','Records shadows on worker threads. 3–5% more FPS in our test, with slightly higher total CPU use.','toggle',null,engine);
  field(more,'engineShadowInstancing','Faster shadow drawing','Groups shadow drawing and skips repeated shadow work.','toggle',null,engine);
  field(more,'engineCostWeights','Balance culling by object cost','Distributes visibility checks based on estimated object cost.','toggle',null,engine);
  field(more,'enginePartitionBoost','Culling partition boost','Splits visibility checks into more evenly sized batches.','toggle',null,engine);
  field(more,'engineTextureDedupe','Skip duplicate texture requests','Skips repeated requests for the same texture.','toggle',null,engine);
  field(more,'engineEffectBufferSkip','Skip duplicate effect data','Skips effect data updates when the values are unchanged.','toggle',null,engine);
  field(more,'enginePlainCounter','Lock-free statistics counter','Reduces waits between model threads.','toggle',null,engine);
  field(more,'engineFrameHeap','Frame memory per thread','Gives each thread its own temporary frame memory.','toggle',null,engine);
  field(more,'engineStateFilter','Redundant state filter','Skips duplicate graphics state changes. Turns itself off if a DCS update changes this code.','toggle',null,engine);
  // [D3D] EmptyItemSkip=1 (VrProfile.UsesEmptyItemSkip): needs Skip duplicate texture requests and Faster terrain and shader paths.
  field(more,'engineEmptyItemSkip','Leave out empty terrain items',['Skips terrain objects that DCS would draw with nothing in view, with the same image. Checks itself against DCS’s own drawing and turns itself off if anything differs.', 'Needs Skip duplicate texture requests and Faster terrain and shader paths.'],
    'toggle',null,p => engine(p) && p.engineTextureDedupe && p.engineFastShaderPaths,'',p => !emptyItemSkipShown(p));
  field(more,'engineBeeps','In-flight toggle beeps','One beep when disabled, two when enabled.','toggle',null,engine);
  const cpuOpt = toggleList(disclosure(c,'CPU optimizations',
    'Optional settings for loading, simulation, frame pacing and audio. Off by default. Apply at the next DCS start.',
    p => `${[p.engineCpuOptInflate,p.engineCpuOptTerrain,p.engineCpuOptGroundRoutes,
      p.engineCpuOptLowPowerPacer,p.engineCpuOptSoundCull && !p.binauralAudio].filter(Boolean).length} of ${lowPowerPacerShown(p) ? 5 : 4} selected`));
  // With or without Engine Optimizations (VrProfile.UsesCpuOpt): the module is installed for them alone too.
  field(cpuOpt,'engineCpuOptInflate','Faster asset decompression','Speeds up decompression for supported texture and model archives. The output is unchanged.',
    'toggle');
  field(cpuOpt,'engineCpuOptTerrain','Alternative terrain lookup',["Uses its own terrain lookup instead of DCS's. Slower than DCS's own in testing.", 'Turns itself off if a DCS update changes this code.'],
    'toggle');
  field(cpuOpt,'engineCpuOptGroundRoutes','Faster ground vehicle routes',['Optimizes route searches for moving ground vehicles.', 'Turns itself off if a DCS update changes this code.'],
    'toggle');
  // AMD CPUs only (MONITORX): greyed out on another CPU, where it does nothing (state.gpu.amdCpu false; null: unknown).
  // A profile that has it on there (made on an AMD PC) can still switch it off; once off it is greyed out.
  // R127 live: no change (the same MWAITX idea as DcsQvCull's pacer). Shown with Developer options, or while on so it can
  // be turned off (options review 2026-12-02); the profile keeps it either way.
  field(cpuOpt,'engineCpuOptLowPowerPacer','Low-power frame pacing (AMD)',['Lets supported AMD CPUs idle briefly while waiting for a frame.', 'Other CPUs use standard pacing.'],
    'toggle',null,lowPowerPacerEditable,'',p => !lowPowerPacerShown(p),null,'Needs an AMD CPU.');
  field(cpuOpt,'engineCpuOptSoundCull','Reduce sound update frequency',['Caps sound updates at 60 Hz and checks distant silent sources less often.', 'Some sounds update later. Turns itself off if a DCS update changes this code.'],
    'toggle',null,p => !p.binauralAudio,'',null,null,['3D headphone audio takes priority.','binauralAudio']);
  // GPU savings in their own fold after the CPU parts, with how many are on: the card itself is about the CPU, and the
  // rows at its top pushed the parts below the fold. Faster terrain and shader paths, Faster distant trees, Packed distant
  // trees and Faster object culling first (on by default; [D3D] BillboardVbSpread=256, BillboardPack=272 and [ChainFast]
  // AsubGpuGrid=1, live). Packed distant trees rides on Faster distant trees (VrProfile.UsesBillboardPack).
  // The two that change the image (off by default) come first: they are the ones a pilot decides on. The exact ones follow,
  // each saying so in its visible line.
  const gpuFold = toggleList(disclosure(c,'GPU savings','Less GPU time per frame. Skip hidden water changes the image slightly and is off by default.',p => `${GPU_SAVINGS.filter(k => p[k]).length} of ${gpuSavingsShown(p).length} on`));
  field(gpuFold,'engineShadowCache','Cache distant shadows',['Reuses distant shadows while the view is still, for example paused or in the F11 camera. In flight it saves nothing and costs a little GPU time.', 'Tree shadows from roughly 70 m to 1.5 km may move less smoothly.'],'toggle',null,engine,'',p => !shadowCacheShown(p));
  // 0.7: [Water] SkipHiddenWater=3 (no-submit, not exact for a few frames; off by default) and [D3D] EarlyShaders=3
  // (SSAO water skip + hot-air idle skip, both the stock picture; small, so one switch; on by default since the small
  // exact levers round). Live like the other engine parts.
  field(gpuFold,'engineWaterSkip','Skip hidden water',['Skips rendering water when it is out of view.', 'Water may take a few frames to appear as it comes into view.'],'toggle',null,engine);
  field(gpuFold,'engineFastShaderPaths','Faster terrain and shader paths','Speeds up DCS’s terrain and shader work, with the same image.','toggle',null,engine);
  // Faster distant trees covers the trees' flat shadows too ([D3D] BillboardVbSpread).
  field(gpuFold,'engineBillboardSpread','Faster distant trees','Draws distant trees and their shadows faster, with the same image.','toggle',null,engine);
  field(gpuFold,'engineBillboardPack','Packed distant trees',['Draws distant trees 16 at a time, and their shadows too on NVIDIA cards, with the same image.', 'It checks itself against DCS’s own drawing and turns itself off if anything differs.'],'toggle',null,p => engine(p) && p.engineBillboardSpread);
  field(gpuFold,'engineTreeCull','Cull hidden distant trees','Skips distant trees hidden behind hills or other trees while the GPU is the limit, with the same image.','toggle',null,p => engine(p) && p.engineBillboardSpread && p.engineBillboardPack,'',p => !treeCullShown(p));
  field(gpuFold,'engineAsubGpuGrid','Faster object culling','Speeds up DCS’s check of what is in view, with the same image.','toggle',null,engine);
  field(gpuFold,'engineIdleEffectSkip','Skip unused effects','Skips water and heat-haze work that changes nothing on screen.','toggle',null,engine);
  // Shader preparation ([Model] ShaderCachePrewarm / ShaderCompileWorkers): read when DCS starts, so not live.
  more = disclosure(c,'Advanced','Shader cache and compilation settings.',p => `${p.engineShaderCachePrewarm ? 'Menu prep on' : 'Menu prep off'} · ${p.engineShaderCompileWorkers ? p.engineShaderCompileWorkers + ' threads' : 'Auto threads'}`);
  field(more,'engineShaderCachePrewarm','Prepare shaders in the main menu',['Prepares shaders in the main menu after a DCS or app update.', 'With this off, shader preparation runs during the first few minutes of flight.'],'toggle',null,engine);
  segmented(field(more,'engineShaderCompileWorkers','Shader compile threads','More threads can finish preparation sooner, leaving less CPU time for DCS.','select',[[0,'Auto · recommended'],[2,'2'],[4,'4'],[6,'6']],engine),{0:'Auto',2:'2',4:'4',6:'6'});
  more = disclosure(c,'Developer options','Override files and timing for module development.',p => p.engineDevMode ? 'Developer mode on' : 'Off'); more.dataset.dev = '1';
  field(more,'engineTimerRefreshUs','Streaming timer refresh','Time between updates to the cached streaming clock.','number',[250,2000,50],p => engine(p) && (p.engineShaderTimeCache || p.engineTaskQueueClock),'µs');
  field(more,'engineDevMode','Developer mode',['Reloads the selected module when its file changes.', 'Engine settings come from the selected INI file while Developer mode is on.'],'toggle',null,engine);
  field(more,'engineDevPayloadPath','Developer payload','Select a DcsQvCullPayload.dll to test. If it is missing, DCS uses the bundled module.','path',null,p => engine(p) && p.engineDevMode);
  field(more,'engineDevIniPath','Developer settings file','Select a DcsQvCull.ini to test. A run_suite.flag in the same folder starts the test suite.','path',null,p => engine(p) && p.engineDevMode);
  field(more,'engineDiagnosticHooks','Keep measurement hooks active','Keeps test hooks active outside the test suite. Uses extra CPU time.','toggle',null,engine);
  // DCS & headset page.
  c = card('gameControls','DCS','Check the detected folders or set them manually.');
  field(c,'dcs','DCS executable','Select DCS.exe in the game’s bin folder.','path');
  field(c,'options','DCS settings file','Select options.lua in Saved Games\\DCS\\Config.','path');
  field(c,'keepDcsLauncher','Show the DCS launcher',['Opens the DCS launcher first. Click Play there to start DCS.', 'Back to stock DCS restores the launcher.'],'toggle');
  // Pupil shift (native/pupil_shift): an OpenXR layer first in the chain; it needs the gaze of eye-tracked Quad Views.
  const pupil = p => p.pupilShift;
  // Perception page: the eye distance DCS renders with first, since Pupil shift and Depth boost build on it.
  c = card('eyeControls','Eye distance','Sets the size and depth of the world.');
  segmented(field(c,'eyeDistance','Eye distance',['Controls the eye separation used to render the scene. This affects scale and depth.', 'The headset setting is recommended. Back to stock DCS restores DCS’s original IPD setting.'],'select',[['Headset','The headset\'s own (recommended)'],['DcsCustom','DCS\'s custom IPD (as set in DCS)'],['Manual','Set here']],p => !p.desktop),{Headset:'Headset\'s own',DcsCustom:'DCS custom IPD',Manual:'Set here'});
  field(c,'eyeDistanceMm','Manual eye distance','Sets eye separation when Eye distance is set manually.','number',[50,80,.5],p => !p.desktop && p.eyeDistance === 'Manual','mm');
  { const ipd = document.createElement('p'); ipd.className = 'pimax-note card-note'; ipd.id = 'pupilIpd'; ipd.hidden = true; c.append(ipd); }
  c = card('pupilControls','<span class="tag">EXPERIMENTAL</span> Pupil shift',['Keeps the cockpit still when only your eyes move.','If the cockpit moves more with it on, turn it off.']);
  needsNote(c,'pupilNeeds');
  // Pupil shift and Depth boost follow the eyes: Quest 3 VD has no eye tracking (fixed focus), so they are greyed out there.
  field(c,'pupilShift','Pupil shift','Requires eye tracking.','toggle',null,p => !vdRoute(p));
  more = disclosure(c,'Advanced','Eye geometry and headset focal distance.',() => `Radius ${shown('pupilShiftEyeRadiusMm')} · Image ${shown('pupilShiftVirtualImageM')}`);
  field(more,'pupilShiftEyeRadiusMm','Eye rotation radius','Distance from the eye’s center of rotation to the pupil. Typical range is 10–11 mm.','number',[5,15,.5],pupil,'mm');
  field(more,'pupilShiftVirtualImageM','Lens image distance','The headset’s virtual image distance. Typical range is 1–2 m.','number',[.5,5,.1],pupil,'m');
  // Periphery stability (native/quadviews/dcsvr_perception.h): a pass in the bundled Quad Views, fixed or eye-tracked focus.
  const stability = p => p.peripheryStability;
  c = card('stabilityControls','Periphery stability',['Reduces edge shimmer in the periphery. Requires Bundled Quad Views.','Applies to lines such as canopy frames, power lines and the horizon outside the focus area.']);
  field(c,'peripheryStability','Periphery stability','Reduces flicker from frame to frame outside the focus area.','toggle');
  field(c,'peripheryStabilityStrength','Strength','Higher values reduce shimmer more and leave faint trails behind moving objects. Start at 0.5.','number',[0,1,.05],stability,'ratio');
  // Depth boost (same layer, its own switch): the render IPD rises while you look far and returns in the cockpit.
  const depth = p => p.depthBoost, realistic = p => p.depthBoost && p.depthBoostMode !== 'Enhanced', enhanced = p => p.depthBoost && p.depthBoostMode === 'Enhanced';
  // Only the selected mode's strength and distances are shown, so the card never shows two Strength sliders.
  const enhancedMode = p => p.depthBoostMode === 'Enhanced';
  c = card('depthControls','<span class="tag">EXPERIMENTAL</span> Depth boost','Increases perceived depth outside the cockpit. Requires eye tracking.');
  needsNote(c,'depthNeeds');
  field(c,'depthBoost','Depth boost',['Cockpit displays, lighting and the HUD are unchanged.', 'For landings, set Off near the ground under Advanced.'],'toggle',null,p => !vdRoute(p));
  segmented(field(c,'depthBoostMode','Mode','Realistic adds depth beyond 150 m. Enhanced starts at 3 m and makes the outside world look smaller.','select',[['Realistic','Realistic (recommended)'],['Enhanced','Enhanced: more depth, not realistic']],depth),{Realistic:'Realistic',Enhanced:'Enhanced'});
  field(c,'depthBoostRealisticMax','Strength','Sets maximum depth boost at long distances.','number',[1,1.5,.05],realistic,'×',enhancedMode);
  field(c,'depthBoostMax','Strength','Sets maximum depth boost from 50 m.','number',[1,2,.05],enhanced,'×',p => !enhancedMode(p));
  more = disclosure(c,'Advanced','Effect distances and protection for your aircraft.',p => (p.depthBoostMode === 'Enhanced' ? '' : `${shown('depthBoostFarStartM')} → ${shown('depthBoostFarFullM')} · `) + 'cockpit ' + shown('depthBoostNearM'));
  field(more,'depthBoostFarStartM','Start distance','Distance at which depth boost begins.','number',[50,1000,10],realistic,'m',enhancedMode);
  field(more,'depthBoostFarFullM','Full-strength distance','Distance at which depth boost reaches full strength.','number',[60,3000,10],realistic,'m',enhancedMode);
  field(more,'depthBoostNearM','Cockpit distance','Looking closer than this keeps the previous depth boost for the outside view.','number',[.5,5,.1],depth,'m');
  // [DepthBoost] MinAglM with the engine's height above the ground ([Perception] AltitudeExport): 0 is off.
  field(more,'depthBoostMinAglM','Off near the ground','Below this height above the ground, depth boost fades out smoothly. Useful for landings. 0 is off.','number',[0,3000,10],depth,'m');
  field(more,'ownAircraftTrueDepth','Own aircraft at true depth','Keeps other seats and crew stations at their real distance.','toggle',null,depth);
  // Far depth (docs/FAR_DEPTH.md): bundled Quad Views shifts each eye's image with the depth the engine module measures.
  c = card('farDepthControls','Far depth',['Increases perceived depth for distant aircraft, ships and terrain.','Applies from 50 m to 2 km, with or without Depth boost or eye tracking.']);
  needsNote(c,'farDepthNeeds');
  field(c,'farDepth','Far depth',['Cockpit depth is unchanged. Costs under 0.1 ms per frame.', 'With Depth boost on, it grows with the boosted eye distance too.'],'toggle');
  segmented(field(c,'farDepthPreset','Strength','Default is a good starting point.','select',[['Subtle','Subtle'],['Default','Default'],['Strong','Strong']],p => p.farDepth),{Subtle:'Subtle',Default:'Default',Strong:'Strong'});
  // Visual realism page: the engine module's color modes and [VrFx] effects (installed for them alone too, in its
  // Perception-only mode). Main controls in the cards, the rest in Advanced folds.
  const vrOnly = p => !p.desktop;
  c = card('colorControls','Color','Set the headset color mode. Change modes in flight with the shortcut under Keys & headset panel.');
  segmented(field(c,'colorMode','Color mode',['Fix corrects black levels and matches brightness between eyes. Enhanced adds filmic color and light adaptation.', 'Enhanced also enables Night vision and Light glare. GPU cost is about 0.05 ms for Fix and 0.1 ms for Enhanced.', 'Turn off Color Grading in DCS graphics settings to use Fix or Enhanced.'],'select',[['Off','Off · DCS\'s own image'],['Fix','Fix · true blacks, even eyes'],['Enhanced','Enhanced · Fix plus filmic color, night vision, glare']],vrOnly),{Off:'Off',Fix:'Fix',Enhanced:'Enhanced'});
  segmented(field(c,'panelGamut','Panel color correction',['Reduces oversaturation on Crystal Super wide-gamut panels.', 'Requires Fix or Enhanced. HUD and MFD colors are unchanged. Use either this correction or Pimax’s.'],'select',[[0,'Off · default'],[1,'Full'],[2,'Half']],colorOn),{0:'Off',1:'Full',2:'Half'});
  // Only the chosen mode's fine-tuning shows. With the color mode key, the other mode keeps the values set while it was chosen.
  const fixHidden = p => p.colorMode !== 'Fix', enhancedHidden = p => p.colorMode !== 'Enhanced';
  { const tip = document.createElement('p'); tip.className = 'fine'; tip.id = 'colorTuneTip'; tip.textContent = 'Choose Fix or Enhanced to fine-tune it.'; c.append(tip); }
  more = disclosure(c,'Fine-tune Fix','Exposure, saturation and light adaptation.',() => tuneSummary('colorFixExposureEv','colorFixSaturation')); more.dataset.hide = 'fix';
  field(more,'colorFixExposureEv','Brightness','0 = unchanged. +1 is twice as bright, −1 half as bright.','number',[-2,2,.1],fixOn,'stops',fixHidden);
  field(more,'colorFixNightEv','Night brightness','At night only. Raise it if nights are too dark: +1 is twice as bright.','number',[-2,2,.1],fixOn,'stops',fixHidden);
  field(more,'colorFixSaturation','Saturation','Color intensity: 1 = as DCS, 1.2 = 20% more. Brightness stays the same.','number',[.5,1.5,.05],fixOn,'×',fixHidden);
  field(more,'colorFixWarmth','Golden-hour warmth','Warmer light near sunrise and sunset only.','number',[0,1,.05],fixOn,'ratio',fixHidden);
  field(more,'colorFixAdaptBright','Eye adaptation to bright','How slowly your eyes adjust to brighter light, on top of DCS. 0 = DCS only.','number',[0,10,.1],fixOn,'s',fixHidden);
  field(more,'colorFixAdaptDark','Eye adaptation to dark','How slowly your eyes adjust to the dark, on top of DCS. 0 = DCS only.','number',[0,30,.5],fixOn,'s',fixHidden);
  more = disclosure(c,'Fine-tune Enhanced','Exposure, saturation and light adaptation.',() => tuneSummary('colorEnhancedExposureEv','colorEnhancedSaturation')); more.dataset.hide = 'enhanced';
  field(more,'colorEnhancedExposureEv','Brightness','0 = unchanged. +1 is twice as bright, −1 half as bright.','number',[-2,2,.1],enhancedOn,'stops',enhancedHidden);
  field(more,'colorEnhancedNightEv','Night brightness','At night only. Raise it if nights are too dark: +1 is twice as bright.','number',[-2,2,.1],enhancedOn,'stops',enhancedHidden);
  field(more,'colorEnhancedSaturation','Saturation','Color intensity: 1 = as DCS, 1.2 = 20% more. Brightness stays the same.','number',[.5,1.5,.05],enhancedOn,'×',enhancedHidden);
  field(more,'colorEnhancedWarmth','Golden-hour warmth','Warmer light near sunrise and sunset only.','number',[0,1,.05],enhancedOn,'ratio',enhancedHidden);
  field(more,'colorEnhancedAdaptBright','Eye adaptation to bright','How slowly your eyes adjust to brighter light, on top of DCS. 0 = DCS only.','number',[0,10,.1],enhancedOn,'s',enhancedHidden);
  field(more,'colorEnhancedAdaptDark','Eye adaptation to dark','How slowly your eyes adjust to the dark, on top of DCS. 0 = DCS only.','number',[0,30,.5],enhancedOn,'s',enhancedHidden);
  c = card('enhancedControls','Night vision and glare','Available in Enhanced color mode.');
  needsNote(c,'enhancedNeeds');
  field(c,'nightVision','Night vision',['Reduces color in dark scenes. Lights, instruments and the HUD keep their color.', 'Adds a slight blue-gray tint to shadows at night. Costs about 0.08 ms.'],'toggle',null,enhancedOn);
  field(c,'nightVisionStrength','Night vision strength','Sets the strength of the night color effect. 0 uses the original image.','number',[0,1,.05],p => enhancedOn(p) && p.nightVision,'ratio');
  field(c,'glare','Light glare','Adds a halo to bright lights, fires and afterburners. Costs about 0.1 ms.','toggle',null,enhancedOn);
  field(c,'glareStrength','Glare strength','Sets the brightness of the halo.','number',[0,1,.05],p => enhancedOn(p) && p.glare,'ratio');
  more = disclosure(c,'Advanced','Adaptation color and halo shape.',() => `blue ${shown('nightVisionBlue')} · halo ${shown('glareRadius')}`);
  field(more,'nightVisionBlue','Blue tint','Adds a blue tint to dark areas. 0 is neutral gray.','number',[0,1,.05],p => enhancedOn(p) && p.nightVision,'ratio');
  field(more,'nightVisionBlur','Night softness','Softens fine detail in dark areas. 0 keeps full sharpness.','number',[0,1,.05],p => enhancedOn(p) && p.nightVision,'ratio');
  field(more,'nightVisionScotopic','Full night vision threshold','Brightness below which full night vision applies. Higher values make it start earlier at dusk.','number',[.0005,.5,.0005],p => enhancedOn(p) && p.nightVision,'cd/m²');
  field(more,'nightVisionPhotopic','Daylight vision threshold','Brightness at which full color returns. Set at least four times the night threshold.','number',[.05,100,.05],p => enhancedOn(p) && p.nightVision,'cd/m²');
  field(more,'glareThresholdEv','Glare threshold','Sets how many stops brighter a light must be than its surroundings. Lower values add glare to more lights.','number',[0,8,.5],p => enhancedOn(p) && p.glare,'stops');
  field(more,'glareRadius','Halo size','Halo size in degrees.','number',[1,20,1],p => enhancedOn(p) && p.glare,'°');
  field(more,'glareStreak','Star streaks','Controls the strength of six-pointed streaks. 0 shows only a halo.','number',[0,1,.05],p => enhancedOn(p) && p.glare,'ratio');
  // G vision first: every VR pilot can use it; Eye-focus blur needs eye tracking.
  c = card('gVisionControls','G vision','Simulates tunnel vision and blackout under high G, and red-out under negative G.');
  field(c,'gVision','G-force vision effects',['Adds gray-out, tunnel vision and blackout under sustained G.', 'Works with DCS’s own G effect. Costs about 0.04 ms while active.'],'toggle',null,vrOnly);
  field(c,'gVisionStrength','Effect strength','Sets the strength of color loss, tunnel vision and darkening. At 1, full blackout is possible.','number',[0,1,.05],gVisionOn,'ratio');
  more = disclosure(c,'Advanced','G effect mode, tolerance and gaze tracking.',() => `${shown('gVisionMode')} · ${shown('gVisionTolerance')}`);
  segmented(field(more,'gVisionMode','Mode',['Auto follows the DCS G-EFFECT setting.', 'Complement adds tunnel vision and color loss. Full also darkens the view. Setting G-EFFECT to None in DCS also disables DCS G-LOC.'],'select',[['Auto','Auto · default'],['Complement','Complement DCS'],['Full','Full']],gVisionOn),{Auto:'Auto',Complement:'Complement',Full:'Full'});
  field(more,'gVisionTolerance','G tolerance','Sustained G at which blackout begins. Gray-out starts about 1.2 G lower.','number',[4,10,.5],gVisionOn,'G');
  // Red-out is drawn only when G vision does the full effect (vrfx EffectiveGvMode 2): Full, or Auto with DCS's G-EFFECT
  // read as None. Auto with the option not read is Complement in the engine (no red-out): greyed out too (REVIEW_R5 #11).
  // Greyed out otherwise, value kept (options review 2026-12-02).
  field(more,'gVisionRedout','Red-out (negative G)',['Adds a red tint below about −2 G.', 'Only when G-force vision effects draws the full effect. Otherwise DCS draws its own red.'],'toggle',null,redoutRuns,'',null,null,
    p => gVisionOn(p) ? [p.gVisionMode === 'Complement' ? 'Choose Mode Full to use this.' : p.gVisionMode === 'Auto' && dcsGEffect() === '' ? 'Choose Mode Full to use this. DCS’s G-EFFECT setting couldn’t be read.' : 'Choose Mode Full, or set G-EFFECT to None in DCS, to use this.','gVisionMode'] : null);
  field(more,'gVisionUseGaze','Follow eye tracking','Centers tunnel vision on your gaze. With eye tracking off, it stays centered.','toggle',null,gVisionOn,'',vdRoute);
  c = card('gazeDofControls','Eye-focus blur','Softens objects outside the distance you’re looking at. Requires eye tracking.');
  needsNote(c,'gazeDofNeeds');
  field(c,'gazeDof','Eye-focus blur',['Blurs objects nearer or farther than the point you’re looking at. Requires eye tracking.', 'The blur clears during eye movements. Some users find the effect uncomfortable. Costs about 0.18 ms.'],'toggle',null,p => layerGaze(p) || Boolean(p.gazeDof),'',vdRoute);
  field(c,'gazeDofStrength','Blur strength','Sets the amount of blur. Try 0.5 for a subtle effect.','number',[0,1,.05],usesGazeDof,'ratio');
  more = disclosure(c,'Advanced','Blur strength, timing and exclusions.',() => `${shown('gazeDofMaxArcmin')} · settle ${shown('gazeDofSettleMs')}`);
  field(more,'gazeDofMaxArcmin','Maximum blur','Maximum blur in arcminutes.','number',[1,20,1],usesGazeDof,'arcmin');
  field(more,'gazeDofSaccadeRelease','Sharp during eye movements','Clears blur while your eyes move. With this off, blur persists through quick glances at the same distance.','toggle',null,usesGazeDof);
  field(more,'gazeDofSettleMs','Settle time','Time the view stays sharp after your gaze moves.','number',[0,500,10],usesGazeDof,'ms');
  field(more,'gazeDofFadeInMs','Blur fade-in','Time it takes for blur to return after your gaze settles.','number',[50,1000,10],usesGazeDof,'ms');
  field(more,'gazeDofToleranceD','Depth of focus','Depth range kept sharp, in diopters. A wider range gives less blur.','number',[.1,1,.05],usesGazeDof,'D');
  field(more,'gazeDofFoveaGuardDeg','Sharp zone around gaze','Keeps a zone around your gaze sharp. The value is its radius in degrees.','number',[0,5,.5],usesGazeDof,'°');
  field(more,'gazeDofPupilMm','Pupil size','Larger pupils produce more blur. Use 0 to adjust pupil size automatically with scene brightness.','number',[0,8,.5],usesGazeDof,'mm');
  // Audio page: 3D headphone audio (the engine module's [Audio]; every key applies in flight). The generic HRTF is
  // selected out of the box; Head size is the personalisation everybody gets; a personal SOFA file is an extra.
  const audioOn = usesBinauralAudio;
  c = card('audioControls','<span class="tag">EXPERIMENTAL</span> 3D headphone audio',['Hear the direction of aircraft, engines and cockpit sounds through headphones.','Works in VR and on a monitor. DCS still handles radio and intercom audio.']);
  needsNote(c,'audioNeeds');
  field(c,'binauralAudio','Enable 3D headphone audio',['Keeps DCS’s distance, Doppler and canopy effects.', 'Radio and intercom keep their original mix. Use the in-flight key to compare.'],'toggle');
  field(c,'headCircumferenceCm','Head circumference','Measure just above your eyebrows and ears. 57 cm is the default.','number',[48,66,.5],audioOn,'cm');
  { const row = document.createElement('div'); row.className = 'inline-actions head-presets'; row.id = 'headPresets';
    row.innerHTML = [['Small',54],['Medium',57],['Large',60]].map(([t,v]) => `<button type="button" class="button quiet" data-head="${v}" aria-label="Head size ${t}, ${v} cm">${t} · ${v} cm</button>`).join('');
    $('setting-headCircumferenceCm').append(row);
    row.addEventListener('click',e => { const b = e.target.closest('[data-head]'); if (!b || b.disabled || busy) return; const f = fields.find(x => x.path === 'headCircumferenceCm');
      f.input.value = b.dataset.head; f.input.dispatchEvent(new Event('input',{bubbles:true})); }); }
  field(c,'binauralHrtf','HRTF profile',['Use the generic profile or import a personal SOFA measurement.', 'An HRTF describes how the head and ears affect sound from each direction. The generic profile uses the Neumann KU100 from SADIE II.'],'select',[['default','Generic (KU100) · default']],audioOn);
  { const row = document.createElement('div'); row.className = 'inline-actions'; row.id = 'hrtfActions';
    row.innerHTML = '<button type="button" class="button secondary" id="hrtfImport">Import SOFA…</button><button type="button" class="button quiet" id="hrtfRemove">Remove</button>';
    const form = document.createElement('form'); form.id = 'hrtfNameForm'; form.className = 'preset-form'; form.hidden = true;
    form.innerHTML = '<label class="fine" for="hrtfNameInput" id="hrtfNameLabel">That name is taken. Name:</label><input id="hrtfNameInput" type="text" maxlength="64" spellcheck="false" autocomplete="off"><button class="button primary" type="submit">Import</button><button class="button quiet" type="button" id="hrtfNameCancel">Cancel</button>';
    const report = document.createElement('div'); report.id = 'hrtfReport'; report.className = 'pimax-note'; report.hidden = true; report.setAttribute('role','status');
    $('setting-binauralHrtf').append(row, form, report);
    $('hrtfImport').addEventListener('click',() => importHrtf());
    $('hrtfRemove').addEventListener('click',() => removeHrtf());
    form.addEventListener('submit',e => { e.preventDefault(); importHrtf($('hrtfNameInput').value.trim()); });
    $('hrtfNameCancel').addEventListener('click',() => { form.hidden = true; }); }
  field(c,'binauralLateHeadTracking','Update head tracking between frames',['Keeps sounds in place during quick head turns in VR.', 'Reads your head position at every sound update instead of every frame.'],'toggle',null,p => audioOn(p) && !p.desktop && state?.headPoseLayer !== false);
  // Cockpit space (docs/COCKPIT_SPACE.md): the cockpit's reflections and a short tail; Off is 3D sound as before.
  segmented(field(c,'cockpitSpace','<span class="tag">EXPERIMENTAL</span> Cockpit space',['Adds reflections from the canopy and cockpit panels so sounds feel less enclosed in the headphones.', 'The effect fades in external views and changes with the canopy position.'],
    'select',[['0','Off'],['1','Subtle · default'],['2','Normal'],['3','Strong']],audioOn,'',null,{prop:'cockpitSpace',get:p => String(p.cockpitSpace ?? 1),set:(p,v) => p.cockpitSpace = Number(v)}),{0:'Off',1:'Subtle',2:'Normal',3:'Strong'});
  more = disclosure(c,'Advanced','Sound limit, audio level and CPU budget.',p => `${shown('binauralMaxObjects')} sounds · Level ${shown('binauralLevelTrimDb')} · CPU ${shown('binauralCpuBudgetPercent')}${spaceOn(p) && p.cockpitSpaceFamily && p.cockpitSpaceFamily !== 'auto' ? ' · '+shown('cockpitSpaceFamily') : ''}`);
  field(more,'binauralNearField','Per-ear positioning for close sounds','Positions nearby switches and voices separately for each ear.','toggle',null,audioOn);
  field(more,'cockpitSpaceFamily','Cockpit type','Auto selects a cockpit based on your aircraft.','select',[['auto','Auto · default'],['bubble','Bubble canopy'],['framed','Framed canopy'],['helicopter','Helicopter cabin'],['warbird','Warbird'],['transport','Transport flight deck'],['generic','Generic']],spaceOn);
  field(more,'cockpitSpaceCanopy','Adjust reflections with canopy position','Reduces cockpit reflections when the canopy opens.','toggle',null,spaceOn);
  field(more,'binauralMaxObjects','Maximum 3D sounds','Applies 3D positioning to the loudest sounds up to this limit. Other sounds use DCS panning.','number',[8,64,1],audioOn,'');
  field(more,'binauralLevelTrimDb','3D sound level','Adjusts the level of 3D sounds relative to the DCS mix. 0 dB keeps the original level.','number',[-12,6,.5],audioOn,'dB');
  field(more,'binauralCpuBudgetPercent','CPU budget','Limits the time spent processing each audio block. A lower budget can reduce the number of 3D sounds.','number',[5,50,1],audioOn,'%');
  more = disclosure(c,'Diagnostics','Log individual sound sources.',p => p.binauralLogVoices ? 'Sound log on' : 'Off');
  field(more,'binauralLogVoices','Sound log','Adds per-source diagnostics to the engine module’s log folder.','toggle',null,audioOn);
  // The in-headset panel (OFXR): with frame generation always; without it OFXR is loaded only to draw the panel.
  const panelOn = headsetPanelWanted;
  c = card('panelControls','Headset panel (OSD)',['Show or hide performance and feature status in the headset.','It shows FPS, DLSS 5, Engine Optimizations, Pupil shift, Depth boost and Far depth.']);
  field(c,'headsetPanel','Headset panel','Shows the headset panel when frame generation is off.','toggle',null,p => !p.desktop && p.frameGen === 'Off','',p => p.frameGen !== 'Off');
  { const always = document.createElement('p'); always.className = 'fine'; always.id = 'headsetPanelAlways'; always.textContent = 'The headset panel is always on with Frame generation.'; $('setting-headsetPanel').after(always); }
  more = disclosure(c,'Panel options','Panel position, visibility and VRAM usage.',p => !panelOn(p) ? 'Off' : `${shown('headsetPanelPosition')} · ${p.diagnosticOverlayAtStart ? 'Shown at start' : 'Hidden at start'}${p.diagnosticVram ? ' · VRAM counter' : ''}`);
  field(more,'diagnosticOverlayAtStart','Visible at start','Shows the panel automatically at the start of each flight.','toggle',null,panelOn);
  field(more,'diagnosticVram','VRAM counter','Shows video memory usage in the panel.','toggle',null,panelOn);
  field(more,'headsetPanelPosition','Position','Sets which corner of the headset view shows the panel.','select',[['UpperRight','Upper right · default'],['UpperLeft','Upper left'],['LowerRight','Lower right'],['LowerLeft','Lower left']],panelOn);
  // Every in-flight key in one card, in the rail's order: capture fields, greyed out while their feature is off in this
  // profile. With Optimizations only, the VR keys are hidden: only the Engine Optimizations key works on a monitor.
  const vrKey = p => p.desktop;
  c = card('keysControls','In-flight keys','Click a shortcut and press the new keys. Press Esc to cancel.');
  field(c,'diagnosticOverlayKey','Headset panel','Shows or hides the headset panel. A joystick button works too.','hotkey',null,HOTKEYS.diagnosticOverlayKey.used,'',vrKey);
  field(c,'frameGenModeKey','Frame generation',['Each press goes to the next mode: Native, Auto, 2×, as far as the flight allows (a flight that cannot change its multiplier: Native and its fixed one only). The headset panel shows the new mode for a moment. A joystick button works too (of two identical sticks, the first one).','Applies at the next DCS start. Bound, Match refresh sets DCS\'s frame limit to the full refresh rate so Native is not held at half.'],'hotkey',null,HOTKEYS.frameGenModeKey.used,'',vrKey);
  field(c,'engineToggleKey','Engine Optimizations','Toggles Engine Optimizations. One beep means off, two mean on.','hotkey',null,HOTKEYS.engineToggleKey.used);
  field(c,'neuralToggleKey','DLSS 5','Toggles DLSS 5 during flight.','hotkey',null,HOTKEYS.neuralToggleKey.used,'',vrKey);
  field(c,'pupilShiftToggleKey','Pupil shift','Toggles Pupil shift. A low beep means off, a high beep means on.','hotkey',null,HOTKEYS.pupilShiftToggleKey.used,'',vrKey);
  field(c,'depthBoostToggleKey','Depth boost','Toggles Depth boost. A low beep means off, a high beep means on.','hotkey',null,HOTKEYS.depthBoostToggleKey.used,'',vrKey);
  field(c,'farDepthToggleKey','Far depth','Toggles Far depth. One low beep means off, two high beeps mean on.','hotkey',null,HOTKEYS.farDepthToggleKey.used,'',vrKey);
  field(c,'colorModeKey','Color mode','Cycles through Off, Fix and Enhanced. The mode is signaled with one, two or three beeps.','hotkey',null,HOTKEYS.colorModeKey.used,'',vrKey);
  field(c,'audioToggleKey','3D audio','Switches between DCS panning and 3D headphone audio.','hotkey',null,HOTKEYS.audioToggleKey.used);
  // The module's own keys apply to every key above, so the note sits under the card heading, not under the last key.
  { const fixed = document.createElement('p'); fixed.className = 'fine keys-reserved'; fixed.textContent = 'Not available: Ctrl+Alt with F8 to F12, Page Up or Page Down (used by Engine Optimizations).'; c.querySelector('.card-heading').after(fixed); }
  // The headset software this profile uses and what runs now; the Sboys driver (Sboys route only), then the override.
  c = card('headsetControls','Headset software','The selected headset uses Pimax Play, SteamVR or Virtual Desktop.');
  { const line = document.createElement('p'); line.className = 'headset-active'; line.id = 'headsetActive';
    // Another headset's OpenXR runtime (Varjo, Meta, Virtual Desktop…): one plain line on what works with it.
    const other = document.createElement('p'); other.className = 'fine'; other.id = 'otherRuntime'; other.hidden = true; c.append(line, other, $('sboysCard')); }
  // VR add-ons, a page of its own: other programs' OpenXR layers (OtherLayers.AddOns), one line each, with Off for DCS
  // where its manifest allows it (VrProfile.LayersOffForDcs). On every route: Optimizations only uses the same switches.
  const headsetCard = c;
  c = card('addOnControls','Programs on this PC',['Off for DCS turns one off when DCS starts from here. Other games keep it.','Only programs that allow this have the switch. For the others, use their own app. It applies at the next Launch DCS.']);
  { const list = document.createElement('div'); list.id = 'addOnList'; list.className = 'addon-list'; c.append(list);
    list.addEventListener('change', e => {
      const name = e.target.dataset.off; if (!name) return;
      const now = (profile.layersOffForDcs ?? []).filter(n => n.toLowerCase() !== name.toLowerCase()); if (e.target.checked) now.push(name);
      // The page's profile has every setting (JsonData.ProfileNode): empty is the default, saved as nothing.
      profile.layersOffForDcs = now;
      change();
    }); }
  // VectorXR (an OpenXR layer of another program) is turned off for DCS; this keeps its head rotation (Pivot) on.
  field(c,'keepVectorXrHeadRotation','Keep VectorXR head rotation',['Lets VectorXR’s Pivot turn your view further than your head.', 'Turn off VectorXR’s other modules for DCS: DCS Control does their work. Its Quadviews can stay on when Quad Views is off here.'],'toggle',null,p => !p.desktop,'',p => p.desktop || (!p.keepVectorXrHeadRotation && !vectorXrFound()));
  c = headsetCard;
  more = disclosure(c,'Runtime override','Use a runtime manifest outside the Windows OpenXR registry.',p => p.runtimeManifestPath ? p.runtimeManifestPath.split(/[\\/]/).pop() : 'Registered runtime');
  field(more,'runtimeManifestPath','OpenXR runtime file','Select an OpenXR runtime manifest. Leave blank to use the registered runtime. Ignored in Optimizations only.','path',null,p => !p.desktop);
  // Why a greyed-out setting waits (field()'s why), for the fields that do not set one: what to turn on or choose first.
  const because = (test,text) => fields.filter(test).forEach(f => { if (!f.why) f.why = text; }), at = (...paths) => f => paths.includes(f.path), fgOff = p => p.frameGen === 'Off';
  const qvWhy = p => p.quadViews !== 'QuadViewsFoveated' ? 'Choose Bundled Quad Views as the provider to change these.' : 'Not with an alternative Quad Views provider.', bundledWhy = 'Needs the bundled Quad Views (Quad Views page).';
  const dlssWhy = 'Turn on DLSS 5 above to change these.', fgWhy = 'Choose a Frame generation method to change these.', engineWhy = 'Turn on Engine Optimizations to change these.', boostWhy = 'Turn on CPU Boost to change these.';
  const enhancedWhy = 'Choose Enhanced in Color mode to change these.';
  // DLSS improvements' parts: greyed out while the switch is off (each needs only the switch, never another part).
  because(at(...DLSS_PARTS),'Turn on DLSS improvements to use this.');
  because(at('dlssEdgeRepairLight'),p => !usesDlssImprovements(p) ? 'Turn on DLSS improvements to use this.' : 'Turn on Canopy frame and aircraft trails to use this.');
  because(at('quadTurbo'),p => !quad(p) ? qvWhy(p) : 'Turn off frame generation to use this.');
  because(at('quadSaccadeLead','quadGazeStabilize'),p => !quad(p) ? qvWhy(p) : 'Needs Focus movement: Eye tracked.');
  because(at('quadLostGazeEase'),p => !quad(p) ? qvWhy(p) : 'Needs Focus movement: Eye tracked.');
  for (const k of ['quadFocusFadeIn','quadBandMatch','quadBandMatchColor']) because(at(k),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? 'Turn on Hide the focus edge to use this.' : !usesFoveatedFg(p) ? 'Needs foveated frame generation.' : 'Set Match brightness at the edge above 0.');
  because(at('quadGazeGlideMs'),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? 'Turn on Hide the focus edge to use this.' : 'Needs Focus movement: Eye tracked.');
  because(at('quadKeepHistoryOnSaccade'),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? 'Turn on Hide the focus edge to use this.' : ['Turn on Periphery stability to use this.','peripheryStability']);
  // With Pimax Play's values and its Transition Mode Off the edge is hard whatever Focus edge blending says: the link
  // then goes to the focus area values.
  const noEdgeWhy = (p,text) => effectiveFovea(p).pimax ? ['Turn on Transition Mode in Pimax Play, or set the focus area here.','foveaSource'] : [text,'quadEdgeBlend'];
  because(at('quadEdgeMatch'),p => !quad(p) ? qvWhy(p) : !p.quadHideFocusEdge ? 'Turn on Hide the focus edge to use this.' : noEdgeWhy(p,'Set Focus edge blending above 0.'));
  because(at('pimaxHorizontalOffset'),p => !quad(p) ? qvWhy(p) : 'Needs Focus movement: Fixed.');
  because(at('quadSaccadeTail'),p => !quad(p) ? qvWhy(p) : p.gaze !== 'EyeTracked' ? 'Needs Focus movement: Eye tracked.' : 'Turn on Anticipate fast eye movements to use this.');
  because(f => f.condition === quad,qvWhy);
  because(at('neuralFocusArea'),p => !nr(p) ? dlssWhy : p.quadViews !== 'QuadViewsFoveated' ? bundledWhy : null);
  because(at('quadNeuralEdgeFade'),p => !nr(p) ? dlssWhy : p.quadViews !== 'QuadViewsFoveated' ? bundledWhy : p.neuralFocusArea < 100 ? 'Set DLSS 5 area to Whole focus area to use this.' : effectiveFovea(p).blend > 0 ? null : noEdgeWhy(p,'Set Focus edge blending above 0 on the Quad Views page.'));
  because(f => f.condition === nr,dlssWhy);
  because(at('keepOtherDxgi'),'Turn on DLSS 5 or Foveated Super Resolution to change this.');
  // Focus area without Quad Views: sized by DLSS 5 or Foveated Super Resolution (its periphery is in its own card).
  const stereoWhy = 'Turn on DLSS 5 or Foveated Super Resolution to change these.';
  because(f => f.condition === coverageOwned,stereoWhy);
  because(at('frameGenAdaptiveCadence'),p => fgOff(p) ? fgWhy : 'Set Generated frames to Auto to use this.');
  because(at('frameGenPassThrough'),p => fgOff(p) ? fgWhy : p.frameGenFactor !== 0 && p.frameGenFactor !== 1 ? 'Set Generated frames to Auto to use this.' : 'Turn on Only when needed to use this.');
  because(at('frameGenHudSymbology'),fgWhy);
  because(at('frameGenHelmetSymbols'),p => p.desktop ? 'Available in VR.' : fgOff(p) ? fgWhy : 'This profile needs Sharp HUD on to correct helmet symbols.');
  because(at('diagnosticFrameRecords'),p => fgOff(p) ? fgWhy : 'Turn on Frame generation log to use this.');
  because(f => f.condition === flow,p => fgOff(p) ? fgWhy : 'NVIDIA Optical Flow only.');
  because(at('frameGenFoveated'),p => fgOff(p) ? fgWhy : p.frameGen !== 'Nvidia' ? 'NVIDIA frame generation only.' : ['Needs the bundled Quad Views (Quad Views page).','quadViews']);
  because(at('frameGenFactor','frameGenDeepPipeline','smoothCursor','frameGenParallelEyes','frameGenAsyncArm','showOverlay','diagnosticRecorder'),fgWhy);
  because(at('renderedFpsCap'),'Choose Custom limit in Frame limit to use this.');
  because(at('engineTimerRefreshUs'),p => !engine(p) ? engineWhy : 'Turn on Streaming timer cache or Task queue clock cache to use this.');
  because(at('engineDevPayloadPath','engineDevIniPath'),p => !engine(p) ? engineWhy : 'Turn on Developer mode to use this.');
  because(at('engineBillboardPack'),p => !engine(p) ? engineWhy : 'Turn on Faster distant trees to use this.');
  because(at('engineTreeCull'),p => !engine(p) ? engineWhy : 'Turn on Packed distant trees to use this.');
  because(at('engineEmptyItemSkip'),p => !engine(p) ? engineWhy : !p.engineTextureDedupe ? 'Turn on Skip duplicate texture requests to use this.' : 'Turn on Faster terrain and shader paths to use this.');
  because(f => f.condition === engine,engineWhy);
  because(at('boostMoveVrRuntime'),p => !boost(p) ? boostWhy : 'Requires the Pimax route.');
  because(at('boostBackgroundApps'),p => !boost(p) ? boostWhy : 'Turn on Move background apps to edit this list.');
  because(f => f.condition === boost,boostWhy);
  because(f => f.condition === vram,'Turn on Free VRAM before flight to change these.');
  because(at('eyeDistanceMm'),'Choose Set here in Eye distance to use this.');
  because(f => f.condition === pupil,'Turn on Pupil shift to change these.');
  because(f => f.condition === stability,'Turn on Periphery stability to change this.');
  because(f => [depth,realistic,enhanced].includes(f.condition),'Turn on Depth boost to change these.');
  because(at('farDepthPreset'),'Turn on Far depth to change this.');
  because(at('panelGamut'),'Choose Fix or Enhanced in Color mode to use this.');
  // Night vision and glare, and Eye-focus blur, say what they need in the note at the top of their card.
  because(at('nightVision','glare','gazeDof'),() => null);
  because(f => f.condition === fixOn,'Choose Fix in Color mode to change these.');
  because(f => f.condition === enhancedOn,enhancedWhy);
  because(f => f.path.startsWith('nightVision'),p => !enhancedOn(p) ? null : 'Turn on Night vision to change these.');
  because(f => f.path.startsWith('glare'),p => !enhancedOn(p) ? null : 'Turn on Light glare to change these.');
  because(f => f.condition === usesGazeDof,p => !layerGaze(p) ? null : 'Turn on Eye-focus blur to change these.');
  because(f => f.condition === gVisionOn,'Turn on G-force vision effects to change these.');
  because(at('binauralLateHeadTracking'),p => !audioOn(p) ? 'Turn on 3D headphone audio to change this.' : p.desktop ? 'In VR only. On a monitor, sounds follow DCS\'s own head position.' : 'Not available in this version of DCS Control.');
  because(f => f.condition === audioOn,'Turn on 3D headphone audio to change these.');
  because(f => f.condition === spaceOn,p => !audioOn(p) ? 'Turn on 3D headphone audio to change these.' : 'Turn on Cockpit space to change these.');
  because(at('headsetPanel'),'In VR only.');
  because(f => f.condition === panelOn,p => p.desktop ? 'In VR only.' : 'Turn on the headset panel, or Frame generation, to change these.');
  const keyFeature = {frameGenModeKey:'frame generation',diagnosticOverlayKey:'the headset panel',engineToggleKey:'Engine Optimizations',neuralToggleKey:'DLSS 5',pupilShiftToggleKey:'Pupil shift',farDepthToggleKey:'Far depth',depthBoostToggleKey:'Depth boost',audioToggleKey:'3D headphone audio'};
  fields.filter(f => f.type === 'hotkey' && !f.why).forEach(f => f.why = keyFeature[f.path] ? `Used when ${keyFeature[f.path]} is on.` : 'Used in VR only.');
}
/** Home: Quad Views, DLSS 5 and frame generation as the three steps of the image (Image), Engine Optimizations and CPU
 *  Boost as rows (Performance). Each has its switch; its name opens its page. */
const FEATURE_STEPS = {quad:'1 · Render', dlss:'2 · Upscale', framegen:'3 · More frames'};
const pageIcon = id => `<svg class="home-icon" viewBox="0 0 24 24" aria-hidden="true"><path d="${pages.find(p => p[0] === id)[4]}"/></svg>`;
function buildFeatureList() {
  const item = ([key,title,,target]) => {
    const stage = key in FEATURE_STEPS, name = `<button type="button" class="home-name" data-open-page="${target}" title="Open ${title} settings"><b id="featureTitle-${key}">${title}</b><small class="feature-summary" id="featureSummary-${key}"></small></button>`;
    const sw = `<input type="checkbox" class="switch" role="switch" id="featureCheck-${key}" data-feature="${key}" aria-labelledby="featureTitle-${key}" aria-describedby="featureSummary-${key}">`;
    return stage ? `<div class="feature home-stage" id="feature-${key}"><div class="home-stage-top"><small>${FEATURE_STEPS[key]}</small>${sw}</div>${name}<div class="feature-notes" id="featureNotes-${key}"></div></div>`
      : `<div class="feature home-row" id="feature-${key}">${pageIcon(target)}${name}${sw}<div class="feature-notes" id="featureNotes-${key}"></div></div>`;
  };
  $('homeChain').innerHTML = FEATURES.filter(([key]) => key in FEATURE_STEPS).map(item).join('<span class="home-arrow" aria-hidden="true">›</span>');
  $('homePerformance').innerHTML = FEATURES.filter(([key]) => !(key in FEATURE_STEPS)).map(item).join('');
  $('featureList').addEventListener('change',e => {
    if (busy) return;
    // In the headset: Audio and the headset panel switch their own setting, through its field (the same checks as on its page).
    const path = e.target.dataset?.homeField;
    if (path) { const f = fields.find(x => x.path === path); if (f && !f.input.disabled) { f.input.checked = e.target.checked; f.input.dispatchEvent(new Event('change')); } else e.target.checked = !e.target.checked; return; }
    const key = e.target.dataset?.feature; if (!key) return;
    setFeature(profile,key,e.target.checked); change(); if (key === 'boost') boostChanged();
  });
}
/** Under the Image steps: what reaches the headset, from the same values as the Frame generation page's numbers. Nothing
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
function renderHomeOutput() {
  // While DCS runs, what reaches the headset is what was applied, not the draft.
  const out = $('homeOutput'), p = state?.dcsRunning && state.appliedDraft ? state.appliedDraft : profile, o = homeOutput(p, state);
  out.hidden = !o; out.innerHTML = o ? `In the headset <b>up to ${o.fps} FPS</b> at ${o.hz} Hz` : '';
}
function navigate(id) {
  // The VR pages are hidden with Optimizations only: whatever leads there (Ctrl+number, a link, search) opens Home.
  if (profile?.desktop && VR_PAGES.includes(id)) id = 'overview';
  const entry = pages.find(p => p[0] === id); if (!entry) return; page = id;
  pages.forEach(p => { $('page-'+p[0]).hidden = p[0] !== id; $('nav-'+p[0]).classList.toggle('selected',p[0] === id); $('nav-'+p[0]).setAttribute('aria-current',p[0] === id ? 'page' : 'false'); });
  $('pageTitle').textContent = entry[1]; $('pageDescription').textContent = entry[2]; $('scrollArea').scrollTop = 0;
  // The preset button sits next to Home's title.
  $('headingPreset').hidden = id !== 'overview';
  if (id === 'foveation' && profile) rereadPimax(false);
  if (id === 'boost' && profile) refreshBoostPlan(0);
  if (id === 'engine' && profile) refreshEngine();
  if (id === 'pupil' && profile) { renderPupilNeeds(); refreshPupil(); }
  if (id === 'foveation' && profile) renderStabilityNeeds();
  if (id === 'visual' && profile) renderVisualNeeds();
  if (id === 'audio' && profile) { renderAudioNeeds(); refreshAudio(); }
  if (id === 'support' && profile) { refreshDlssFocus(); refreshRan(); }
  if (id === 'guide') renderGuide();
  if (id === 'overview' && profile) loadFlight();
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
function renderPimax() {
  const box = $('pimaxFovea'), pimax = state?.pimax, mode = profile.quadViews === 'PimaxNative' ? 'native' : pimaxSource(profile) ? 'bundled' : null;
  box.hidden = !mode; if (!mode || !pimax) return;
  const reread = '<button type="button" class="button quiet" id="rereadPimax">Re-read</button>';
  if (!pimax.found) { box.innerHTML = `<div class="pimax-head"><div><b>Pimax Play settings not found</b><small>${escape(pimax.path)}</small></div>${reread}</div><p class="fine">${mode === 'bundled' ? "This profile's own focus values are used until Pimax Play's settings can be read. Choose Set here to edit them." : 'Pimax applies its own values.'}</p>`; return; }
  // A preset (Performance, Balanced, Quality, Extreme): its values are built into Pimax and not saved; the measured ones
  // (PimaxPresets) are stated, with the focus size. The Custom page's sliders are not in use, so none are shown.
  // Quad View Off in Pimax (level -1) is not a preset: a warning for Pimax native Quad Views (no focus area), a plain
  // note for bundled (it renders this profile's own values).
  if (pimax.preset) {
    const off = !!pimax.quadViewsOff, head = off ? 'Pimax · Quad View Off' : `Pimax · Quad View preset ${escape(pimax.presetName)}`;
    const note = mode === 'bundled' ? escape(pimax.presetNote) : off ? escape(pimax.nativeOffWarning) : 'Pimax native Quad Views applies its preset itself. Nothing is written to Pimax.';
    const warn = mode === 'bundled' ? pimaxUnreadable(pimax) && !off : off, known = pimax.converted?.preset ? pimax.converted : null;
    const size = known ? `<p class="fine" id="pimaxFocusSize">${mode === 'bundled' ? `Focus area: ${focusShare(effectiveFovea(profile).w,effectiveFovea(profile).h)}, ${profile.gaze === 'Fixed' ? 'with a fixed focus' : 'with eye tracking'}.` : `Pimax\'s own Quad Views renders a focus ${focusShare(known.nativeWidth,known.nativeHeight)} with this preset and eye tracking, ${focusShare(known.fixedWidth,known.fixedHeight)} without.`}</p>` : '';
    box.innerHTML = `<div class="pimax-head"><div><b>${head}</b><small title="${escape(pimax.path)}">Saved ${new Date(pimax.modified).toLocaleString('en-GB')}</small></div>${reread}</div><p class="${warn ? 'pimax-note warn' : mode === 'bundled' ? 'pimax-note' : 'fine'}">${note}</p>${size}`; return; }
  // Exactly what Pimax Play's Quad View page shows for the selected mode: its labels, its order, its rounding.
  const open = Boolean(box.querySelector('details.pimax-details')?.open);
  // With bundled Quad Views, Pimax Play's Vertical Offset says it is not used (the profile's own offset is rendered).
  const shown = mode === 'bundled' ? pimax.bundledControls ?? pimax.controls : pimax.controls;
  const controls = `<dl class="pimax-controls" aria-label="Pimax Play Quad View settings">${shown.map(x => `<dt>${escape(x.label)}</dt><dd>${escape(x.value)}</dd>`).join('')}</dl>`;
  const warnings = [pimax.mismatch, mode === 'bundled' ? pimax.capNote : null].filter(Boolean).map(n => `<p class="pimax-note warn">${escape(n)}</p>`).join('');
  let how = `<p class="fine">Pimax native Quad Views applies these values itself. Nothing is written to Pimax.</p>`;
  if (mode === 'bundled') {
    const c = pimax.converted, e = effectiveFovea(profile), r = pimax.eyeResolution, share = v => num(v*100)+'%';
    const pixels = r ? `<dt>Focus per eye at ${r.width} × ${r.height}</dt><dd>${r.focusWidth} × ${r.focusHeight} px</dd>` + (c.clamped ? `<dt>Requested focus per eye</dt><dd>${r.pimaxFocusWidth} × ${r.pimaxFocusHeight} px</dd>` : '') : '';
    const notes = pimax.notes.filter(n => n !== pimax.mismatch && n !== pimax.capNote).map(n => `<p class="pimax-note">${escape(n)}</p>`).join('');
    how = `<details class="pimax-details"${open ? ' open' : ''}><summary>How bundled Quad Views reproduces this</summary><p class="fine">${escape(pimax.sameLabelNote)}</p>`
      + `<dl class="pimax-values"><dt>Focus share of the view</dt><dd>${share(c.width)} × ${share(c.height)}</dd><dt>Focus pixel density</dt><dd>${num(c.focusScale)}×</dd><dt>Peripheral factor</dt><dd>${num(c.peripheralScale)}</dd><dt>Edge blending</dt><dd>${num(e.blend)}</dd>${pixels}</dl>`
      + (r ? `<p class="fine">${r.width} × ${r.height} is the per-eye resolution the headset runtime recommended in DCS's last session; sizes are rounded to an even pixel count as Pimax's runtime does.</p>` : '')
      + `${notes}<p class="fine">${escape(pimax.explanation)}</p></details>`;
  }
  box.innerHTML = `<div class="pimax-head"><div><b>Pimax Play · ${escape(pimax.mode)} mode</b><small title="${escape(pimax.path)}">Saved ${new Date(pimax.modified).toLocaleString('en-GB')}</small></div>${reread}</div>${controls}<p class="fine" id="pimaxFocusSize">${mode === 'bundled' ? `Focus area: ${focusShare(pimax.converted.width,pimax.converted.height)}, from the numbers Pimax Play shows.` : `Pimax\'s own Quad Views renders a focus ${focusShare(pimax.converted.nativeWidth,pimax.converted.nativeHeight)} with these values.`}</p>${warnings}${how}`;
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
  if (!s) { box.innerHTML = '<p class="fine">Select the DCS settings file on the DCS &amp; headset page first.</p>'; return; }
  const report = s.lastReport ? `<dt>Last test report</dt><dd>${escape(new Date(s.lastReportAt).toLocaleString('en-GB'))}</dd>` : '';
  // The CPU optimizations at the last DCS start (DcsCpuOpt.log, EngineOptimizations.ReadCpuOpt).
  const CPU_STATE = {on: 'On', off: 'Off', waiting: 'Waiting'};
  // A part the running DCS still has on although it is now off here (issue 76): the status is from the last DCS start.
  const CPU_KEY = {'Faster asset decompression': 'engineCpuOptInflate', 'Alternative terrain lookup': 'engineCpuOptTerrain', 'Faster ground vehicle routes': 'engineCpuOptGroundRoutes',
    'Low-power frame pacing (AMD)': 'engineCpuOptLowPowerPacer', 'Reduce sound update frequency': 'engineCpuOptSoundCull'};
  const cpuLater = p => p.state !== 'off' && profile && CPU_KEY[p.name] && profile[CPU_KEY[p.name]] === false ? ' · off from the next DCS start' : '';
  const cpuOpt = (s.cpuOpt || []).map(p => `<dt>${escape(p.name)}</dt><dd class="cpu-opt-${escape(p.state)}">${escape(CPU_STATE[p.state] || p.state)}${p.reason ? ': ' + escape(p.reason) : ''}${cpuLater(p)}</dd>`).join('');
  // Depth boost, Visual realism, Far depth, frame generation or 3D headphone audio alone installs the module too, with none of the
  // optimizations (its Perception-only mode; VrProfile.UsesEngineModule, EngineModuleRequired).
  const moduleUsed = engineFacts(profile) ? engineFacts(profile).moduleUsed : Boolean(profile && (engineRuns(profile) || usesDepthBoost(profile) || usesVisualRealism(profile) || usesFarDepth(profile) || (profile.frameGen !== 'Off' && !profile.desktop) || usesBinauralAudio(profile)
    || usesAnyDlssImprovement(profile) || usesDlssViewPresets(profile) || usesCpuOpt(profile)));
  const pending = profile && moduleUsed !== (s.state !== 'not-installed') ? `<p class="fine">${moduleUsed ? 'Launch DCS installs it with this profile.' : 'Launch DCS removes it with this profile.'}</p>` : '';
  const frameGenOn = Boolean(profile && profile.frameGen !== 'Off' && !profile.desktop);
  // Every feature VrProfile.UsesEngineModule counts: frame generation takes the cockpit outline, depth and motion from it.
  const names = profile ? [usesDepthBoost(profile) ? 'Depth boost' : null, usesVisualRealism(profile) ? 'Visual realism' : null, usesFarDepth(profile) ? 'Far depth' : null,
    frameGenOn ? 'frame generation' : null, usesHudSymbology(profile) ? 'Sharp HUD' : null, usesBinauralAudio(profile) ? '3D headphone audio' : null,
    usesAnyDlssImprovement(profile) ? 'DLSS improvements' : null, usesDlssViewPresets(profile) ? 'the DLSS presets' : null, usesCpuOpt(profile) ? 'the CPU optimizations' : null].filter(Boolean) : [];
  const users = names.length > 1 ? names.slice(0, -1).join(', ') + ' and ' + names[names.length - 1] : names.join('');
  const nothing = engineFacts(profile)?.nothingToRun ? '<p class="fine">No part is on, so Engine Optimizations have nothing to run. Turn a part on to use them.</p>' : '';
  const perceptionOnly = profile && !engineRuns(profile) && users ? `<p class="fine">Used by ${users} only: none of the optimizations run, and there is no test suite.</p>` : '';
  const devNote = engineRuns(profile) && profile.engineDevMode ? '<p class="pimax-note warn">Developer mode is on: DCS loads the module and its settings from the developer paths, not the ones this release installs. Turn it off on the left for normal flying.</p>' : '';
  box.innerHTML = devNote + `<div class="engine-state ${escape(s.state)}"><b>${escape(ENGINE_STATE[s.state] || s.state)}</b><span>${escape(s.summary)}</span></div>${pending}${nothing}${perceptionOnly}`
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
/** The layer reads the gaze itself (VrProfile.UsesLayerOwnGaze): no Quad Views or a fixed focus, Pimax or Sboys route. */
const layerOwnGaze = p => Boolean(!p.desktop && (p.runtime === 'Pimax' || p.runtime === 'SboysSteamVr') && (p.quadViews === 'None' || p.gaze === 'Fixed'));
/** The layer has a gaze (VrProfile.UsesLayerGaze): Pupil shift, Eye-focus blur and G vision's gaze can run. */
const layerGaze = p => eyeTrackedVr(p) || layerOwnGaze(p);
const usesPupilShift = p => Boolean(p.pupilShift && layerGaze(p));
/** Foveated frame generation can run: NVIDIA frame generation and the bundled Quad Views, on every route (VrProfile.UsesFoveatedFrameGen). */
const foveatedFgCan = p => Boolean(!p.desktop && p.frameGen === 'Nvidia' && p.quadViews === 'QuadViewsFoveated' && !String(p.quadViewsLayerDirectory ?? '').trim());
/** The settings for working on DCS Control are hidden unless the profile has developerOptions (VrProfile.DeveloperOptions). */
const devHidden = p => !p.developerOptions;
const usesFoveatedFg = p => Boolean(p.frameGenFoveated && foveatedFgCan(p));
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
/** What the profile still needs for a gaze, with a link to the setting that gives it. */
function renderPupilNeeds() {
  const ipd = $('pupilIpd');
  if (ipd && profile?.eyeDistance && profile.eyeDistance !== 'DcsCustom') { const set = profile.eyeDistance === 'Manual'; ipd.hidden = !(profile.pupilShift || profile.depthBoost); ipd.textContent = set ? `DCS renders with an eye distance of ${profile.eyeDistanceMm} mm (Set here)${profile.depthBoost ? `; Depth boost renders the world with up to ×${Number(depthMaxAt(profile, profile.eyeDistanceMm)).toFixed(2)}` : ''}. DCS's own custom IPD is off while this profile is applied.` : `DCS renders with the headset's own eye distance${profile.depthBoost ? '; Depth boost raises it while you look far' : ''}.${state?.dcsCustomIpd ? ` DCS's custom IPD (${state.dcsCustomIpd} mm) is off while this profile is applied; Back to stock DCS turns it on again.` : ''}`; }
  else if (ipd) { const mm = state?.dcsCustomIpd; ipd.hidden = !mm || !(profile?.pupilShift || profile?.depthBoost); ipd.textContent = mm ? `DCS renders with your custom IPD of ${mm} mm, but DCS Control sets it instead of DCS: otherwise DCS would undo the pupil's sideways move${profile?.depthBoost ? ' and Depth boost' : ''}.${profile?.depthBoost ? ` Depth boost renders the world with ×${Number(depthMaxAt(profile, mm)).toFixed(2)}: ${(mm * depthMaxAt(profile, mm)).toFixed(1)} mm.` : ''} DCS's own option is off while this profile is applied; Back to stock DCS turns it on again.` : ''; }
  if (!profile) return;
  showNeeds('pupilNeeds', gazeNeed(profile,'pupilFix',true), profile.pupilShift);
  showNeeds('depthNeeds', gazeNeed(profile,'depthFix'), profile.depthBoost);
  // Far depth needs only the bundled Quad Views: with Engine Optimizations off the engine module runs for it alone (VrProfile.UsesFarDepth).
  showNeeds('farDepthNeeds', profile.desktop || quad(profile) ? null : ['Needs the bundled Quad Views.', ['farDepthFix','quadViews','Choose provider']], profile.farDepth);
  // How to check each feature in flight, with the key it has now.
  const key = path => { const k = parseKey(profile[path] ?? HOTKEYS[path].fallback); return k && k[0] ? keyLabel(k) : 'no key set'; };
  const lines = [['Pupil shift','pupilShiftToggleKey','look at a switch and move only your eyes left and right; the cockpit stays still. It does not fix lens blur or edge distortion.'],
    ['Depth boost','depthBoostToggleKey','look at a distant aircraft and press the key; the world gains depth, the cockpit does not.'],
    ['Far depth','farDepthToggleKey','look at distant terrain or ships and press the key; they gain depth, the cockpit does not.']];
  const check = $('perceptionCheck'), html = lines.map(([name,path,text]) => `<li><b>${name} (${escape(key(path))}):</b> ${text}</li>`).join('');
  if (check && check.innerHTML !== html) check.innerHTML = html;
}
/** Night vision and glare belong to the Enhanced color mode; Eye-focus blur needs the gaze, as Pupil shift does. */
function renderVisualNeeds() {
  if (!profile) return;
  showNeeds('enhancedNeeds', profile.desktop || enhancedOn(profile) ? null : ['Part of the Enhanced color mode.',['enhancedFix','colorMode','Set Color mode']], false);
  showNeeds('gazeDofNeeds', gazeNeed(profile,'gazeDofFix',true), profile.gazeDof);
}
/** Periphery stability is a pass of the bundled Quad Views (VrProfile.UsesPeripheryStability). */
function renderStabilityNeeds() {
  const box = $('stabilityNeeds'); if (!box || !profile) return;
  const need = profile.peripheryStability && !profile.desktop && !quad(profile);
  box.hidden = !need;
  box.innerHTML = need ? `<p>Periphery stability runs in the bundled Quad Views only. With ${profile.quadViews === 'None' ? 'Quad Views off' : profile.quadViews === 'PimaxNative' ? 'Pimax native Quad Views' : 'an alternative provider'} it does not run.</p><button class="button secondary" id="stabilityFix">Choose the Quad Views provider</button>` : '';
  if (need) $('stabilityFix').addEventListener('click',() => revealSetting(fields.find(f => f.path === 'quadViews')));
}
let pupilTimer, pupilSequence = 0, pupilStatus = null;
/** The layer's log, read again every 5 s while the page is open (it writes once a second in flight). */
async function refreshPupil() {
  clearTimeout(pupilTimer); pupilTimer = null;
  const mine = ++pupilSequence;
  try { const result = await request('pupilStatus'); if (mine === pupilSequence) { pupilStatus = result.status; renderPupil(); } }
  catch (error) { if (mine === pupilSequence) $('pupilStatus').innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
  if (page === 'pupil' && mine === pupilSequence && !document.hidden) pupilTimer = setTimeout(refreshPupil, 5000);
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
/** What 3D audio still needs, at the top of its card: a set that is gone, or the layer for the head. */
function renderAudioNeeds() {
  if (!profile) return;
  const name = String(profile.binauralHrtf || 'default'), missing = name.toLowerCase() !== 'default' && !(state?.hrtfSets || []).some(s => s.name.toLowerCase() === name.toLowerCase());
  showNeeds('audioNeeds', (!profile.binauralAudio ? null : missing ? [`Your HRTF profile "${name}" is missing, so the generic one is used. Import the SOFA file again, or choose Generic.`,['audioHrtfFix','binauralHrtf','Choose HRTF']] : null), false);
}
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
    ['HRTF profile', s.hrtf ? (s.hrtf === 'default' ? 'Generic (KU100)' : s.hrtf === 'personal' ? 'Your own' : s.hrtf) : '—'], ['Head tracking updated between frames', s.headTracking == null ? '—' : s.headTracking ? 'Yes' : 'No'],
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
    + (s?.hrtfFallback ? `<p class="pimax-note">Your HRTF profile${s.hrtfFallback === 'personal' ? '' : ` "${escape(s.hrtfFallback)}"`} could not be used (${escape(s.hrtfFallbackReason || 'refused')}), so the generic one played. Import the SOFA file again.</p>` : '')
    + statusRows(rows, []) + spaceLine + lines
    + `<p class="fine">To compare: ${keyText ? `press <kbd>${escape(keyText)}</kbd> in flight` : 'set a key on the Keys & headset panel page'}, or use the button below. Turn your head while a sound plays behind you.</p>`;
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
let ranSequence = 0, ranText = '';
/** The applied profile against the logs of the last DCS start, with a Copy button for reports. */
async function refreshRan() {
  const mine = ++ranSequence, box = $('ranTable'); if (!box) return;
  try {
    const r = await request('configuredVsRan'); if (mine !== ranSequence) return;
    ranText = r.text || '';
    box.innerHTML = `<table class="boost-table ran-table"><thead><tr><th>Part</th><th>Configured</th><th>Last DCS start</th></tr></thead><tbody>${(r.rows || []).map(row =>
      `<tr><td><b>${escape(row.part)}</b>${row.mismatch ? '<small class="warn">Check</small>' : ''}</td><td>${escape(row.configured)}</td><td>${escape(row.ran)}</td></tr>`).join('')}</tbody></table>`;
  } catch (error) { if (mine === ranSequence) box.innerHTML = `<p class="fine">${escape(error.message)}</p>`; }
}
/** Copies the table as text; the clipboard API first, the selection copy where it is refused. */
async function copyRan() {
  if (!ranText) await refreshRan();
  try { await navigator.clipboard.writeText(ranText); }
  catch {
    const area = document.createElement('textarea'); area.value = ranText; area.setAttribute('readonly',''); area.style.position = 'fixed'; area.style.opacity = '0';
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
  const vram = section('Free VRAM before flight',!apps.length ? 'The list is empty: nothing would be closed.' : unread ? (profile.freeVram ? 'On.' : 'Off.') + ' Shown again once DCS closes.' : (profile.freeVram ? 'Closes ' : 'Off. Now it would close ') + (running.length ? `${plural(running.length,'running program','running programs')}, about ${megabytes(b.freeVramBytes)} of video memory.` : 'nothing: none of the listed programs is running.'), apps.length
    ? `<table class="boost-table vram-table"><thead><tr><th>Program</th><th>Running</th><th>VRAM (approx.)</th></tr></thead><tbody>${apps.map(a => `<tr><td><b>${escape(a.name)}</b>${a.skipped ? '<small>Protected processes skipped</small>' : a.needsAdministrator ? '<small>Needs admin rights to close</small>' : ''}</td><td>${a.processes ? a.processes+(a.processes === 1 ? ' process' : ' processes') : 'No'}</td><td>${a.processes ? megabytes(a.dedicatedBytes) : '—'}</td></tr>`).join('')}</tbody><tfoot><tr><td><b>Total to free</b></td><td></td><td id="vramTotal"><b>${megabytes(b.freeVramBytes)}</b></td></tr></tfoot></table>`
      + '<p class="fine">Approximate: memory shared between programs can be counted twice.</p>'
    : '<p class="fine">The list is empty: nothing would be closed.</p>','vramPlanTitle');
  const m = b.monitor, mode = x => `${x.width}×${x.height} at ${x.refresh} Hz`, vrOnly = 'Not with Optimizations only.';
  const monitor = section('Monitor while flying',profile.desktop ? vrOnly : !profile.lowerMonitor ? 'Off. The monitor keeps its mode.' : m ? `${escape(mode(m.current))} → ${escape(mode(m.flight))} while DCS runs.` : 'No display could be read.', m
    ? `<dl class="boost-cores" id="monitorPlan"><dt>Display</dt><dd>${escape(m.name)}</dd><dt>Mode</dt><dd>${escape(mode(m.current))} → ${escape(mode(m.flight))}</dd></dl><p class="fine">${escape(m.note)}</p>` : '');
  const small = section('Smaller VR mirror window',profile.desktop ? vrOnly : profile.smallDcsWindow ? 'The DCS window on the monitor becomes 1280×720, windowed.' : 'Off. The DCS window keeps your size.',
    `<p class="fine">Set in DCS's settings: ${escape(b.smallWindow || '')}. Back to stock DCS puts your values back.</p>`);
  const services = b.tobiiServices || [];
  const tobii = section('Desktop Tobii eye tracker',profile.desktop ? vrOnly : !services.length ? 'No desktop Tobii eye tracker on this PC: nothing to pause.' : profile.pauseTobiiDesktop ? `${plural(services.length,'Tobii service','Tobii services')} paused while DCS runs.` : 'Off. A desktop Tobii tracker keeps running.', services.length
    ? `<p class="fine">Paused while DCS runs, started again when it exits: ${services.map(s => '<b>'+escape(s)+'</b>').join(', ')}. The eye tracking services of the headset are not touched.</p>` : '');
  // CPU Boost: priority and cores for DCS, and how many headset services and apps move away, then the full plan.
  const rows = [['DCS main and render threads',b.renderCores],['VR runtime and headset services',b.vrRuntimeCores],['Background apps',b.backgroundCores]];
  const processes = b.processes.length ? `<table class="boost-table"><thead><tr><th>Process</th><th>Change</th><th>Running</th><th>Admin</th></tr></thead><tbody>${b.processes.map(p => `<tr><td><b>${escape(p.name)}</b><small>${escape(p.category)}</small></td><td>${escape(p.action)}</td><td>${p.running ? 'Yes' : 'No'}</td><td>${p.needsAdministrator ? (profile.boostElevated ? 'Yes · asked at launch' : 'Needed · left as is') : '—'}</td></tr>`).join('')}</tbody></table>` : '<p class="fine">No processes would change.</p>';
  const count = category => b.processes.filter(p => p.category === category).length, vr = count('VR runtime'), background = count('Background');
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
/** The reason a greyed-out field gives (field()'s why) as [text, path to open], or null. */
function reasonOf(f) {
  if (!f.element.classList.contains('inactive') || !f.why) return null;
  const r = typeof f.why === 'function' ? f.why(profile) : f.why; return !r ? null : Array.isArray(r) ? r : [r];
}
function setReason(element, r) {
  const key = r ? r.join('|') : ''; if (element.dataset.reason === key) return; element.dataset.reason = key; element.hidden = !r;
  element.innerHTML = r ? escape(r[0]) + (r[1] ? ` <button type="button" class="link-button" data-reveal="${escape(r[1])}">Open</button>` : '') : '';
}
/** Says why settings are greyed out: once under the card heading when every setting of the card waits for the same thing,
 *  else under each greyed-out setting, once for a run of settings that wait for the same thing. */
function showReasons() {
  const cards = new Map();
  fields.forEach(f => { const c = f.element.closest('.card'); if (c) cards.set(c,[...(cards.get(c) || []),f]); });
  cards.forEach((list, c) => {
    const shown = list.filter(f => !f.element.hidden), reasons = shown.map(reasonOf);
    const whole = shown.length && reasons.every(r => r && r[0] === reasons[0][0]) ? reasons[0] : null;
    let head = c.querySelector(':scope > .card-heading .card-why');
    if (whole && !head && c.querySelector(':scope > .card-heading > div')) { head = document.createElement('p'); head.className = 'why card-why'; c.querySelector(':scope > .card-heading > div').append(head); }
    if (head) setReason(head, whole);
    let previous = null, parent = null;
    list.forEach(f => {
      const r = f.element.hidden || whole ? null : reasonOf(f), repeat = r && previous && previous[0] === r[0] && parent === f.element.parentElement;
      setReason(f.whyElement, repeat ? null : r); if (!f.element.hidden) { previous = r; parent = f.element.parentElement; }
    });
  });
}
function updateControls() {
  if (!profile) return;
  document.querySelectorAll('input[type=range]').forEach(paintRange);
  fields.forEach(f => { const inactive = Boolean(f.condition && !f.condition(profile)); f.element.classList.toggle('inactive',inactive); f.input.disabled = busy || inactive; if (f.range) f.range.disabled = busy || inactive; f.element.hidden = Boolean(f.hide && f.hide(profile)); });
  // A fold that follows a choice (the color mode's fine-tuning) is gone while all its settings are.
  document.querySelectorAll('details[data-hide]').forEach(d => { d.hidden = [...d.querySelectorAll('.setting')].every(e => e.hidden); });
  // Settings for working on DCS Control (VrProfile.DeveloperOptions, set by hand in the profile): hidden without it, and
  // the profile then loads them at their safe values. The prefetch fix's Observe choice is one of them.
  document.querySelectorAll('[data-dev]').forEach(e => { if (!profile.developerOptions) e.hidden = true; else if (!e.matches('details[data-hide]')) e.hidden = false; });
  { const observe = $('seg-boostPrefetch')?.querySelector('[data-value="Observe"]'); if (observe) observe.hidden = !profile.developerOptions; }
  // Optical flow quality Slow: the same as Medium on real frames, for more GPU (options review 2026-12-02). Shown with Developer
  // options, or while chosen so the choice stays visible; a profile keeps it either way.
  { const slow = $('seg-flowPreset')?.querySelector('[data-value="Slow"]'); if (slow) slow.hidden = !profile.developerOptions && profile.flowPreset !== 'Slow'; }
  if ($('colorTuneTip')) $('colorTuneTip').hidden = !profile || profile.desktop || profile.colorMode !== 'Off';
  // 3D audio: the HRTF choices, the chosen set's report, what it still needs; Small, Medium and Large follow the switch.
  renderHrtfOptions(); renderHrtfReport(); renderAudioNeeds();
  document.querySelectorAll('#headPresets [data-head]').forEach(b => { b.disabled = busy || !profile.binauralAudio; b.setAttribute('aria-pressed', String(Number(b.dataset.head) === Number(profile.headCircumferenceCm))); });
  // With Optimizations only there is no headset panel; the Keys & headset panel page keeps the keys that work on a monitor.
  $('panelControls').hidden = Boolean(profile.desktop);
  // Pimax native exists only on the Pimax route and cannot host the focus adapter DLSS needs.
  const native = $('input-quadViews').querySelector('[value=PimaxNative]'); native.disabled = !nativeAllowed(profile);
  native.textContent = 'Pimax native Quad Views' + (profile.runtime !== 'Pimax' ? ' · Pimax route only' : native.disabled ? ' · not with DLSS 5' : '');
  // Segmented choices follow their select's value, its disabled state and option texts (Pimax native's just above).
  fields.forEach(syncSegment);
  // Foveated Super Resolution is a stereo option: its card is gone while Quad Views is on.
  $('foveatedDlssControls').hidden = $('stereoFocusControls').hidden = profile.quadViews !== 'None' || Boolean(profile.desktop);
  // While the rate is read from the headset, say which one was read, or that it is not known and what happens then.
  { const f = fields.find(x => x.path === 'headsetRefreshHz'), hz = state?.headsetRefresh?.hz;
    // Virtual Desktop: the slider (and the typed value's check, which reads f.values) runs over the Quest 3 rates only.
    [f.values[0], f.values[1]] = vdRoute(profile) ? [QUEST3_REFRESH[0], QUEST3_REFRESH.at(-1)] : [50, 240];
    for (const el of [f.range, f.input]) { el.min = f.values[0]; el.max = f.values[1]; }
    f.range.value = profile.headsetRefreshHz; paintRange(f.range);
    $('help-headsetRefreshHz').textContent = vdRoute(profile) ? 'The rate set in Virtual Desktop: 72, 80, 90 or 120 Hz.'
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
    // A horizontal offset (fixed focus only): the left eye is drawn, its focus area moves right when it moves inward.
    const side = e.side ? num(Math.abs(e.side)*50)+'% '+(e.side < 0 ? 'toward the nose' : 'outward')+' (left eye shown)' : '';
    const fixed = [shift ? shift+' the center' : '', side].filter(Boolean).join(', ');
    $('coverageGaze').textContent = quad(profile) || owns ? (profile.gaze === 'EyeTracked' ? (shift ? 'Follows your eyes, '+shift : 'Follows your eyes') : fixed ? 'Fixed '+fixed : 'Fixed in the center') : '';
    $('coveragePeriphery').hidden = $('focusBox').hidden; }
  // Pimax Play's units for Quad Views; fractions of the view for stereo Cheeky without Quad Views.
  const pimaxFound = state?.pimax?.found;
  $('coverageDetail').textContent = quad(profile) ? (e.pimax ? `Pimax ${state.pimax.preset ? '' : 'Play '}${state.pimax.short} · focus ${focusShare(e.w,e.h)}` : `Horizontal FOV ${whole(PIMAX.quickFromShare(profile.foveaWidth))}% · Vertical FOV ${whole(PIMAX.quickFromShare(profile.foveaHeight))}% · Center ${whole(PIMAX.centerFromDensity(profile.quadFocusScale))}% · Peripheral ${whole(PIMAX.peripheralPercent(profile.peripheralScale))}%${e.offset ? ' · Vertical offset '+whole(PIMAX.offsetFromStored(e.offset)) : ''}${e.side ? ' · Horizontal offset '+whole(PIMAX.offsetFromStored(e.side)) : ''} (Pimax Quick units)`)
    : owns ? `${Math.round(e.w*100)}% width · ${Math.round(e.h*100)}% height · ${Math.round(e.periphery*100)}% peripheral scale` : profile.quadViews === 'PimaxNative' && pimaxFound ? `Pimax native · ${state.pimax.preset ? 'Pimax' : 'Pimax Play'} ${state.pimax.short}` + (state.pimax.converted?.nativeWidth > 0 && !pimaxUnreadable(state.pimax) ? ` · focus ${focusShare(state.pimax.converted.nativeWidth,state.pimax.converted.nativeHeight)}` : '') : 'Coverage is controlled by the selected provider.';
  // Pixels DCS renders for the four views, against normal stereo at the same resolution (before DLSS; overlap counts twice).
  const pixels = quad(profile) ? e.periphery**2 + e.w*e.h*e.focus**2 : null;
  $('coverageNote').textContent = pixels !== null ? `DCS renders about ${Math.round(pixels*100)}% of the pixels of normal stereo rendering (before DLSS upscaling).` : owns ? '' : 'Pimax native and alternative providers set their coverage in their own tools.';
  renderPimax(); renderFeatures(); renderSavedRuntime();
  renderHeadsetRows();
  // What DLSS 5 still needs, on its own page; everything else to fix is listed once, in Checks.
  const notes = featureNotes(profile);
  $('dlssMissing').innerHTML = notes.dlss.filter(n => n[0] === 'needs').map(() => `<div class="needs"><span>DLSS 5 needs your nvngx_dlssnr.dll runtime file.</span></div>`).join('');
  // Inside a job that forbids breakaway the DCS launcher cannot start the game (LaunchSafety.CurrentJob).
  const launcher = fields.find(f => f.path === 'keepDcsLauncher'), blocked = Boolean(state?.launcherBlocked);
  $('help-keepDcsLauncher').textContent = launcher.description + (blocked ? ' Not available now: this copy of DCS Control was started by another program inside a Windows job, where the launcher cannot start the game (error 5). Open DCS Control from the Start menu or Explorer to use it.'
    : state?.launcherUnknown ? ' Unknown here: this copy runs inside a Windows job whose limits could not be read. If DCS does not open after the launcher, open DCS Control from the Start menu or Explorer.' : '');
  launcher.element.classList.toggle('clamped', blocked);
  if (blocked && !profile.keepDcsLauncher) { launcher.input.disabled = true; launcher.element.classList.add('inactive'); }
  showReasons();
  fields.filter(f => f.type === 'hotkey').forEach(f => { if (!f.input.classList.contains('capturing')) showHotkey(f); });
  renderDashboard();
  const live = state?.activeRoute?.route;
  document.querySelectorAll('#routeSwitch [data-route]').forEach(button => {
    const selected = profile.desktop ? button.dataset.route === 'Desktop' : button.dataset.route === profile.runtime;
    button.classList.toggle('selected', selected); button.setAttribute('aria-checked', String(selected));
    button.classList.toggle('live', live === button.dataset.route); button.disabled = busy;
  });
  $('routeLive').textContent = profile.desktop ? 'Another headset or a monitor: DCS runs as you set it up, with Engine Optimizations, CPU Boost and Free VRAM.' : state?.activeRoute?.summary || '';
  $('routeSwitch').title = $('routeLive').textContent;
  $('routeLive').classList.toggle('mismatch', !profile.desktop && Boolean(live) && live !== profile.runtime);
  // The VR feature pages are hidden without a headset; an open one goes back to Home.
  VR_PAGES.forEach(id => $('nav-'+id).hidden = Boolean(profile.desktop)); $('headsetPanelAlways').hidden = Boolean(profile.desktop) || profile.frameGen === 'Off';
  // On a monitor the DLSS page keeps DLSS improvements only (DCS's own DLSS); its VR cards are hidden.
  DLSS_VR_CARDS.forEach(id => { if (profile.desktop) $(id).hidden = true; else if (id === 'dlssMissing' || id === 'dlssControls' || id === 'dlssProcessing' || id === 'neuralAdvanced') $(id).hidden = false; });
  renderAlsoOn(); renderNavState(); $('dlssFocusCard').hidden = Boolean(profile.desktop) || !profile.neuralRendering;
  if (profile.desktop && VR_PAGES.includes(page)) navigate('overview');
  // The Sboys driver is only needed on the Sboys route.
  $('sboysCard').hidden = profile.runtime !== 'SboysSteamVr' || Boolean(profile.desktop);
  $('headsetControls').hidden = Boolean(profile.desktop);
  renderHeadsetSoftware(); renderAddOns(); renderSuiteNote();
  renderCadence();
  // A fold whose settings are all greyed out shows its value greyed out too.
  foldValues.forEach(({box,value}) => { box.querySelector(':scope > summary > .fold-value').textContent = value(profile);
    const shownSettings = [...box.querySelectorAll('.setting')].filter(e => !e.hidden); box.classList.toggle('idle', shownSettings.length > 0 && shownSettings.every(e => e.classList.contains('inactive'))); });
  // A folded program list can be opened and read while its setting is greyed out, but not while a command runs.
  fields.forEach(f => { if (f.listSummary) f.listSummary.disabled = busy; });
  document.querySelectorAll('#addOnList input').forEach(i => { i.disabled = busy; });
  updateWorkflow();
}
/** DCS & headset: the headset software of this profile (with Pimax Play's version) and what runs on this PC now. */
function renderHeadsetSoftware() {
  const version = state?.inventory?.pimaxVersion, summary = state?.activeRoute?.summary;
  const software = routeOf(profile).software + (profile.runtime === 'Pimax' && version ? ' '+version : '');
  $('headsetActive').innerHTML = `<b>${escape(software)}</b>${summary ? `<span>${escape(summary)}</span>` : ''}`;
  const other = state?.inventory?.otherOpenXrRuntime, otherLine = $('otherRuntime');
  // The Quest 3 VD route runs on VDXR by design: the line is for headsets without a route of their own.
  otherLine.hidden = !other || vdRoute(profile);
  otherLine.textContent = !otherLine.hidden ? `Your OpenXR runtime is ${other}. Engine Optimizations and CPU Boost work with it; the VR features are made for Pimax Play and SteamVR.` : '';
}
/** VectorXR is registered and on in Windows (a line of OtherLayers.AddOns): Keep VectorXR head rotation shows only then,
 *  or while it is on, so it can be turned off. */
const vectorXrFound = () => (state?.addOns ?? []).some(a => a.name.toUpperCase() === 'XR_APILAYER_DIENERTECH_VECTORXR');
/** VR add-ons: the other programs' OpenXR layers (OtherLayers.AddOns) and the Off for DCS switches; the rail shows how
 *  many there are, marked when one needs a look. */
function renderAddOns() {
  const list = $('addOnList'); if (!list) return;
  const items = state?.addOns ?? [], off = new Set((profile.layersOffForDcs ?? []).map(n => n.toLowerCase()));
  const html = !items.length ? '<p class="fine">None found. Kneeboards, head rotation and similar programs show up here.</p>'
    : items.map(a => `<div class="addon-row ${escape(a.state)}"><div class="addon-text"><b>${escape(a.title)}</b><span class="fine">${escape(a.note)}</span></div>`
      + (a.canTurnOff ? `<label class="addon-off"><input type="checkbox" class="switch" role="switch" data-off="${escape(a.name)}"${off.has(a.name.toLowerCase()) ? ' checked' : ''}${busy ? ' disabled' : ''} aria-label="${escape(a.title)}: off for DCS"><span>Off for DCS</span></label>` : '') + '</div>').join('');
  if (list.dataset.html !== html) { list.dataset.html = html; list.innerHTML = html; }
  const tag = $('navState-addons'), warn = items.some(a => a.state === 'warn' && !off.has(a.name.toLowerCase()));
  tag.hidden = !items.length; tag.textContent = String(items.length); tag.classList.toggle('warn',warn);
  $('nav-addons').setAttribute('aria-label','VR add-ons'+(items.length ? `, ${items.length} found`+(warn ? ', one needs a look' : '') : ''));
}
/** The rail says at a glance what is on: ON or OFF next to each feature page (Perception and Visual realism are on when
 *  any of their features is). */
function renderNavState() {
  const on = featureState(profile), any = section => FEATURE_GUIDE.some(g => g.section === section && g.on(profile));
  const states = {engine:on.engine, boost:on.boost, foveation:on.quad, dlss:on.dlss, framegen:on.framegen, pupil:any('perception'), visual:any('visual'), audio:any('audio')};
  Object.entries(states).forEach(([id,active]) => { const tag = $('navState-'+id); tag.hidden = false; tag.textContent = active ? 'ON' : 'OFF'; tag.classList.toggle('on',Boolean(active)); $('nav-'+id).setAttribute('aria-label', pages.find(p => p[0] === id)[1]+(active ? ', on' : ', off')); });
}
/** Under the checklist: the Perception, Visual realism and headset panel features that apply at launch, each opening its page. */
function renderAlsoOn() {
  // 3D audio has its own Sound tile, on a monitor too.
  const on = FEATURE_GUIDE.filter(g => (['perception','visual'].includes(g.section) || g.page === 'osd') && g.on(profile));
  const name = g => g.name === 'Color modes' ? 'Color '+profile.colorMode : g.name;
  $('alsoOn').innerHTML = on.length ? 'Also on: '+on.map(g => `<button type="button" class="link-button" data-open-page="${g.page}" title="Open ${escape(g.name)} settings">${escape(name(g))}</button>`).join(', ') : '';
  // In VR the In the headset rows say the same: the line would only repeat them.
  $('alsoOn').hidden = !on.length || !profile.desktop;
}
/** Home's In the headset rows: Perception, Visual realism, Audio and the headset panel (on a monitor Audio only, under
 *  Sound). The name opens the page; Audio and the headset panel have their own switch, Perception and Visual realism
 *  are several features each, so the row says which are on. */
function renderHeadsetRows() {
  const desktop = Boolean(profile.desktop), named = test => FEATURE_GUIDE.filter(g => test(g) && g.on(profile)).map(g => g.name === 'Color modes' ? 'Color ' + profile.colorMode : g.name);
  const key = hotkeyText(profile.diagnosticOverlayKey, HOTKEYS.diagnosticOverlayKey.fallback), fg = profile.frameGen !== 'Off', panel = fields.find(f => f.path === 'headsetPanel');
  const perception = named(g => g.section === 'perception'), visual = named(g => g.section === 'visual'), audio = Boolean(profile.binauralAudio);
  const rows = [
    !desktop && {page:'pupil', name:'Perception', on:perception.length > 0, detail:perception.length ? perception.join(' · ') : 'Depth boost, Far depth, Pupil shift'},
    !desktop && {page:'visual', name:'Visual realism', on:visual.length > 0, detail:visual.length ? visual.join(' · ') : 'Color, night vision, G vision'},
    {page:'audio', name:'Audio', on:audio, detail:audio ? '3D headphone audio' : '3D sound in your headphones', field:'binauralAudio'},
    !desktop && {page:'osd', name:'Headset panel', on:headsetPanelWanted(profile), detail:fg ? `Always on with frame generation · ${key} shows it` : profile.headsetPanel ? `${key} shows or hides it` : 'Status panel in the headset', field:'headsetPanel', locked:fg}
  ].filter(Boolean);
  $('homeHeadsetTitle').textContent = desktop ? 'Sound' : 'In the headset';
  $('pipeline').innerHTML = rows.map(r => {
    const control = r.field ? `<input type="checkbox" class="switch" role="switch" data-home-field="${r.field}" aria-labelledby="homeRow-${r.page}"${r.on ? ' checked' : ''}${r.locked || busy || (r.field === 'headsetPanel' && !panel) ? ' disabled' : ''}${r.locked ? ' title="Always on with frame generation"' : ''}>`
      : `<span class="home-state${r.on ? ' on' : ''}">${r.on ? 'On' : 'Off'}</span>`;
    return `<div class="home-row ${r.on ? 'on' : 'off'}" data-row="${r.page}">${pageIcon(r.page)}<button type="button" class="home-name" data-open-page="${r.page}" title="Open ${escape(r.name)} settings"><b id="homeRow-${r.page}">${escape(r.name)}</b><small>${escape(r.detail)}</small></button>${control}</div>`;
  }).join('');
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
    ['DCS NEEDS TO RENDER',target ? n(target)+' FPS' : 'Unknown',native ? 'The full refresh rate; no generated frames until you switch.' : adaptive ? 'The full refresh rate; generated frames only while DCS falls behind.' : fg ? (profile.frameGenFactor === 0 ? 'Half the refresh rate; a third while DCS falls behind.' : multiplier === 3 ? 'A third of the refresh rate.' : 'Half the refresh rate.') : 'The full refresh rate; frame generation is off.'],
    ['DCS FRAME LIMIT',cap === null ? 'Not set' : n(cap)+' FPS',limit === 'Preserve' ? (cap === null ? 'DCS has no limit set; left as it is.' : 'DCS\'s own limit, left as it is.') : limit === 'MatchRefresh' && !hz ? (cap === null ? 'You have none set; the' : 'Your own limit: the') + ' headset\'s refresh rate is not known now.' : profile.fpsLimit === 'Preserve' ? (native ? 'Set to the refresh rate for Native.' : 'Set to the refresh rate for Only when needed.') : 'Set in DCS at launch.'],
    !hz ? ['HEADSET','Unknown','The refresh rate is read while the headset is on. To enter it yourself, turn off Use the headset\'s refresh rate.']
      : ['HEADSET',n(hz)+' Hz' + (profile.refreshFromHeadset && state?.headsetRefresh ? ' · '+escape(state.headsetRefresh.source) : ''),fg ? `Up to ${n(cap === null ? hz : Math.min(hz,cap*multiplier))} FPS with generated frames.` : 'Set this refresh rate in ' + routeOf(profile).software + '.']
  ];
  $('cadenceMetrics').innerHTML = metrics.map(b => `<div class="budget"><span>${b[0]}</span><strong>${b[1]}</strong><p>${b[2]}</p></div>`).join('');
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
const SAVED_WHEN_SET = {developerOptions:false,frameGenSkyOcclusion:false,frameGenCover:false,frameGenHudGuard:false,frameGenEdgeChoice:false,frameGenMaskBand:false};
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
  const error = $('statusDot').classList.contains('error');
  // A stuck DCS comes before the rest: nothing can be launched or put back until it is gone, on whichever page this is.
  const stuck = busy ? null : stuckDcs();
  $('statusTitle').textContent = busy ? 'Working' : stuck ? STUCK_WORDS[stuck][0] : hasInvalid ? STATE_WORDS.invalid : error ? 'Needs attention' : STATE_WORDS[mode];
  $('statusDot').classList.toggle('stuck', Boolean(stuck)); $('statusDot').parentElement.classList.toggle('stuck', Boolean(stuck));
  $('statusEndDcs').hidden = !stuck; $('statusEndDcs').textContent = endDcsLabel();
  // An error stays readable next to End DCS (ending it may be what failed).
  if (stuck && !error) { $('status').textContent = STUCK_WORDS[stuck][1]; statusByMode = true; }
  else if (hasInvalid) { $('status').textContent = 'Correct the marked values before launching or saving.'; statusByMode = true; }
  else if (!busy && !error && mode === 'running') { statusByMode = true; $('status').textContent = liveMode() ? liveStatus || 'Settings tagged Live apply now. The rest wait for the next launch.'
    : (state?.launchReady && !liveOn ? 'Live is off. ' : '')+'Close DCS to apply changes or go back to stock DCS.'; }
  // The running or invalid line written above goes once DCS closes or the values are fixed: the backend's last status again.
  else if (!busy && !error && statusByMode) { statusByMode = false; $('status').textContent = (state?.status || '') + (state?.foveaChanged ? ' ' + state.foveaChanged : ''); }
  renderLive();
  $('statusDot').classList.toggle('ready', !busy && !error && mode === 'ready');
  $('launch').title = mode === 'running' ? 'DCS is already running'
    : mode === 'ready' ? 'Launch DCS with '+profile.name+(state.foveaChanged ? ' (Pimax Play\'s new focus values are written first)' : '')
    : applied ? 'Apply '+(profile?.name || 'this profile')+' over '+applied+', then launch DCS' : 'Back up the original files, apply '+(profile?.name || 'this profile')+', then launch DCS';
}
// ---- Live mode: while DCS runs, settings its components re-read in flight are written at once -------------------------
// The backend sends the live settings of the applied profile (state.liveFields, from LiveSettings in C#); the page only
// tags those fields and sends the draft a moment after the last edit. Everything else waits for the next launch.
let liveOn = true, liveTimer = null, liveBase = null, liveBusy = null, liveAgain = false, liveStatus = '';
const liveMode = () => Boolean(state?.dcsRunning && state.launchReady && liveOn);
const liveSet = () => new Set(state?.liveFields || []);
const LIVE_HITCH = new Set(['neuralIntensity','neuralLocalTone','neuralLocalStructure','neuralSkinStructure','neuralStyle','neuralAutomaticMask','neuralUiCorrection','nvidiaFlowScale','bidirectionalFlow']);
function renderLive() {
  const on = liveMode(), set = liveSet();
  document.body.classList.toggle('live-mode', on);
  fields.forEach(f => f.element.classList.toggle('live-field', set.has(f.prop)));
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
      const r = await request('liveApply', draft());
      liveBase = sent;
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
    } catch (error) {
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
function showLaunchNotice() { renderFeatures(); renderDashboard(); if (page === 'support') refreshDlssFocus(); }
// DCS can start or close outside the app: Launch and Restore lock while it runs.
async function pollDcs() {
  if (!state || busy || document.hidden) return;
  try { const {dcsRunning, dcsStuck, dcsStuckIds, vramLine, launchNotice} = await request('dcsStatus');
    if (state && JSON.stringify(launchNotice ?? null) !== JSON.stringify(state.launchNotice ?? null)) { state.launchNotice = launchNotice ?? null; showLaunchNotice(); }
    // The video memory census lands after the scan that started it: its line appears with the next poll.
    if (state && vramLine !== undefined && (vramLine || null) !== (state.vramLine || null)) { state.vramLine = vramLine || null; renderDashboard(); }
    // A DCS with no window, or one that stopped answering, is offered to be ended (GitHub #21): on Home and in
    // the top bar. The app counts how long on its own (DcsStuckWatch), so this only reads the answer.
    if (state && (dcsStuck || null) !== (state.dcsStuck || null)) { state.dcsStuck = dcsStuck || null; endDcsArmed = false; renderDashboard(); updateWorkflow(); }
    // The DCS processes the warning is about: End DCS sends them back and ends only those (review 07).
    if (state) state.dcsStuckIds = dcsStuck ? dcsStuckIds || [] : null;
    if (state && dcsRunning !== Boolean(state.dcsRunning)) {
    state.dcsRunning = dcsRunning; liveOn = true; liveBase = null; liveStatus = '';
    // DCS starting or closing makes an older error stale, and the scan's DCS row and "DCS is closed" check too.
    $('statusDot').classList.remove('error'); statusByMode = true;
    if (state.inventory) state.inventory.dcsRunning = dcsRunning;
    if (state.readiness?.checks) state.readiness.checks = state.readiness.checks.filter(c => c.id !== 'closed');
    sendChangedSoon(true); renderOriginals(); updateWorkflow(); renderDashboard(); renderInventory(); renderChecks(); loadFlight(dcsRunning ? 0 : 3000); loadNotices(); } } catch { }
}
setInterval(pollDcs, 4000);
// Back from the taskbar: what happened to DCS meanwhile is shown at once, not at the next turn of the timer. The Engine,
// Pupil and Audio pages stop re-reading their status while the window is hidden, and read it again when it comes back.
document.addEventListener('visibilitychange', () => {
  if (document.hidden) { clearTimeout(engineTimer); clearTimeout(pupilTimer); clearTimeout(audioTimer); engineTimer = pupilTimer = audioTimer = null; return; }
  pollDcs();
  if (!profile) return;
  if (page === 'engine') refreshEngine(); else if (page === 'pupil') refreshPupil(); else if (page === 'audio') refreshAudio();
});
// ---- Checks: one list, grouped Must fix / Check yourself / OK, each line with its way to the fix ---------------------
// Titles and links for check ids (ProfileValidation codes, Readiness ids). [title, {reveal|page|guide, label, browse}]
const CHECK_INFO = {
  'neural-runtime':['DLSS 5 runtime file',{reveal:'neuralRuntimePath',label:'Select file',browse:true}], 'neural-runtime-identity':['DLSS 5 runtime file',{reveal:'neuralRuntimePath',label:'Select file',browse:true}],
  'originals-damaged':['Original files',{page:'recovery',label:'Stock DCS'}], 'leftovers':['Original files',{page:'recovery',label:'Stock DCS'}],
  'vd-not-found':['Virtual Desktop',{page:'setup',label:'Open'}], 'vd-gaze':['Focus movement',{reveal:'gaze',label:'Open'}], 'vd-refresh':['Headset refresh rate',{reveal:'headsetRefreshHz',label:'Open'}],
  'depth-agl':['Depth boost',{reveal:'depthBoostMinAglM',label:'Open'}], 'framegen-pass-through':['Stop generating',{reveal:'frameGenPassThrough',label:'Open'}],
  'framegen-helmet-symbols':['Helmet symbols',{reveal:'frameGenHelmetSymbols',label:'Open'}],
  'dcs-not-found':['DCS executable',{reveal:'dcs',label:'Select',browse:true}], 'options-not-found':['DCS settings file',{reveal:'options',label:'Select',browse:true}], 'options-location':['DCS settings file',{reveal:'options',label:'Select',browse:true}],
  'vectorxr':['VectorXR',{reveal:'keepVectorXrHeadRotation',label:'Open'}],
  // The other add-ons' lines open their card (Keep VectorXR head rotation sits in it; hidden, the card itself is shown).
  'layers-off-for-dcs':['Turned off for DCS',{page:'addons',label:'Open'}], 'layer-openxr-toolkit':['OpenXR Toolkit',{page:'addons',label:'Open'}],
  'implicit-layers':['Other VR add-ons',{page:'addons',label:'Open'}], 'layer-motion-compensation':['Motion compensation',{page:'addons',label:'Open'}], 'vectorxr-quad':['VectorXR Quadviews',{reveal:'quadViews',label:'Open'}], 'vectorxr-modules':['VectorXR modules',null], 'vectorxr-pimax-quad':['VectorXR head rotation',{reveal:'quadViews',label:'Open'}], 'vectorxr-necksafer':['Head rotation',null],
  'game':['DCS and Saved Games',{reveal:'dcs',label:'Open'}], 'dcs-launcher':['DCS launcher',{reveal:'keepDcsLauncher',label:'Open'}],
  'dcs-running':['DCS is running',null], 'closed':['DCS is closed',null],
  'neural-hotkey':['DLSS 5 toggle key',{reveal:'neuralToggleKey',label:'Change'}], 'neural-hotkey-dcs':['DLSS 5 toggle key',{reveal:'neuralToggleKey',label:'Change'}],
  'diagnostic-hotkey':['Headset panel key',{reveal:'diagnosticOverlayKey',label:'Change'}], 'diagnostic-hotkey-dcs':['Headset panel key',{reveal:'diagnosticOverlayKey',label:'Change'}],
  'engine-hotkey':['Engine Optimizations switch',{reveal:'engineToggleKey',label:'Change'}], 'engine-hotkey-dcs':['Engine Optimizations switch',{reveal:'engineToggleKey',label:'Change'}],
  'engine-timer':['Streaming timer refresh',{reveal:'engineTimerRefreshUs',label:'Open'}], 'engine-compile-threads':['Compile threads',{reveal:'engineShaderCompileWorkers',label:'Open'}], 'engine-dev':['Developer mode',{reveal:'engineDevMode',label:'Open'}], 'engine-dev-missing':['Developer mode',{reveal:'engineDevMode',label:'Open'}],
  'nvidia-mfaa':['NVIDIA MFAA',null], 'eye-distance':['Eye distance',{reveal:'eyeDistanceMm',label:'Open'}],
  'smooth-cursor-images':['Smooth mouse cursor',{reveal:'smoothCursor',label:'Open'}], 'fps-cap':['DCS frame limit',{reveal:'fpsLimit',label:'Open'}], 'dcs-vsync':['Desktop VSync',{reveal:'disableDcsVSync',label:'Open'}],
  'hotkey-conflict':['In-flight keys',{reveal:'diagnosticOverlayKey',label:'Change'}],
  // 3D headphone audio (ProfileValidation and Readiness: the module's ranges, its key, DCS's sound output, the log).
  'audio-hrtf':['3D audio ears (HRTF)',{reveal:'binauralHrtf',label:'Choose'}], 'audio-hrtf-missing':['3D audio ears (HRTF)',{reveal:'binauralHrtf',label:'Choose'}],
  'audio-head-size':['Head size',{reveal:'headCircumferenceCm',label:'Open'}], 'audio-max-sounds':['Most 3D sounds',{reveal:'binauralMaxObjects',label:'Open'}],
  'audio-level':['3D sound level',{reveal:'binauralLevelTrimDb',label:'Open'}], 'audio-cpu':['3D audio CPU budget',{reveal:'binauralCpuBudgetPercent',label:'Open'}],
  'audio-contexts':['3D audio contexts',null], 'audio-hotkey':['3D audio key',{reveal:'audioToggleKey',label:'Change'}], 'audio-hotkey-dcs':['3D audio key',{reveal:'audioToggleKey',label:'Change'}],
  'audio-layout':['DCS speaker layout',{page:'audio',label:'Open'}], 'audio-spatial':['Windows spatial sound in DCS',{page:'audio',label:'Open'}],
  'audio-head-pose':['Follow the head between frames',{reveal:'binauralLateHeadTracking',label:'Open'}], 'audio-status':['3D headphone audio',{page:'audio',label:'Open'}],
  'audio-hrtf-refused':['3D audio ears (HRTF)',{reveal:'binauralHrtf',label:'Choose'}],
  'audio-backoff':['3D audio CPU budget',{reveal:'binauralCpuBudgetPercent',label:'Open'}],
  'audio-cockpit-space':['Cockpit space',{reveal:'cockpitSpace',label:'Open'}], 'audio-cockpit-type':['Cockpit type',{reveal:'cockpitSpaceFamily',label:'Choose'}],
  'audio-space-early':['Cockpit space',{reveal:'cockpitSpace',label:'Open'}],
  'pimax-fovea':['Focus area from Pimax Play',{page:'foveation',label:'Open'}], 'quad-coverage-cap':['Focus area size',{page:'foveation',label:'Open'}], 'quad-vertical-offset':['Vertical offset',{reveal:'pimaxVerticalOffset',label:'Open'}], 'quad-offset-gaze':['Vertical offset',{reveal:'pimaxVerticalOffset',label:'Open'}], 'quad-horizontal-offset':['Horizontal offset',{reveal:'pimaxHorizontalOffset',label:'Open'}], 'quad-offset-side':['Horizontal offset',{reveal:'pimaxHorizontalOffset',label:'Open'}],
  'quad-cheeky':['Quad Views and DLSS',{page:'foveation',label:'Open'}], 'quad-runtime':['Quad Views provider',{reveal:'quadViews',label:'Open'}], 'quad-adapter-provider':['Quad Views provider',{reveal:'quadViewsLayerDirectory',label:'Open'}],
  'quad-focus':['Focus adapter',null], 'pimax-native-replaced':['Quad Views provider',null], 'fovea-source':['Focus area source',{reveal:'foveaSource',label:'Open'}],
  'boost-choice':['CPU Boost',{page:'boost',label:'Open'}], 'engine-prefetch':['Terrain prefetch fix',{reveal:'boostPrefetch',label:'Open'}], 'monitor-mode':['Monitor mode in flight',{reveal:'flightDisplayMode',label:'Open'}], 'boost-high-priority':['DCS priority',{reveal:'boostDcsPriority',label:'Open'}],
  'framegen-factor':['Generated frames',{reveal:'frameGenFactor',label:'Open'}], 'flow-preset':['Optical flow',{reveal:'flowPreset',label:'Open'}], 'flow-scale':['Optical flow',{reveal:'nvidiaFlowScale',label:'Open'}],
  'fps-mode':['DCS frame limit',{reveal:'fpsLimit',label:'Open'}], 'fps-under-target':['DCS frame limit',{reveal:'fpsLimit',label:'Open'}], 'adaptive-cadence-cap':['DCS frame limit',{reveal:'fpsLimit',label:'Open'}],
  'refresh-rate':['Refresh rate',{reveal:'refreshFromHeadset',label:'Open'}], 'external-limiters':['Other FPS limits',null], 'runtime-reprojection':['Motion smoothing',null], 'native-quad-buffer':['Smoothness buffer',{reveal:'frameGenDeepPipeline',label:'Open'}],
  'route-mismatch':['Headset route',{page:'setup',label:'Open'}], 'steamvr-not-found':['SteamVR',{guide:'steamvr',label:'Guide'}],
  'gaze-bridge-missing':['Eye tracking on Sboys',{guide:'gaze',label:'Guide'}], 'runtime':['OpenXR runtime',{page:'setup',label:'Open'}],
  'active-backup':['Applied profile',{page:'recovery',label:'Stock DCS'}], 'deployment':['Files and components',{page:'diagnostics',label:'Review',review:true}],
  'write-access':['Write access to game folders',{action:'grantWriteAccess',label:'Grant access'}], 'write-blocked':['Write access to game folders',null],
  'dlss-gpu':['DLSS 5 graphics card',{page:'dlss',label:'Open'}], 'framegen-gpu':['Frame generation graphics card',{reveal:'frameGen',label:'Open'}],
  'foreign-dxgi':['Another program\'s dxgi.dll',null], 'graphics-addon':['Graphics add-on in DCS',null],
  'tobii-paused':['Desktop Tobii eye tracker',{action:'resumeTobii',label:'Start Tobii'}],
  'pupil-gaze':['Pupil shift',{page:'pupil',label:'Open'}], 'pupil-radius':['Pupil shift',{reveal:'pupilShiftEyeRadiusMm',label:'Open'}], 'pupil-image':['Pupil shift',{reveal:'pupilShiftVirtualImageM',label:'Open'}],
  'periphery-stability-strength':['Periphery stability',{reveal:'peripheryStabilityStrength',label:'Open'}], 'periphery-stability-provider':['Periphery stability',{page:'foveation',label:'Open'}], 'far-depth-needs':['Far depth',{page:'pupil',label:'Open'}], 'dcs-msaa':['DCS anti-aliasing',null], 'dcs-mirrors-fg':['DCS mirrors',null],
  'pupil-hotkey':['Pupil shift switch',{reveal:'pupilShiftToggleKey',label:'Open'}], 'pupil-hotkey-dcs':['Pupil shift switch',{reveal:'pupilShiftToggleKey',label:'Open'}],
  'depth-gaze':['Depth boost',{page:'pupil',label:'Open'}], 'depth-max':['Depth boost',{reveal:'depthBoostMax',label:'Open'}], 'depth-near':['Depth boost',{reveal:'depthBoostNearM',label:'Open'}],
  'depth-mode':['Depth boost',{reveal:'depthBoostMode',label:'Open'}], 'depth-realistic-max':['Depth boost',{reveal:'depthBoostRealisticMax',label:'Open'}], 'depth-far':['Depth boost',{reveal:'depthBoostFarStartM',label:'Open'}],
  'depth-hotkey':['Depth boost switch',{reveal:'depthBoostToggleKey',label:'Open'}], 'depth-hotkey-dcs':['Depth boost switch',{reveal:'depthBoostToggleKey',label:'Open'}],
  'color-hotkey':['Color mode key',{reveal:'colorModeKey',label:'Change'}], 'color-hotkey-dcs':['Color mode key',{reveal:'colorModeKey',label:'Change'}],
  'fg-mode-hotkey':['Frame generation key',{reveal:'frameGenModeKey',label:'Change'}], 'fg-mode-hotkey-dcs':['Frame generation key',{reveal:'frameGenModeKey',label:'Change'}], 'fg-key-cap':['DCS frame limit',{reveal:'fpsLimit',label:'Open'}], 'visual-gaze':['Eye-focus blur',{page:'foveation',label:'Open'}],
  'foveated-fg-needs':['Foveated frame generation',{reveal:'frameGenFoveated',label:'Open'}],

  'focus-preset':['Focus DLSS preset',{reveal:'focusDlssPreset',label:'Open'}],
  'periphery-preset':['Periphery DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}], 'periphery-preset-needs':['Periphery DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}],
  'periphery-preset-dlss':['DLSS preset',null], 'dlss-improvements-dlss':['DLSS improvements',null], 'fg-dlss-improvements-off':['DLSS improvements',{reveal:'dlssImprovements',label:'Open'}], 'nvidia-dlss-preset':['NVIDIA DLSS preset',{reveal:'peripheryDlssPreset',label:'Open'}],
  'neural-area':['DLSS 5 area',{reveal:'neuralFocusArea',label:'Open'}], 'neural-depth':['Depth convention',{reveal:'neuralDepth',label:'Open'}],
  'fovea-width':['Focus width',{reveal:'foveaWidth',label:'Open'}], 'fovea-height':['Focus height',{reveal:'foveaHeight',label:'Open'}], 'peripheral-scale':['Peripheral resolution',{reveal:'pimaxPeripheral',label:'Open'}],
  'foveated-sr-periphery':['Periphery resolution',{reveal:'foveatedDlssPeripheralScale',label:'Open'}], 'foveated-sr-center-preset':['Focus preset',{reveal:'foveatedDlssCenterPreset',label:'Open'}],
  'foveated-sr-periphery-preset':['Periphery preset',{reveal:'foveatedDlssPeripheryPreset',label:'Open'}], 'quad-focus-scale':['Center resolution',{reveal:'quadFocusScale',label:'Open'}], 'quad-sharpening':['Focus sharpening',{reveal:'quadSharpening',label:'Open'}], 'quad-periphery-contrast':['Periphery contrast',{reveal:'quadPeripheryContrast',label:'Open'}], 'quad-edge-blend':['Focus edge blending',{reveal:'quadEdgeBlend',label:'Open'}], 'quad-gaze-glide':['Smooth small moves',{reveal:'quadGazeGlideMs',label:'Open'}], 'quad-focus-fade-in':['Fade in',{reveal:'quadFocusFadeIn',label:'Open'}], 'quad-band-match':['Match brightness at the edge',{reveal:'quadBandMatch',label:'Open'}], 'neural-scale':['Working scale',{reveal:'neuralWorkingScale',label:'Open'}], 'neural-intensity':['Intensity',{reveal:'neuralIntensity',label:'Open'}], 'neural-local-tone':['Local tone',{reveal:'neuralLocalTone',label:'Open'}], 'neural-local-structure':['Local structure',{reveal:'neuralLocalStructure',label:'Open'}], 'neural-skin-structure':['Skin structure',{reveal:'neuralSkinStructure',label:'Open'}], 'neural-color':['Color strength',{reveal:'neuralColorStrength',label:'Open'}], 'neural-transfer':['Transfer strength',{reveal:'neuralTransferStrength',label:'Open'}], 'neural-paper-white':['Paper white scale',{reveal:'neuralPaperWhiteScale',label:'Open'}], 'neural-motion-x':['Motion scale X',{reveal:'neuralMotionScaleX',label:'Open'}], 'neural-motion-y':['Motion scale Y',{reveal:'neuralMotionScaleY',label:'Open'}], 'rendered-fps-cap':['Custom limit',{reveal:'renderedFpsCap',label:'Open'}], 'far-depth-hotkey':['Far depth switch',{reveal:'farDepthToggleKey',label:'Change'}], 'far-depth-hotkey-dcs':['Far depth switch',{reveal:'farDepthToggleKey',label:'Change'}], 'far-depth-preset':['Far depth',{reveal:'farDepthPreset',label:'Open'}], 'schema':['Profile file',null], 'profile-id':['Profile name',null], 'profile-name':['Profile name',null], 'enum':['Profile file',null]
};
/** A key conflict opens the key its message names first (ProfileValidation's wording). */
function conflictInfo(text) {
  const key = [['frame generation key','frameGenModeKey'],['3D audio switch','audioToggleKey'],['Far depth','farDepthToggleKey'],['color mode key','colorModeKey'],['Depth boost switch','depthBoostToggleKey'],['Pupil shift switch','pupilShiftToggleKey'],
    ['Engine Optimizations switch','engineToggleKey'],['DLSS 5 toggle','neuralToggleKey']].find(([name]) => String(text).startsWith('The '+name))?.[1] || 'diagnosticOverlayKey';
  return ['In-flight keys',{reveal:key,label:'Change'}];
}
/** An app-list check (ProfileValidation: "Free VRAM cannot close …", "Programs to close has …", "CPU Boost cannot move …",
 *  "Background apps has …") opens the list it names, inside its fold if need be. */
const APP_LIST_CHECKS = ['boost-launcher','boost-vd-stream','boost-app-name','boost-app-wildcard'];
function listInfo(text) {
  return ['CPU Boost app lists',{reveal:/^(Free VRAM|Programs to close)/.test(String(text)) ? 'freeVramApps' : 'boostBackgroundApps',label:'Open'}];
}
/** Visual realism's range checks are "visual-" + the field (ProfileValidation): they open that field. */
function visualInfo(id) {
  const f = /^visual-/.test(id) ? fields.find(x => x.path === id.slice(7)) : null;
  return f ? [plainTitle(f.title),{reveal:f.path,label:'Open'}] : undefined;
}
const GROUPS = [['fix','Must fix'],['check','Check yourself'],['ok','OK']];
/** Profile issues (every edit) and, after Check this PC, the readiness checks; one entry per id. */
function checkItems() {
  const items = [], seen = new Set();
  const add = (id,group,title,text,guide) => { const key = id+'|'+text; if (seen.has(key)) return; seen.add(key); const info = id === 'hotkey-conflict' ? conflictInfo(text) : APP_LIST_CHECKS.includes(id) ? listInfo(text) : CHECK_INFO[id] ?? visualInfo(id); items.push({id,group,title:info?.[0] || title,text,action:info?.[1] || (guide && !['paths','recovery'].includes(guide) ? {guide,label:'Guide'} : null)}); };
  // Profile checks follow the draft; readiness repeats them under the generic "Settings" title (Setup.cs). Those copies
  // are skipped even when the issue is gone, since state.issues is always the fresher list (a stale "DCS is running").
  for (const i of state?.issues || []) add(i.code, i.severity === 'Error' ? 'fix' : i.severity === 'Warning' ? 'check' : 'ok', 'Profile', i.message);
  for (const c of state?.readiness?.checks || []) if (c.title !== 'Settings')
    add(c.id, c.state === 'Error' ? 'fix' : c.state === 'Pass' ? 'ok' : 'check', c.title, c.detail, c.guide);
  return items;
}
function actionHtml(a) {
  if (!a) return '';
  if (a.reveal) return `<button class="link-button" data-reveal="${escape(a.reveal)}"${a.browse ? ' data-browse-after="1"' : ''}>${escape(a.label)} →</button>`;
  if (a.guide) return `<button class="link-button" data-guide="${escape(a.guide)}">${escape(a.label)} ↗</button>`;
  if (a.review) return `<button class="link-button" data-review="1">${escape(a.label)} →</button>`;
  if (a.action) return `<button class="link-button" data-run="${escape(a.action)}">${escape(a.label)} →</button>`;
  return a.page === 'diagnostics' ? '' : `<button class="link-button" data-open-page="${escape(a.page)}">${escape(a.label)} →</button>`;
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
  $('checksNote').textContent = r ? `This PC was checked with these settings: ${count('fix')} to fix, ${count('check')} to check yourself.` : 'Settings are checked as you change them. Check this PC also checks the headset software, drivers and write access.';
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
/** Home: what Launch DCS will do now and the checks in one line. What runs is the groups below; the route is in the top bar. */
function renderDashboard() {
  if (!profile || !state) return;
  renderLaunchNotice();
  const mode = launchState(), items = checkItems(), fix = items.filter(c => c.group === 'fix').length, check = items.filter(c => c.group === 'check').length;
  // While DCS runs, what is in DCS is what was applied: named only when the switches below (the draft) say something else.
  const inDcs = mode === 'running' && state.appliedDraft && runsWith(state.appliedDraft) !== runsWith(profile) ? 'In DCS now: ' + runsWith(state.appliedDraft, state.launchNotice).split(' · ').slice(1).join(' · ') : '';
  // Guided setup: the first step while nothing has ever been applied, a quiet link afterwards.
  const first = !state.appliedProfile && !state.originals?.count;
  const guided = `<button id="guidedSetup" class="${first ? 'button primary dash-setup' : 'link-button'}">${first ? 'First time? Guided setup' : 'Guided setup'}</button>`;
  // While DCS runs the top bar says what can change now; the flight summary below says when it comes.
  // Ready to fly: what the applied settings turn on, as a sentence ("Quad Views, Frame generation and Audio on").
  const onList = [...(runsWith(profile).split(' · ')[1] ?? '').split(' + ').filter(x => x && x !== 'DCS as it is'), profile.binauralAudio ? 'Audio' : null].filter(Boolean);
  const onNow = onList.length > 1 ? onList.slice(0,-1).join(', ')+' and '+onList.at(-1) : onList[0] ?? '';
  const details = {running:'',
    ready:state.foveaChanged ? state.foveaChanged : (onNow ? onNow+' on. ' : 'DCS runs as it is. ')+'Launch DCS starts DCS with them.', changes:state.updateNotInstalled && matchesApplied() ? 'DCS Control was updated. Launch DCS (or Apply) installs the new version\'s files; DCS started another way still runs the old ones.' : state.appliedDraft ? 'You changed settings since the last launch. Launch DCS applies them.' : 'Launch DCS saves DCS\'s original files first, then applies these settings.',
    invalid:'Correct the marked values before launching.'};
  const chips = [fix ? `<button class="dash-chip fix" data-open-page="diagnostics">${fix} thing${fix > 1 ? 's' : ''} to fix</button>` : '', check ? `<button class="dash-chip check" data-open-page="diagnostics">${check} thing${check > 1 ? 's' : ''} to check</button>` : '', !fix && !check ? '<button class="dash-chip ok" data-open-page="diagnostics">Nothing to fix</button>' : ''].join('');
  const stuckState = mode === 'running' && stuckDcs();
  // A DCS that looks stuck is the headline (not "Flying now"); its line is next to End DCS.
  const stuck = stuckState ? `<span class="dash-stuck" role="status">${escape(STUCK_WORDS[stuckState][1])}</span><button class="button secondary dash-end" data-end-dcs>${endDcsLabel()}</button>` : '';
  const reset = state.appliedDraft && mode === 'changes' && !matchesApplied() ? '<button class="link-button" data-reset-applied="1">Undo changes</button>' : '';
  // Before a flight only: programs that can be closed holding 1.5 GB or more of video memory, named (C# VramCensusReader). No buttons.
  const vram = mode !== 'running' && state.vramLine ? `<p class="dash-vram">${escape(state.vramLine)}</p>` : '';
  $('dashStatus').className = 'dash-status '+mode;
  // The top bar keeps the short state (STATE_WORDS); the card's headline says what is useful in it without repeating it.
  const headline = stuckState ? STUCK_WORDS[stuckState][0] : {ready:'All set', running:'Flying now', changes:state.appliedDraft ? 'Ready to launch' : 'Not applied yet', invalid:'Some values are out of range'}[mode] ?? STATE_WORDS[mode];
  $('dashStatus').innerHTML = `<span class="dash-dot" aria-hidden="true"></span><div class="dash-main"><b><span class="dash-state">${escape(headline)}</span></b>${details[mode] ? `<p>${escape(details[mode])}</p>` : ''}${vram}${inDcs ? `<small>${escape(inDcs)}</small>` : ''}</div><div class="dash-side">${stuck}${chips}${reset}${guided}</div>`;
  // While DCS runs the side column folds away, so the status is what the page shows.
  const folded = mode === 'running'; if ($('home').classList.contains('dcs-running') !== folded) { $('home').classList.toggle('dcs-running', folded); renderSupportPrompt(); }
}
document.addEventListener('click', e => { if (e.target.closest('[data-reset-applied]')) resetToApplied(); });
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
// ---- Last flight: read from the logs once DCS has exited --------------------------------------------------------------
let flightTimer, flightSequence = 0;
function loadFlight(delay = 0) {
  clearTimeout(flightTimer);
  flightTimer = setTimeout(async () => {
    const mine = ++flightSequence;
    try { const result = await request('lastFlight'); if (mine === flightSequence) { flight = result; renderFlight(); } } catch { }
  }, delay);
}
/** A field title without its markup (the EXPERIMENTAL tag), for search. */
const plainTitle = title => String(title).replace(/<[^>]+>/g,'').trim();
const fmt = (v,d = 0) => Number(v).toLocaleString('en-US',{maximumFractionDigits:d,minimumFractionDigits:d});
const share = v => Math.round(v*100)+'%';
function duration(seconds) { const t = Math.round(seconds), m = Math.floor(t/60), h = Math.floor(m/60); return h ? `${h} h ${m%60} min` : m ? `${m} min ${t%60} s` : `${t} s`; }
function renderFlight() {
  const body = $('flightBody'), f = flight?.flight;
  const strip = $('flightStrip'), details = $('flightDetails'), none = text => { strip.innerHTML = `<p class="fine">${text}</p>`; details.hidden = true; body.hidden = true; details.setAttribute('aria-expanded','false'); details.textContent = 'Details'; };
  if (flight?.running) { $('flightTitle').textContent = ''; body.innerHTML = ''; none('Your flight summary appears here when DCS closes.'); return; }
  if (!f) { $('flightTitle').textContent = 'No flight recorded yet'; body.innerHTML = ''; none('After a flight: how long, the frame rate, how smooth it was and what each feature did, read from the logs.'); return; }
  const start = new Date(f.start), seconds = (new Date(f.end) - start) / 1000;
  $('flightTitle').textContent = start.toLocaleString('en-GB',{weekday:'short',day:'numeric',month:'short',hour:'2-digit',minute:'2-digit'}) + (f.closed ? '' : ' · DCS did not close normally');
  renderFlightStrip(f, seconds);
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
    const passWord = {Steady:'Steady',Balanced:'Balanced',PreferRefresh:'Prefer refresh rate'}[g.preference] || 'Steady';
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
    rows.push(['Eye tracking',f.eyeTracking.supported ? 'Reached Quad Views' : 'Did not reach Quad Views',f.eyeTracking.supported ? 'The focus area followed your eyes.'
      : 'The focus area stayed in the center. Restart the headset in Pimax Play, then start DCS again. Desktop Tobii software can hold its eye tracker.',!f.eyeTracking.supported]);
  details.hidden = !rows.length;
  body.innerHTML = rows.length ? `<dl class="flight-grid">${rows.map(([k,v,d,warn]) => `<div class="flight-item${warn === true ? ' warn' : warn ? ' '+warn : ''}"><dt>${k}</dt><dd><b>${escape(v)}</b><small title="${escape(d)}">${escape(d)}</small></dd></div>`).join('')}</dl>` : '<p class="fine">DCS ran, but left no data for this flight.</p>';
}
/** The last flight in one strip: how long, the frame rate in the headset with the frame generation it mostly used, and
 *  how much of the time the headset got its frames on time. A value without a log is left out. */
function renderFlightStrip(f, seconds) {
  const t = Math.round(seconds), m = Math.floor(t / 60), h = Math.floor(m / 60);
  const cells = [['Length', h ? `${h} h ${m % 60}` : m ? String(m) : String(t), h ? 'min' : m ? 'min' : 's', '']];
  if (f.headset) {
    const g = f.framegen, levels = g ? [['1×',g.seconds1x || 0],['2×',g.seconds2x],['3×',g.seconds3x]].sort((a,b) => b[1] - a[1]) : null;
    const how = !g ? '' : levels[0][0] === '1×' ? 'mostly without generated frames' : `mostly ${levels[0][0]} generated`;
    cells.push(['Frame rate', fmt(f.headset.averageFps,0), 'FPS' + (how ? ' · ' + how : ''), '']);
    cells.push(['Smoothness', share(f.headset.atRefreshShare), `of the time at ${fmt(f.headset.compositorFps)} Hz`, f.headset.atRefreshShare >= .95 ? 'good' : f.headset.atRefreshShare < .8 ? 'warn' : '']);
  } else if (f.frameTime) cells.push(['DCS frame time', fmt(f.frameTime.p50Ms,1), 'ms, median', '']);
  $('flightStrip').innerHTML = cells.map(([k,v,unit,kind]) => `<div class="flight-cell${kind ? ' '+kind : ''}"><small>${k}</small><b>${escape(v)}<i>${escape(unit)}</i></b></div>`).join('');
}
function renderDiagnostics() { renderInventory(); renderEdits(); }
/** What an edit changes: the checks, the files Launch will write and Home. */
function renderEdits() {
  renderChecks();
  $('fileCount').textContent = plan ? plan.files.length+' FILES' : 'NOT REVIEWED';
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
  return plan ? plan.files.map(f => `<div class="file"><b>${f.replaces ? '~' : '+'} ${escape(f.path)}</b><p>${escape(f.purpose)} <span>· ${f.bytes.toLocaleString('en-US')} bytes</span></p>${(f.luaChanges || []).map(c => `<p>${escape(c.path)}: ${escape(c.previousRaw ?? 'absent')} → ${escape(c.installedRaw)}</p>`).join('')}</div>`).join('') : '<p class="fine">Nothing is written until you launch. Review files lists every file and DCS setting Launch DCS will write.</p>';
}
/** Recovery: one record of the original files DCS Control changed, restored with one button. */
const ORIGINAL_ACTIONS = {restore:'put the original back', remove:'remove it (DCS Control created it)', settings:'set back only the settings DCS Control changed'};
function renderOriginals() {
  const o = state.originals || {count:0, files:[]}, running = Boolean(state.dcsRunning), open = $('originalFiles')?.open;
  const when = o.lastActionAt ? new Date(o.lastActionAt).toLocaleString('en-GB') : null;
  const last = o.lastAction ? `<p class="fine">Last action: ${escape(o.lastAction)}${when ? ' · '+escape(when) : ''}</p>` : '';
  const folder = `<button class="link-button" id="openBackups" title="${escape(o.folder || '')}">Backups folder ↗</button>`;
  const rows = o.files.map(f => `<div class="file original-file"><b>${escape(f.path)}</b><p>${escape(ORIGINAL_ACTIONS[f.action] || f.action)}${f.detail ? ' · '+escape(f.detail) : ''}</p></div>`).join('');
  // The record cannot be read: nothing is guessed from it. Back to stock DCS removes only DCS Control's own files.
  const damaged = o.state === 'damaged';
  const newer = damaged && /newer version/.test(o.problem || '');
  $('originals').innerHTML = damaged
    ? `<div class="card originals-card" id="originalsCard"><div class="originals-head"><div><span class="tag">RECORD DAMAGED</span><h3>The record of original files can't be read</h3><p>${newer ? 'It was written by a newer version of DCS Control. Install that version again to go back to stock DCS.' : `DCS Control can't tell what your files were before it changed them, so Launch DCS writes nothing until you press Back to stock DCS. That removes DCS Control's own files${o.count ? ` (${o.count})` : ''} and starts a new record. DCS settings it changed in options.lua stay as they are: check them in DCS.`}</p><p class="fine">${escape(o.problem || '')}</p></div>${newer ? '' : `<button class="button secondary" id="restoreOriginals" ${running || busy ? 'disabled' : ''} ${running ? 'title="Close DCS before restoring"' : ''}>Back to stock DCS</button>`}</div>${rows ? `<details id="originalFiles"${open ? ' open' : ''}><summary>DCS Control's files found in DCS</summary><div class="file-list">${rows}</div></details>` : ''}<div class="inline-actions">${folder}</div></div>`
    : o.count
    ? `<div class="card originals-card" id="originalsCard"><div class="originals-head"><div><span class="tag">${state.appliedProfile ? 'APPLIED: '+escape((state.appliedName || state.appliedProfile).toUpperCase()) : 'CHANGED'}</span><h3>Original files · ${o.count} ${o.count === 1 ? 'file' : 'files'} changed by DCS Control</h3><p>Back to stock DCS puts each one back as it was before DCS Control first changed it. In DCS's settings file (options.lua) only the settings DCS Control changed go back; your own changes stay. Engine Optimizations and the other features stay off in DCS until you launch from here again.</p>${last}</div><button class="button secondary" id="restoreOriginals" ${running || busy ? 'disabled' : ''} ${running ? 'title="Close DCS before restoring"' : ''}>Back to stock DCS</button></div><details id="originalFiles"${open ? ' open' : ''}><summary>What Back to stock DCS does, file by file</summary><div class="file-list">${rows}</div></details><div class="inline-actions">${folder}</div></div>`
    : `<div class="card originals-card empty" id="originalsCard"><div class="empty-state"><h2>No changes to put back</h2><p>DCS Control has not changed any file. Launch DCS (or Apply without launching) backs up each original the first time it changes it.</p>${last}</div><div class="inline-actions">${folder}</div></div>`;
  $('restoreOriginals')?.addEventListener('click',() => run('restore').catch(()=>{}));
  $('openBackups').addEventListener('click',() => request('openBackups').catch(showError));
}
/** A setting or block hidden on its page (or in the top bar): its own element, its card or a fold around it. Search
 *  leaves it out. Focus values that follow Pimax Play stay findable: revealSetting shows the Pimax block for them. */
function hiddenOnPage(f) {
  if (!f.element) return true;
  if (f.element.hidden && f.page === 'foveation' && pimaxSource(profile)) return false;
  for (let e = f.element; e && !e.classList?.contains('page'); e = e.parentElement) if (e.hidden) return true;
  return false;
}
function openSearch() { $('searchDialog').showModal(); $('searchInput').value = ''; renderSearch(); $('searchInput').focus(); }
/** Earlier page names, so a search for them still finds the page's settings. */
const PAGE_ALIASES = {overview:'overview start',support:'troubleshooting',osd:'osd hotkeys',dlss:'dlss 5',setup:'detect my setup'};
function renderSearch() {
  const normalize = text => text.toLowerCase().replace(/[^a-z0-9]/g,'');
  const query = normalize($('searchInput').value);
  const shortcuts = [
    ['presets','Presets','Named copies of your settings: save a setup, switch, rename, duplicate or delete.','presetCards'],
    ['overview','Features','Turn Engine Optimizations, CPU Boost, Quad Views, DLSS 5, frame generation, 3D audio and the headset panel on or off on Home.','featureList'],
    ['dlss','Advanced image controls','DLSS 5 model corrections: tone, structure, masks, color, depth and motion guides.','neuralAdvanced'],
    ['foveation','Pimax Play focus values','Pimax Play\'s Quad View settings as Pimax Play shows them, and how bundled Quad Views reproduces them. Re-read them.','pimaxFovea'],
    ['boost','What happens at launch','Cores, processes, VRAM to free, the monitor mode and the DCS window the CPU Boost page would change on this PC.','boostPlan'],
    ['osd','In-flight keys','Every in-flight key (hotkey) and what it does.','keysControls'],
    ['osd','Headset panel (OSD)','The status panel in the headset: FPS and what is on. Show or hide it in flight with its key.','panelControls'],
    ['diagnostics','Files Launch DCS writes','Review files: every file and DCS setting Launch DCS writes for these settings.','planCard'],
    ['diagnostics','Checks','Must fix, check yourself and OK: what stands between these settings and a flight.','checkGroups'],
    ['overview','Last flight','Headset FPS, how often frames were generated, DCS frame time, DLSS 5, CPU Boost, whether Engine Optimizations really ran, the terrain prefetch fix, 3D audio and eye tracking from the last flight.','flightCard'],
    ['support','Diagnostic report','Save a text report: settings, checks and what was detected on this PC, as a file.','export'],
    ['support','Diagnostic package','One ZIP with the logs and settings needed to understand a problem, for a report.','diagnosticPackage'],
    ['support','DLSS 5 not applied','Why DLSS 5 did not reach the focus area in the last session.','dlssFocus'],
    ['setup','Read settings from this PC','Detect DCS, Pimax Play and headset values on this PC and fill them in. Nothing is applied until Launch.','detectSetup'],
    ['setup','Guided setup','Three steps: choose what to run, check it, then fly.','guidedSetupHere'],
    ['recovery','Stock DCS','Back to stock DCS: put back every file and setting DCS Control changed.','originals'],
    ['guide','Feature guide','What each feature does, what to expect from it and what it costs.','featureGuide']
  ].map(([page,title,description,id]) => ({page,title,description,path:id,element:$(id),input:$(id)}));
  searchResults = [...fields,...shortcuts].filter(f => !(profile?.desktop && VR_PAGES.includes(f.page)) && !hiddenOnPage(f)).filter(f => !query || normalize(plainTitle(f.title)+' '+f.description+' '+(f.detail || '')+' '+f.path+' '+pages.find(p => p[0] === f.page).slice(1,4).join(' ')+' '+(PAGE_ALIASES[f.page] || '')).includes(query));
  $('searchResults').innerHTML = searchResults.length ? searchResults.map((f,index) => `<button class="search-result" data-index="${index}"><div><b>${escape(plainTitle(f.title))}</b><small>${escape(f.description)}</small></div><span>${pages.find(p => p[0] === f.page)[1]} ›</span></button>`).join('') : '<div class="empty-state"><p>No settings match this search.</p></div>';
  $('searchResults').querySelectorAll('button').forEach(b => b.addEventListener('click',() => revealSetting(searchResults[Number(b.dataset.index)])));
}
// ---- Feature guide --------------------------------------------------------------------------------------------------
/** What each feature gives, what to expect from it and what it costs, in a few lines each (Feature guide page).
 *  impact: the one-word benefit on the card's badge; keyPath/keyText: its in-flight key (the profile's), if any. */
const GUIDE_SECTIONS = [
  ['every','Every pilot','On a monitor or any headset.'],
  ['vr','VR','Pimax, Sboys (SteamVR) and Quest 3 through Virtual Desktop.'],
  ['perception','Perception','Off by default. Most have an in-flight key to compare.'],
  ['visual','Visual realism','Off by default. The color mode key switches color modes in flight.'],
  ['audio','Audio','Off by default. For headphones, in VR or on a monitor.'],
  ['safety','Safety net','']
];
const FEATURE_GUIDE = [
  {section:'every', page:'engine', name:'Engine Optimizations', impact:'More FPS', on:p => p.engineOptimizations,
   gives:'DCS needs less CPU time for every frame. The image stays exactly the same.',
   expect:'Busy airfields and large missions benefit most when the CPU limits FPS. When GPU-bound or capped at headset refresh, average FPS changes little. Check for fewer late frames.',
   cost:'Nothing visible. The first start prepares some data for a few minutes.',
   needs:'On NVIDIA, MFAA off for DCS (Checks tells you). On AMD Radeon, the multi-threaded parts run without driver support, with a smaller gain.',
   keyPath:'engineToggleKey', keyText:'off and on, to compare'},
  {section:'every', page:'boost', name:'CPU Boost', impact:'Steadier', on:p => p.cpuBoost,
   gives:'DCS gets priority and its best CPU cores; other programs step out of its way while you fly.',
   expect:'Steadier frame times when other programs compete for the CPU. On a quiet PC the difference is small.',
   cost:'None. Undone when DCS exits.'},
  {section:'every', page:'dlss', name:'DLSS improvements', impact:'Calmer image', on:p => usesAnyDlssImprovement(p),
   gives:'Cleaner DLSS when you move: far fewer trails behind canopy frames and aircraft, and lights and afterburners move with their aircraft.',
   expect:'Cleaner edges, mostly at dusk and at night. Its parts (wing vapor, cockpit glass, auto exposure and others) are all on by default and can be turned off one by one in its fold. It works in flight; auto exposure applies at the next mission load.',
   cost:'About 0.3 ms per frame on an RTX 5090.',
   needs:'DCS\'s Upscaling set to DLSS. In VR or on a monitor.'},
  {section:'vr', page:'foveation', name:'Quad Views', impact:'More FPS', on:p => p.quadViews !== 'None',
   gives:'Full detail where you look, lower resolution around it.',
   expect:'Usually the biggest gain in VR. With eye tracking the sharp area follows your eyes and you rarely notice the edge.',
   cost:'A softer periphery, where thin lines can shimmer.',
   needs:'A fixed focus works on any headset. Eye tracking moves the focus with your eyes.'},
  {section:'vr', page:'framegen', name:'Frame generation', impact:'Smoother', on:p => p.frameGen !== 'Off',
   gives:'Generated frames between the ones DCS renders, so the headset gets a frame at every refresh.',
   expect:'Smooth motion even when DCS can\'t keep up. With Auto and Only when needed (the default), DCS renders at the refresh rate and frames are generated only while it falls behind, so you get less latency whenever DCS keeps up.',
   cost:'A little latency while frames are generated (more in 3×); the mouse moves at DCS\'s own frame rate unless Smooth mouse cursor is on.',
   needs:'An NVIDIA RTX card, or FidelityFX on other cards. Only when needed sets the DCS frame limit to the refresh rate unless you chose Custom or 300 FPS. Generated frames also use DCS\'s cockpit outline, depth and motion.'},
  {section:'vr', page:'framegen', name:'Helmet symbols', impact:'Clearer symbols', on:p => helmetSymbolsAvailable(p) && p.frameGenHelmetSymbols !== 'Off',
   gives:'Fewer double images on helmet displays such as the Apache’s IHADSS.',
   expect:'Best covers the whole sharp area of Quad Views. Off restores the 0.7.7 behavior.',
   cost:'Faster saves video memory but can occasionally cut off symbols at the edge of the sharp area during fast head turns.',
   needs:'Frame generation with Sharp HUD on or off.'},
  {section:'vr', page:'framegen', name:'Sharp HUD', impact:'Sharper HUD', on:usesHudSymbology,
   gives:'HUD symbols a little crisper in fast motion. Helmet symbols work independently.',
   expect:'A clean HUD while you turn. The symbols update at DCS\'s own HUD rate, about 20 times a second.',
   cost:'About 0.15 ms of GPU and 160 MB of video memory.',
   needs:'Frame generation.'},
  {section:'vr', page:'framegen', name:'Foveated frame generation', impact:'Less GPU and video memory', on:p => usesFoveatedFg(p),
   gives:'Generated frames are made for the focus area and for the rest of the view separately, instead of for the whole image.',
   expect:'A small focus area frees up GPU time and video memory. FPS stays the same at the refresh cap.',
   cost:'A very large focus area can cost more than it saves. One half-second pause on the loading screen.',
   needs:'NVIDIA frame generation and the bundled Quad Views.'},
  {section:'vr', page:'dlss', name:'DLSS 5', impact:'New look', vr:true, on:p => p.neuralRendering,
   gives:'NVIDIA\'s neural rendering reworks the image; with Quad Views, only where you look.',
   expect:'A different, more natural look of light and materials. Pair it with frame generation to keep the motion smooth.',
   cost:'GPU time and video memory.',
   needs:'An NVIDIA RTX card, your own nvngx_dlssnr.dll and DCS\'s Upscaling set to DLSS. Checks shows how to keep the HUD sharp.',
   keyPath:'neuralToggleKey', keyText:'off and on'},
  {section:'vr', page:'dlss', name:'Periphery DLSS preset', impact:'More FPS or fewer trails', vr:true, on:p => usesPeripheryDlssPreset(p),
   gives:'Another DLSS model outside the focus area; the focus area stays as sharp as before.',
   expect:'E or F: less GPU work, a little more shimmer on head turns. M: fewer trails behind canopy frames.',
   cost:'E or F: a little more shimmer at the edge of view. M: more GPU time.',
   needs:'The bundled Quad Views and DCS\'s Upscaling set to DLSS.'},
  {section:'vr', page:'osd', name:'Headset panel', impact:'Status', vr:true, on:usesHeadsetPanel,
   gives:'A small panel in the headset: FPS and what each feature is doing right now.',
   expect:'A quick look to see that everything runs, and to compare features with their keys.',
   cost:'None.',
   keyPath:'diagnosticOverlayKey', keyText:'show or hide'},
  {section:'perception', page:'pupil', name:'Depth boost', impact:'More depth', on:p => usesDepthBoost(p),
   gives:'The world outside gets more stereo depth, following where you look. The cockpit stays at your real eye distance.',
   expect:'Wingmen, tankers and targets look more 3D. Turn it off for landings.',
   cost:'Little GPU time.',
   needs:'Quad Views with eye tracking.',
   keyPath:'depthBoostToggleKey', keyText:'off and on'},
  {section:'perception', page:'pupil', name:'Far depth', impact:'More depth', on:usesFarDepth,
   gives:'More depth for distant aircraft, ships and terrain, from about 50 m to 2 km.',
   expect:'Far objects stand out more. The cockpit and the HUD stay exactly as they are.',
   cost:'Under 0.1 ms per frame.',
   needs:'The bundled Quad Views.',
   keyPath:'farDepthToggleKey', keyText:'off and on'},
  {section:'perception', page:'pupil', name:'Pupil shift', impact:'Steadier cockpit', on:p => usesPupilShift(p),
   gives:'Each eye is rendered from where its pupil really is.',
   expect:'The cockpit stays still when only your eyes move. Subtle, most visible on close panels.',
   cost:'No GPU cost.',
   needs:'Eye tracking. On Pimax and Sboys it also works with a fixed focus or without Quad Views.'},
  {section:'perception', page:'foveation', name:'Periphery stability', impact:'Calmer image', on:usesPeripheryStability,
   gives:'Calms the shimmer of thin lines (canopy frame, power lines, the horizon) outside the sharp area.',
   expect:'A quieter periphery; the sharp area is not touched.',
   cost:'Almost no GPU cost.',
   needs:'The bundled Quad Views.'},
  {section:'visual', page:'visual', name:'Color modes', impact:'Truer color', on:p => !p.desktop && p.colorMode !== 'Off',
   gives:'Fix corrects DCS\'s VR color faults. Enhanced adds a filmic look, richer color and eyes that adapt to light and dark.',
   expect:'Fix: deeper blacks, otherwise DCS\'s own look. Enhanced: warmer sunsets and more natural light and shadow.',
   cost:'0.05 ms (Fix), about 0.1 ms (Enhanced) plus night vision and glare.',
   keyPath:'colorModeKey', keyText:'Off, Fix, Enhanced'},
  {section:'visual', page:'visual', name:'Panel color correction', impact:'Truer color', on:p => !p.desktop && p.colorMode !== 'Off' && Number(p.panelGamut) > 0,
   gives:'For the Crystal Super: corrects the over-saturated colors its wide-gamut panels give DCS\'s image.',
   expect:'Calmer, more natural colors. HUD and MFDs are not affected.',
   cost:'Almost no GPU cost: it runs in the color mode\'s own pass.',
   needs:'The Fix or Enhanced color mode. Don\'t combine with Pimax\'s own color correction.'},
  {section:'visual', page:'visual', name:'Night vision and glare', impact:'Realism', on:p => !p.desktop && p.colorMode === 'Enhanced' && Boolean(p.nightVision || p.glare),
   gives:'At night, dim areas turn blue-gray like moonlight vision. Very bright lights get a soft halo.',
   expect:'Lights, lit instruments and the HUD keep their color. By day only the glare shows, around the sun and strong lights.',
   cost:'About 0.08 ms at night (night vision) and 0.1 ms (glare).',
   needs:'The Enhanced color mode.'},
  {section:'visual', page:'visual', name:'Eye-focus blur', impact:'Depth cue', on:p => usesGazeDof(p),
   gives:'Things nearer or farther than where you look go slightly soft, like a real eye.',
   expect:'The panel softens while you look outside, the terrain while you read a display. Sharp again the moment your eyes move.',
   cost:'About 0.18 ms.',
   needs:'Eye tracking. On Pimax and Sboys it also works with a fixed focus or without Quad Views.'},
  {section:'visual', page:'visual', name:'G vision', impact:'Realism', on:p => gVisionOn(p),
   gives:'Under high G, color fades and vision closes in toward where you look, then goes black. Red-out under negative G.',
   expect:'Works together with DCS\'s own G effect without doubling it.',
   cost:'About 0.04 ms, only while G is high.'},
  {section:'audio', page:'audio', name:'3D headphone audio', impact:'Hear direction', on:usesBinauralAudio,
   gives:'Sounds come from where they are: in front, behind, above, close in the cockpit.',
   expect:'Wingmen, rotors, missiles and switches you can place without looking. Radio and intercom stay as they are.',
   cost:'A little CPU on DCS\'s sound thread; no GPU.',
   needs:'Headphones. Works with the generic HRTF profile; your own SOFA file and head size make it more exact.',
   keyPath:'audioToggleKey', keyText:'off and on, to compare'},
  {section:'safety', page:'recovery', name:'Back to stock DCS', impact:'Undo all', on:() => false,
   gives:'Puts back every file and setting DCS Control changed, in one step.',
   expect:'DCS exactly as it was before. Your profiles stay, so Launch DCS applies them again.',
   needs:'Use it before updating or repairing DCS, or if a multiplayer server refuses you.'}
];
const GUIDE_START_DESKTOP = [
  ['1','Engine Optimizations','Turn it on first: more FPS where the CPU is the limit, same image.'],
  ['2','CPU Boost','Steadier frame times when other programs compete.']
];
const GUIDE_START = [
  ['1','Every pilot','Turn on Engine Optimizations: more FPS where the CPU is the limit, same image.'],
  ['2','In VR','Add Quad Views and Frame generation: the two that make the biggest difference.'],
  ['3','Then explore','DLSS 5 for a new look, Perception for depth. Try one at a time with its key.']
];
function renderGuide() {
  const box = $('featureGuide'); if (!box) return;
  const desktop = Boolean(profile?.desktop);
  const icon = id => pages.find(p => p[0] === id)?.[4] ?? '';
  const shown = FEATURE_GUIDE.filter(g => !(desktop && (g.vr || VR_PAGES.includes(g.page))));
  const card = g => {
    const on = Boolean(profile && g.on(profile)), index = shown.indexOf(g);
    const meta = [['Cost',g.cost],['Needs',g.needs]].filter(m => m[1]).map(([k,v]) => `<div><span>${k}</span><p>${escape(v)}</p></div>`).join('');
    const parsed = g.keyPath && profile ? (parseKey(profile[g.keyPath]) ?? parseKey(HOTKEYS[g.keyPath].fallback)) : null;
    const key = parsed && parsed[0] ? `<div class="guide-key"><kbd>${escape(keyLabel(parsed))}</kbd><span>${escape(g.keyText)}</span></div>` : '';
    return `<article class="guide-card${on ? ' on' : ''}">`
      + `<header><span class="guide-icon"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="${icon(g.page)}"/></svg></span>`
      + `<div class="guide-title"><h3>${escape(g.name)}</h3>${on ? '<span class="guide-state">ON</span>' : ''}</div><span class="guide-impact">${escape(g.impact)}</span></header>`
      + `<p class="guide-lead">${escape(g.gives)}</p><p class="guide-expect">${escape(g.expect)}</p>`
      + `<div class="guide-meta">${meta}</div>`
      + `<footer>${key}<button class="link-button" data-guide-page="${index}">Open →</button></footer></article>`;
  };
  const start = `<section class="guide-start${desktop ? ' two' : ''}" aria-label="Where to start">${(desktop ? GUIDE_START_DESKTOP : GUIDE_START).map(([n,t,d]) => `<div><b>${n}</b><div><h3>${t}</h3><p>${d}</p></div></div>`).join('')}</section>`;
  box.innerHTML = start + GUIDE_SECTIONS.map(([id,title,note]) => {
    const items = shown.filter(g => g.section === id); if (!items.length) return '';
    return `<section class="guide-section"><div class="guide-section-head"><h2>${title}</h2>${note ? `<p>${note}</p>` : ''}</div><div class="guide-grid">${items.map(card).join('')}</div></section>`;
  }).join('');
  box.querySelectorAll('[data-guide-page]').forEach(b => b.addEventListener('click',() => navigate(shown[Number(b.dataset.guidePage)].page)));
}
// ---- First-start tour -----------------------------------------------------------------------------------------------
const TOUR = [
  {title:'Welcome to DCS Control', text:'It sets DCS up for your headset (or the monitor) and makes it run faster. This short tour shows where everything is. You can open it again from Help & support.'},
  {target:'#nav-guide', title:'Feature guide', text:'What each feature does, what to expect and what it costs, in a few lines each. A good place to start.'},
  {target:'#routeSwitch', title:'How you fly', text:'Pick Pimax, Sboys (SteamVR), Quest 3 VD (Virtual Desktop), or Optimizations only for a monitor or another headset.'},
  {target:'#featureList', title:'What to turn on', text:'Switch on the features you want. Click a feature\'s name to open its settings.'},
  {target:'#nav-diagnostics', title:'Checks', text:'Before you fly, Checks lists anything to fix, with a button that takes you to the setting.'},
  {target:'#launch', title:'Launch DCS', text:'Always start DCS from here. It writes your profile into DCS first, then starts it.'},
  {target:'#nav-osd', title:'Keys & headset panel', text:'Every in-flight key and what it does, with the headset panel. In the app: Ctrl+1 to Ctrl+0 open the pages, Ctrl+Shift+C opens Checks, Ctrl+K finds a setting.'},
  {target:'#nav-recovery', title:'Back to stock DCS', text:'One step puts DCS back exactly as it was before DCS Control.'}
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
  const target = f.element.hidden ? (f.page === 'foveation' ? $('pimaxFovea') : f.element.closest('.card') ?? f.element) : f.element;
  for (let box = target.closest('details'); box; box = box.parentElement.closest('details')) box.open = true;
  // A folded list opens, so the found setting shows its programs.
  if (f.listSummary && f.input.hidden && !f.element.hidden) openList(f, true);
  target.scrollIntoView({block:'center'}); target.classList.remove('highlight'); void target.offsetWidth; target.classList.add('highlight');
  // A segmented choice takes focus on its selected option (the select under it is hidden).
  const focusTarget = f.segments ? f.segments.buttons.find(b => b.getAttribute('aria-checked') === 'true' && !b.disabled) || f.segments.buttons.find(b => !b.disabled) : f.input;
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
  text.textContent = rollbackError || (going && u.message) || rollbackDone || (!r ? '' : !r.available ? r.reason : rollbackArmed ? sentence : 'Trouble since the update? The version before it can be put back.');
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
    const r = await request('whatsNew',{startup});
    if (!r.show) return false;
    $('whatsNewTitle').textContent = `What's new in DCS Control ${r.short}`;
    $('whatsNewNotes').replaceChildren(notesFragment(r.notes || 'This copy has no release notes. They are on the Releases page on GitHub.'));
    if (!$('whatsNewDialog').open) $('whatsNewDialog').showModal();
    return true;
  } catch (error) { if (!startup) showError(error); return false; }
}
/** The support note, at most once a month (the app decides when), closed with one click: a card in Home's side column, or
 *  the banner while the side column is folded away (DCS running). Never both. */
let supportPrompt = false;
async function showSupport() {
  try { if ((await request('support',{startup:true})).show) { supportPrompt = true; renderHomeSide(); } } catch {}
}
function renderSupportPrompt() {
  const folded = $('home').classList.contains('dcs-running');
  $('supportBanner').hidden = !supportPrompt || !folded;
  const card = $('homeCard-support'); if (card) card.hidden = !supportPrompt || folded;
}
function closeSupportPrompt(off) { supportPrompt = false; renderSupportPrompt(); if (off) request('supportOff').catch(showError); }
// ---- Home's side column: support, what's new, the video, help and a tip ------------------------------------------------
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
    if (!['added','changed','fixed'].includes(section)) continue;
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
const ICON = {report:'M4 4h16v12H8l-4 4Z', manual:'M6 3h9l4 4v14H6Z M14 3v5h5', stock:'M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9 M4.5 4.5V9H9 M12 8.5v3.5l2.5 1.8'};
function renderHomeSide() {
  const hidden = hiddenCards(), close = (id, label) => `<button type="button" class="icon-button home-card-close" data-hide-card="${id}" aria-label="${label}" title="${label}">×</button>`;
  const card = (id, kicker, title, body, extra = '') => `<section class="home-card ${id}" id="homeCard-${id}" aria-label="${escape(title || kicker)}"${extra}>${close(id, id === 'support' ? 'Close' : 'Hide this card')}<small class="home-kicker">${escape(kicker)}</small>${title ? `<h3>${escape(title)}</h3>` : ''}${body}</section>`;
  const link = (key, text) => linkSet(key) ? `<button type="button" class="link-button" data-link="${key}">${text} ›</button>` : '';
  const cards = [];
  // Support: only when the monthly note is due, with the same Don't show again.
  cards.push(card('support','Support','DCS Control is free',`<p>If it makes your flights better, you can support it.</p><div class="home-card-links">${link('patreon','Patreon')}${link('kofi','Ko-fi')}<button type="button" class="link-button quiet" data-support-off>Don't show again</button></div>`, supportPrompt ? '' : ' hidden'));
  if (homeNews?.bullets.length && !hidden.has('news')) cards.push(card('news',`New in ${homeNews.short}`,"What's new",`<ul>${homeNews.bullets.map(b => `<li>${escape(b)}</li>`).join('')}</ul><div class="home-card-links"><button type="button" class="link-button" data-whats-new>Read more ›</button>${link('releases','All release notes')}</div>`));
  const v = homeLinks.video;
  if (v && linkSet('video') && !hidden.has('video')) cards.push(card('video','Video','',`<button type="button" class="home-video" data-link="video" title="Opens YouTube in your browser"><span class="home-thumb">${v.thumbnail ? `<img src="${escape(v.thumbnail)}" alt="">` : ''}${v.length ? `<i>${escape(v.length)}</i>` : ''}</span><b>${escape(v.title)}</b><small>YouTube · opens in your browser</small></button>`));
  if (!hidden.has('help')) cards.push(card('help','Help','',`<div class="home-help"><button type="button" data-home-help="report"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="${ICON.report}"/></svg>Report a problem<small>Diagnostic package</small></button>${linkSet('manual') ? `<button type="button" data-link="manual"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="${ICON.manual}"/></svg>User manual<small>Opens in your browser</small></button>` : ''}<button type="button" data-open-page="recovery"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="${ICON.stock}"/></svg>Put DCS back as it was<small>Stock DCS</small></button></div>`));
  const tips = (homeLinks.tips ?? []).map(t => tipText(t, profile)).filter(Boolean), tip = tips[homeTip % Math.max(1, tips.length)];
  if (tip && !hidden.has('tip')) cards.push(`<div class="home-tip" id="homeCard-tip"><b>Tip</b><span>${escape(tip)}</span>${close('tip','Hide tips')}</div>`);
  if (hidden.size) cards.push('<button type="button" class="link-button home-unhide" data-unhide-cards>Show hidden cards</button>');
  $('homeSide').innerHTML = cards.join('');
  // Not disabled while busy: setBusy(false) would not give them back (run() refuses commands while busy anyway).
  renderSupportPrompt();
}
document.addEventListener('click', e => {
  const t = e.target;
  const hide = t.closest('[data-hide-card]'); if (hide) { if (hide.dataset.hideCard === 'support') closeSupportPrompt(false); else { const set = hiddenCards(); set.add(hide.dataset.hideCard); setHiddenCards(set); } return; }
  if (t.closest('[data-unhide-cards]')) { setHiddenCards(new Set()); return; }
  if (t.closest('[data-support-off]')) { closeSupportPrompt(true); return; }
  if (t.closest('[data-whats-new]')) { showWhatsNew(false); return; }
  const link = t.closest('[data-link]'); if (link) { $('supportMenu').hidden = true; $('railSupport').setAttribute('aria-expanded','false'); request('supportLink',{key:link.dataset.link}).catch(showError); return; }
  if (t.closest('[data-home-help="report"]') && !busy) { run('diagnosticPackage').catch(()=>{}); return; }
});
/** The rail's Support: a small menu of the links that are set. */
function renderSupportMenu() {
  $('supportMenu').querySelectorAll('[data-link]').forEach(b => b.hidden = !linkSet(b.dataset.link));
  $('supportMenu').querySelector('hr').hidden = !['patreon','kofi'].some(linkSet) || !['youtube','github'].some(linkSet);
}
function toggleSupportMenu(open) {
  const menu = $('supportMenu'), r = $('railSupport').getBoundingClientRect();
  // Fixed, next to the button: the rail clips anything that leaves it.
  menu.style.left = Math.max(8, Math.min(r.left, innerWidth - 308)) + 'px'; menu.style.bottom = Math.max(8, innerHeight - r.top + 8) + 'px';
  menu.hidden = !open; $('railSupport').setAttribute('aria-expanded', String(open)); $('railSupport').classList.toggle('open', open);
  if (open) menu.querySelector('[data-link]:not([hidden])')?.focus();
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
}function initializeUpdates() {
  $('appVersionButton').addEventListener('click',() => showWhatsNew(false));
  $('whatsNewOpen').addEventListener('click',() => showWhatsNew(false));
  $('whatsNewClose').addEventListener('click',() => $('whatsNewDialog').close());
  $('updateNotesOpen').addEventListener('click',() => openUpdateDialog(false));
  // From an installation Update starts at once; an unzipped copy first says where the update goes.
  $('updateOpen').addEventListener('click',() => openUpdateDialog(!updates?.portable));
  $('updateHide').addEventListener('click',() => { updateBannerHidden = true; renderUpdates(); });
  $('supportOpen').addEventListener('click',() => { closeSupportPrompt(false); request('supportOpen').catch(showError); });
  $('railSupport').addEventListener('click',e => { e.stopPropagation(); toggleSupportMenu($('supportMenu').hidden); });
  document.addEventListener('click',e => { if (!$('supportMenu').hidden && !e.target.closest('#supportMenu')) toggleSupportMenu(false); });
  document.addEventListener('keydown',e => { if (e.key === 'Escape' && !$('supportMenu').hidden) { toggleSupportMenu(false); $('railSupport').focus(); } });
  // Ko-fi from two quiet places that are always there: Help & support and What's new (the rail's Support has a menu).
  { const card = document.createElement('div'); card.className = 'card support-card'; card.id = 'supportCard';
    card.innerHTML = '<div class="card-heading"><div><h2>Support the project</h2><p class="fine">DCS Control is free and open source. If it makes your flights better, you can buy me a coffee.</p></div><button type="button" class="button secondary" id="supportCardOpen" data-support title="Opens ko-fi.com in your browser"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="M12 20.5s-7.5-4.6-7.5-10.2A4.3 4.3 0 0 1 12 7.6a4.3 4.3 0 0 1 7.5 2.7c0 5.6-7.5 10.2-7.5 10.2Z"/></svg>Ko-fi</button></div>';
    $('updatesCard').after(card); }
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
  // The same groups, in the same order, as Home: Performance, Image, In the headset, Setup; then Help and Stock DCS.
  const groups = {engine:'Performance',foveation:'Image',pupil:'In the headset',setup:'Setup',support:'Help'};
  pages.forEach(p => { if (groups[p[0]]) { const g = document.createElement('div'); g.className = 'rail-group'; g.id = 'railGroup-'+p[0]; g.textContent = groups[p[0]]; $('navigation').append(g); } const b = document.createElement('button'); b.id = 'nav-'+p[0]; b.className = 'nav-item'; b.title = PAGE_KEYS[p[0]] ? p[1]+' ('+PAGE_KEYS[p[0]].join(' ')+')' : p[1]; if (PAGE_KEYS[p[0]]) b.setAttribute('aria-keyshortcuts',PAGE_KEYS[p[0]].join('+').replace('Ctrl','Control')); b.setAttribute('aria-label',p[1]); b.innerHTML = `<svg viewBox="0 0 24 24" aria-hidden="true"><path d="${p[4]}"/></svg><div><b>${p[5] || p[1]}</b><small>${p[3]}</small></div><span class="nav-state" id="navState-${p[0]}" hidden></span>`; b.addEventListener('click',() => navigate(p[0])); $('navigation').append(b); });
  buildFields(); buildFeatureList(); nameMoreButtons(); navigate('overview');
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
  $('searchOpen').addEventListener('click',openSearch); $('searchClose').addEventListener('click',() => $('searchDialog').close()); $('searchInput').addEventListener('input',renderSearch); $('searchInput').addEventListener('keydown',e => { if (e.key === 'Enter') { e.preventDefault(); revealSetting(searchResults[0]); } });
  $('refreshFlight').addEventListener('click',() => loadFlight(0));
  $('flightDetails').addEventListener('click',() => { const open = $('flightBody').hidden; $('flightBody').hidden = !open; $('flightDetails').setAttribute('aria-expanded',String(open)); $('flightDetails').textContent = open ? 'Hide details' : 'Details'; });
  initializeUpdates(); initializeNotices(); initializeTour();
  document.addEventListener('keydown',e => { if (e.ctrlKey && !e.altKey && (e.code === 'KeyK' || e.key.toLowerCase() === 'k')) { e.preventDefault(); if (!$('searchDialog').open) openSearch(); } if (!e.ctrlKey || e.altKey) return; const digit = /^Digit([0-9])$/.exec(e.code)?.[1] ?? (/^[0-9]$/.test(e.key) ? e.key : null); const key = e.shiftKey ? (e.code === 'KeyC' || e.key.toLowerCase() === 'c' ? 'C' : null) : digit; const target = key === null ? null : Object.keys(PAGE_KEYS).find(id => PAGE_KEYS[id].at(-1) === key && PAGE_KEYS[id].includes('Shift') === e.shiftKey); if (!target) return; e.preventDefault(); if (!$('nav-'+target).hidden) navigate(target); });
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
window.dcsUi = {loadNotices,showLaunchNotice,refreshDlssFocus,renderNotices,get notices(){return notices;},set notices(v){notices = v; renderNotices();},renderHomeSide,renderSupportMenu,tipText,homeOutput,engineFacts,loadEngineFacts,engineRuns,renderFeatures,renderFlight,set flight(v){flight = v;},newsBullets,get homeLinks(){return homeLinks;},set homeLinks(v){homeLinks = v;},set supportPrompt(v){supportPrompt = v; renderHomeSide();},get supportPrompt(){return supportPrompt;},request,run,pollDcs,renderDashboard,setBusy,askDxgiFirst,askDxgiFresh,checkUpdates,installUpdate,goBack,renderUpdates,set updates(v){updates = v;},setUpdateChecks,notesFragment,get updates(){return updates;},saveRuntime,forgetRuntime,adoptDraft,launchState,checkItems,loadFlight,resetToApplied,parseKey,keyLabel,get flight(){return flight;},get savedDraft(){return savedDraftJson;},set hrtfFixture(v){hrtfFixture = v;},importHrtf,removeHrtf,refreshAudio,get audioStatus(){return audioStatus;},refreshWorkflow:() => { renderOriginals(); updateWorkflow(); renderDashboard(); },applyLive,get liveStatus(){return liveStatus;},runsWith,navigate,draft,sync,showProfile,invalidate:change,fields,withFeatures,featureState,featureNotes,featureSummary,deriveIdentity,FEATURES,ENGINE_PARTS,HIDE_PARTS,DLSS_PARTS,rereadPimax,refreshBoostPlan,renderBoostPlan,matchesApplied,effectiveFovea,revealSetting,get boostRequests(){return boostSequence;},get statusTimers(){return [engineTimer && 'engine',pupilTimer && 'pupil',audioTimer && 'audio'].filter(Boolean);},engineShaderRows:(w,c) => { engineWarmup = w; engineCache = c; return shaderRows(); },get profile(){return profile;},get plan(){return plan;},get invalid(){return invalid;},get state(){return state;}};
// More / Less: shows or hides a setting's (or a card's) detail text; every page load starts with it folded.
document.addEventListener('click', e => {
  const b = e.target.closest('.more-toggle'); if (!b) return; const detail = $(b.getAttribute('aria-controls')); if (!detail) return;
  const open = b.getAttribute('aria-expanded') !== 'true'; b.setAttribute('aria-expanded',String(open)); detail.hidden = !open; b.textContent = open ? 'Less' : 'More';
});
document.addEventListener('click', e => { const stage = e.target.closest('.stage[data-page], [data-open-page]'); if (stage && !busy) navigate(stage.dataset.page || stage.dataset.openPage); });
document.addEventListener('click', e => {
  const link = e.target.closest('[data-reveal]'); if (!link || busy) return;
  const f = fields.find(x => x.path === link.dataset.reveal); revealSetting(f);
  if (link.dataset.browseAfter && f?.type === 'path' && !f.input.disabled) $('browse-'+f.path).click();
});
document.addEventListener('click', e => { if (e.target.closest('#rereadPimax') && !busy) rereadPimax(true); });
document.addEventListener('click', e => {
  const route = e.target.closest('#routeSwitch [data-route]');
  if (!route || busy) return;
  const target = route.dataset.route;
  if (target === 'Desktop') {
    if (profile.desktop) return;
    // Optimizations only: the VR settings stay in the profile and come back with the Pimax or Sboys route.
    profile.desktop = true;
  } else {
    if (!profile.desktop && target === profile.runtime) return;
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
// Radio-group keyboard behaviour for the route switch: arrows move the selection.
$('routeSwitch').addEventListener('keydown', e => {
  if (!['ArrowLeft','ArrowRight','ArrowUp','ArrowDown'].includes(e.key)) return;
  e.preventDefault();
  const buttons = [...$('routeSwitch').querySelectorAll('[data-route]')];
  const step = e.key === 'ArrowLeft' || e.key === 'ArrowUp' ? -1 : 1;
  const next = buttons[(buttons.indexOf(document.activeElement) + step + buttons.length) % buttons.length];
  next.focus(); next.click();
});
// Review files builds the read-only file list for the current draft; Back to stock DCS opens Recovery.
['reviewPlan','reviewPlanHere'].forEach(id => $(id).addEventListener('click', () => run('preview').catch(()=>{})));
$('openRecovery').addEventListener('click', () => navigate('recovery'));
// The top bar shows the status on one line; the whole sentence is its tooltip.
new MutationObserver(() => { $('status').title = $('status').textContent; }).observe($('status'),{childList:true,characterData:true,subtree:true});
// ---- Presets: named copies of the settings, kept by the app. Every edit is saved as it is made — into the draft, and
// into the active preset when there is one — so nothing here has an "unsaved" state or a Save button. The Presets page
// manages them; the button next to Home's title switches and saves a new one.
// presetEdit: the name being typed ({mode:'new'|'menu'} or {mode:'rename'|'duplicate',name}); presetArmed: a second click
// that is being asked for ({kind:'delete'|'switch',name}); presetMessage: what went wrong, next to where it happened.
let presetEdit = null, presetArmed = null, presetMessage = null, presetCardsKey = '';
function presetSavedMark(text) { const mark = $('presetSaved'); mark.textContent = text; mark.classList.toggle('pending', text !== 'Saved'); }
const presetWhen = iso => { const d = new Date(iso); return Number.isNaN(d.getTime()) ? '' : d.toLocaleString('en-GB',{day:'numeric',month:'short',hour:'2-digit',minute:'2-digit'}); };
function renderPresets() {
  const presets = state?.presets || {items:[],active:null,details:[]}, details = presets.details || [];
  // The button next to Home's title and its menu.
  $('presetName').textContent = presets.active || 'None'; $('presetButton').classList.toggle('none',!presets.active);
  if (!$('presetSaved').textContent) presetSavedMark('Saved');
  $('presetList').innerHTML = presets.items.length
    ? presets.items.map(name => `<button type="button" class="preset-item${name === presets.active ? ' active' : ''}" data-preset="${escape(name)}" aria-pressed="${name === presets.active}"><span class="preset-tick" aria-hidden="true">${name === presets.active ? '✓' : ''}</span><span class="preset-item-name">${escape(name)}</span></button>`).join('')
    : '<p class="preset-empty">No presets yet. Save these settings under a name, then switch between setups in one click.</p>';
  $('presetForm').hidden = presetEdit?.mode !== 'menu';
  const menuNote = presetMessage?.where === 'menu' ? presetMessage.text : ''; $('presetError').textContent = menuNote; $('presetError').hidden = !menuNote;
  // The Presets page.
  $('navState-presets').hidden = !presets.items.length; $('navState-presets').textContent = String(presets.items.length);
  $('presetCurrentTitle').textContent = presets.active ? presets.active : 'Not in a preset';
  $('presetCurrentText').textContent = (presets.active ? 'Every change you make is saved into this preset. ' : 'Your changes are saved as you make them. Save them under a name to keep this setup and switch back to it later. ')+'Now: '+profile.name+'.';
  $('presetPageForm').hidden = presetEdit?.mode !== 'new';
  const pageNote = presetMessage?.where === 'page' ? presetMessage.text : ''; $('presetPageNote').textContent = pageNote; $('presetPageNote').hidden = !pageNote;
  $('presetCount').textContent = details.length ? (details.length === 1 ? '1 preset' : details.length+' presets')+' · kept by DCS Control on this PC' : '';
  const key = JSON.stringify([details,presets.active,presetEdit,presetArmed,presetMessage,busy]); if (key === presetCardsKey) return;
  const typing = $('presetCards').querySelector('.preset-card-form input'), typed = typing && presetCardsKey.includes(JSON.stringify(presetEdit)) ? typing.value : null; presetCardsKey = key;
  $('presetCards').innerHTML = details.length ? details.map(d => {
    const active = d.name === presets.active, editing = presetEdit?.name === d.name ? presetEdit.mode : null, armed = presetArmed?.name === d.name ? presetArmed.kind : null, note = presetMessage?.where === d.name ? presetMessage.text : '';
    const form = editing ? `<form class="preset-form preset-card-form" data-preset-form="${editing}"><input type="text" maxlength="40" spellcheck="false" autocomplete="off" aria-label="${editing === 'rename' ? 'New name' : 'Name of the copy'}" value="${escape(editing === 'rename' ? d.name : (d.name+' copy').slice(0,40))}"><button class="button primary" type="submit">${editing === 'rename' ? 'Rename' : 'Create copy'}</button><button class="button quiet" type="button" data-preset-cancel>Cancel</button></form>` : '';
    return `<div class="preset-card${active ? ' active' : ''}" data-name="${escape(d.name)}"><div class="preset-card-row"><div class="preset-card-main"><div class="preset-card-title"><b>${escape(d.name)}</b>${active ? '<span class="preset-chip">Active</span>' : ''}</div><p class="preset-card-summary">${escape(d.summary || 'This preset\'s file cannot be read. Delete it, or replace it with a good copy.')}</p><small>Changed ${escape(presetWhen(d.modified))}${active ? ' · follows every change you make' : ''}</small></div>
      <div class="preset-card-actions">${active || !d.summary ? '' : `<button type="button" class="button secondary" data-act="use">${armed === 'switch' ? 'Use anyway' : 'Use'}</button>`}<button type="button" class="button quiet" data-act="rename">Rename</button><button type="button" class="button quiet" data-act="duplicate">Duplicate</button><button type="button" class="button quiet${armed === 'delete' ? ' danger' : ''}" data-act="delete">${armed === 'delete' ? 'Delete? Click again' : 'Delete'}</button></div></div>${form}${note ? `<p class="preset-error" role="alert">${escape(note)}</p>` : ''}</div>`;
  }).join('') : '<div class="preset-none"><b>No presets yet</b><p>A preset is a named copy of all your settings: one for day flying, one for night, one for a heavy mission. Set things up the way you like, then press <b>Save as a new preset</b>.</p></div>';
  $('presetCards').querySelectorAll('button').forEach(b => b.disabled = busy);
  const input = $('presetCards').querySelector('.preset-card-form input'); if (input) { input.focus(); if (typed === null) input.select(); else input.value = typed; }
}
function presetState(edit, armed = null, message = null) { presetEdit = edit; presetArmed = armed; presetMessage = message; renderPresets(); }
async function presetCommand(action, extras, where) {
  if (busy) return false;
  if (action === 'presetLoad') preVdFocus = null;
  if (invalid.size) { presetState(presetEdit,null,{where,text:'Correct the marked values first.'}); return false; }
  setBusy(true); clearTimeout(changedTimer); changedTimer = null; changedGeneration++;
  try { await flushDraft(); const result = await request(action,draft(extras)); presetEdit = presetArmed = presetMessage = null; sync(result); return true; }
  catch (error) { presetArmed = null; presetMessage = {where,text:error.message}; return false; }
  finally { setBusy(false); updateControls(); renderPresets(); }
}
/** Switching replaces the settings on screen: when they are in no preset (and are not the applied ones), ask once. */
async function presetUse(name, where) {
  const unsaved = !state.presets.active && !matchesApplied();
  if (unsaved && !(presetArmed?.kind === 'switch' && presetArmed.name === name)) { presetState(null,{kind:'switch',name},{where,text:'The settings on screen are not in a preset and will be replaced. Click again to switch, or save them as a preset first.'}); return false; }
  return presetCommand('presetLoad',{name},where);
}
// The preset menu next to Home's title.
$('presetNew').addEventListener('click',() => { presetState(presetEdit?.mode === 'menu' ? null : {mode:'menu'}); if (presetEdit) { $('presetInput').value = ''; $('presetInput').focus(); } });
$('presetManage').addEventListener('click',() => { $('presetMenu').open = false; navigate('presets'); });
$('presetForm').addEventListener('submit',async e => { e.preventDefault(); const name = $('presetInput').value.trim(); if (!name) { presetState(presetEdit,null,{where:'menu',text:'Give the preset a name.'}); return; } await presetCommand('presetSave',{name},'menu'); });
$('presetList').addEventListener('click',async e => {
  const item = e.target.closest('[data-preset]'); if (!item) return; const name = item.dataset.preset;
  if (name === state.presets.active || await presetUse(name,'menu')) $('presetMenu').open = false;
});
$('inventoryFiles').closest('details').addEventListener('toggle', () => { requestInventoryHashes(); if (inventoryHashing) renderInventory(); });
$('presetMenu').addEventListener('toggle',() => { if (!$('presetMenu').open && (presetEdit?.mode === 'menu' || presetMessage?.where === 'menu')) presetState(null); });
document.addEventListener('click', e => { const menu = $('presetMenu'); if (menu.open && !menu.contains(e.target)) menu.open = false; });
document.addEventListener('keydown', e => { if (e.key !== 'Escape') return; if ($('presetMenu').open) { if (presetEdit) presetState(null); else { $('presetMenu').open = false; $('presetButton').focus(); } } else if (presetEdit || presetArmed) presetState(null); });
// The Presets page.
$('presetPageNew').addEventListener('click',() => { presetState(presetEdit?.mode === 'new' ? null : {mode:'new'}); if (presetEdit) { $('presetPageInput').value = ''; $('presetPageInput').focus(); } });
$('presetPageForm').addEventListener('submit',async e => { e.preventDefault(); const name = $('presetPageInput').value.trim(); if (!name) { presetState(presetEdit,null,{where:'page',text:'Give the preset a name.'}); return; } await presetCommand('presetSave',{name},'page'); });
$('page-presets').addEventListener('click',async e => {
  if (e.target.closest('[data-preset-cancel]')) { presetState(null); return; }
  const button = e.target.closest('[data-act]'); if (!button) return; const name = button.closest('[data-name]').dataset.name, act = button.dataset.act;
  if (act === 'use') await presetUse(name,name);
  else if (act === 'rename' || act === 'duplicate') presetState(presetEdit?.name === name && presetEdit.mode === act ? null : {mode:act,name});
  // Deleting asks once, in place: the second click deletes.
  else if (act === 'delete') { if (presetArmed?.kind === 'delete' && presetArmed.name === name) await presetCommand('presetDelete',{name},name); else presetState(null,{kind:'delete',name}); }
});
$('presetCards').addEventListener('submit',async e => {
  const form = e.target.closest('[data-preset-form]'); if (!form) return; e.preventDefault();
  const name = form.closest('[data-name]').dataset.name, to = form.querySelector('input').value.trim(); if (!to) { presetState(presetEdit,null,{where:name,text:'Give the preset a name.'}); return; }
  await presetCommand(form.dataset.presetForm === 'rename' ? 'presetRename' : 'presetDuplicate',{name,to},name);
});
document.addEventListener('click', e => { const menu = $('launchMore'); if (menu.open && (!menu.contains(e.target) || e.target.closest('.workflow-links button'))) menu.open = false; });
document.addEventListener('keydown', e => { if (e.key === 'Escape' && $('launchMore').open) { $('launchMore').open = false; $('launchMore').querySelector('summary').focus(); } });
// Title-bar buttons: the window has no Windows frame, so the page provides them.
// Close saves the last edit first (its 700 ms save may still be waiting).
document.querySelectorAll('[data-window]').forEach(button => button.addEventListener('click',() => (button.dataset.window === 'close' ? closeAfterFlush() : request('window',{op:button.dataset.window})).then(r => { const max = document.querySelector('[data-window="maximize"]'); max.setAttribute('aria-label',r.maximized ? 'Restore' : 'Maximize'); max.title = r.maximized ? 'Restore' : 'Maximize'; }).catch(showError)));
// The window's Closing handler (WebWindow) calls closeAfterFlush; draftTest is the web smoke's.
Object.assign(window.dcsUi, {closeAfterFlush, draftTest});
Object.defineProperties(window.dcsUi, {commandsStarted:{get:() => commandsStarted}, commandDone:{get:() => commandDone}});
