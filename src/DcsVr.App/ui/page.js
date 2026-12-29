'use strict';
/* What the page works on: the state and the profile, the requests to the app, dialogs and small helpers. */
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
const FOCUS_RANGES = {center:[50,200,1], picture:[70,200,1], peripheral:[16,100,1], fov:[10,90,1]};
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
  }, soon(250));
}
function applyChanged(r) {
  if (!state || !r || !r.issues) return;
  state.issues = r.issues; state.headsetPicture = r.headsetPicture ?? null; if (r.activeRoute) state.activeRoute = r.activeRoute; state.foreignDxgi = r.foreignDxgi ?? null; if ('headsetRefresh' in r) state.headsetRefresh = r.headsetRefresh; if ('ownQuadViews' in r) state.ownQuadViews = r.ownQuadViews;
  if ('addOnOffers' in r) { state.addOnOffers = r.addOnOffers; renderAddOnOffers(); }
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
  }, soon(700));
}
// draftSaving: the last save on its way (the backend answers them in order), so a flush waits for it. draftDetach: Undo
// changes went back to the installed settings, which are no preset's edit: the next save leaves the active preset first.
// It holds the name of the preset to leave and stays after a failed save, so the next save tries again; once that preset
// is no longer the active one it is dropped, so a preset made active later keeps following its edits.
// draftTest: the web smoke's hooks (failNext: the next save is refused; sent: the order of saves and window requests, a
// save that leaves the active preset marked; detach: the preset a pending Undo still has to leave; quick: a tenth of the wait
// after an edit).
let draftSaving = null, draftDetach = null;
const draftTest = {failNext:false, sent:null, quick:false, get detach() { return draftDetach; }};
const soon = ms => draftTest.quick ? ms / 10 : ms;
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
  const switched = state && Boolean(state.dcsRunning) !== Boolean(next.dcsRunning);
  state = next; if (switched) dcsSwitched();
  if (next.version) $('appVersion').textContent = next.version.split('-')[0]; profile = clone(next.profile); dcs = next.dcs ?? ''; options = next.options ?? ''; plan = next.plan; invalid.clear();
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
