'use strict';
/* The panels of Pupil shift, visual realism and 3D audio. */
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
/** HUD fix can work (VrProfile.HudFixCan), with or without Sharp HUD and Foveated frame generation. */
const hudFixCan = p => Boolean(!p.desktop && p.frameGen === 'Nvidia');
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
const dcsRunsDlss = () => { const upscaling = dcsSetting('graphics.Upscaling'); return upscaling === 'dlss' || (!upscaling || upscaling === 'off') && dcsSetting('graphics.AA') === 'dlaa'; };
const dlssOffInDcs = p => Boolean(dcsSetting('graphics.Upscaling') && !dcsRunsDlss() && (p.desktop || !nr(p) && !foveatedSr(p)));
/** What keeps a feature that is on (or a whole tab) from running: [text, setting to open], else null. */
function groupNeed(id, p) {
  if (p && id === 'dlss') return dlssOffInDcs(p) ? [state?.gpu?.nvidiaRtx === false ? `DLSS needs an NVIDIA RTX graphics card, so these settings do nothing here. This PC has ${state.gpu.names}.` : 'DLSS is off in DCS, so these settings do nothing now. In DCS, set Anti-aliasing to DLAA or Upscaling to DLSS.'] : null;
  if (!p || p.desktop) return null; const vd = noEyes(p), quadNeed = ['Needs the bundled Quad Views.','quadViews'];
  const eyes = vd ? [NO_EYES] : p.quadViews === 'None' ? ['Needs Quad Views.','quadViews'] : ['Needs eye tracking.','gaze'];
  if (id === 'fsr') return p.quadViews === 'None' ? null : ['Works without Quad Views only.','quadViews'];
  if (id === 'far') return quad(p) ? null : quadNeed;
  if (id === 'stability') return quad(p) ? null : quadNeed;
  if (id === 'rotation') return p.quadViews === 'PimaxNative' ? quadNeed : null;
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
