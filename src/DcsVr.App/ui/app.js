'use strict';
/* The start: loaded last, because initialize() uses every file before it. The presets are here too. */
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
  initializeUpdates(); initializeNotices(); initializeAddOnOffers(); initializeTour();
  // Ctrl+K search, Ctrl+1 to Ctrl+0 the sections of the rail, Ctrl+Shift+C the checks.
  document.addEventListener('keydown',e => {
    if (!e.ctrlKey || e.altKey) return;
    if (!e.shiftKey && (e.code === 'KeyK' || e.key.toLowerCase() === 'k')) { e.preventDefault(); if (!document.querySelector('dialog[open]:modal')) openSearch(); return; }
    if (e.shiftKey) { if (e.code === 'KeyC' || e.key.toLowerCase() === 'c') { e.preventDefault(); navigate('checks'); } return; }
    const digit = /^Digit([0-9])$/.exec(e.code)?.[1] ?? (/^[0-9]$/.test(e.key) ? e.key : null); if (digit === null) return;
    const section = UI.sections[digit === '0' ? 9 : Number(digit) - 1]; if (!section) return; e.preventDefault(); if (!$('nav-'+section.id).hidden) navigate(section.id);
  });
  try { sync(await request('ready')); loadFlight(); loadHomeSide(); loadNotices(); loadCombinations(); window.uiReady = true; showWhatsNew(true).then(shown => { if (shown) return; if (!window.offlineFixture && !tourSeen(false)) openTour(); else if (!window.offlineFixture) showSupport(); }); checkUpdates(false); }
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
window.dcsUi = {renderAddOnOffers,largeFocus,largeFocusNotice,engineRefusals,loadNotices,showLaunchNotice,refreshDlssFocus,renderNotices,get notices(){return notices;},set notices(v){notices = v; renderNotices();},renderHomeSide,renderSupportMenu,tipText,homeOutput,headsetOf,gazeBefore,engineFacts,loadEngineFacts,engineRuns,renderFeatures,renderFlight,set flight(v){flight = v;},newsBullets,get homeLinks(){return homeLinks;},set homeLinks(v){homeLinks = v;},set supportPrompt(v){supportPrompt = v; renderHomeSide();},get supportPrompt(){return supportPrompt;},request,run,pollDcs,takeDcsSettings,renderDashboard,setBusy,askDxgiFirst,askDxgiFresh,checkUpdates,installUpdate,goBack,renderUpdates,set updates(v){updates = v;},setUpdateChecks,notesFragment,get updates(){return updates;},saveRuntime,forgetRuntime,adoptDraft,launchState,checkItems,loadFlight,resetToApplied,parseKey,keyLabel,get flight(){return flight;},get savedDraft(){return savedDraftJson;},set hrtfFixture(v){hrtfFixture = v;},importHrtf,removeHrtf,refreshAudio,get audioStatus(){return audioStatus;},refreshWorkflow:() => { renderOriginals(); updateWorkflow(); renderDashboard(); },applyLive,get liveStatus(){return liveStatus;},runsWith,navigate,openSearch,searchFor,renderSearch,renderChanges,undoLast,putBack,changesBetween,waitingChanges,groupOn,get page(){return page;},get undoSteps(){return undoSteps;},get flightLog(){return flightLog;},set flightLog(v){flightLog = v;},get presetContents(){return presetContents;},draft,sync,showProfile,invalidate:change,fields,withFeatures,featureState,featureNotes,featureSummary,deriveIdentity,FEATURES,HEADSETS,UI,ENGINE_PARTS,HIDE_PARTS,DLSS_PARTS,rereadPimax,refreshBoostPlan,renderBoostPlan,matchesApplied,effectiveFovea,revealSetting,get boostRequests(){return boostSequence;},get statusTimers(){return [engineTimer && 'engine',pupilTimer && 'pupil',audioTimer && 'audio'].filter(Boolean);},engineShaderRows:(w,c) => { engineWarmup = w; engineCache = c; return shaderRows(); },get profile(){return profile;},get plan(){return plan;},get invalid(){return invalid;},get state(){return state;}};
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
$('introAlsoOpen').addEventListener('click', () => { $('compareDialog').close(); navigate(UI.introduction.also.group); });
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
