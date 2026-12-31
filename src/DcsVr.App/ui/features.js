'use strict';
/* The features, and the rules that follow from the profile (<uses-rules>, twins of the C# rules). */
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
  if (p.picoConnect && !p.steamVrHeadset) p.picoConnect = false;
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
const ROUTES = {Pimax:{name:'Pimax',id:'pimax',software:'Pimax Play'}, SboysSteamVr:{name:'Sboys',id:'sboys',software:'SteamVR'}, VirtualDesktop:{name:'Quest 3 VD',id:'vd',software:'Virtual Desktop'}, QuestPro:{name:'Quest Pro VD',id:'vdpro',software:'Virtual Desktop'}, SteamVr:{name:'SteamVR',id:'steamvr',software:'SteamVR'}, Pico:{name:'PICO',id:'pico',software:'PICO Connect'}, MetaLink:{name:'Quest Link',id:'link',software:'Meta Horizon Link'}};
// <uses-rules>
/** A streamed Quest, through Virtual Desktop or over Meta's own Link: Quest refresh rates, no Pimax Play. */
const vdRoute = p => p.runtime === 'VirtualDesktop';
/** The routes that are a mark on another one (C# VrProfile.OnMetaLink, OnSteamVrHeadset, OnPicoConnect: a mark on the SteamVR headset's). */
const metaLinkRoute = p => Boolean(vdRoute(p) && p.metaLink), steamVrHeadsetRoute = p => Boolean(p.runtime === 'SboysSteamVr' && p.steamVrHeadset), picoRoute = p => Boolean(steamVrHeadsetRoute(p) && p.picoConnect);
/** No Pimax headset, so none of its software (C# !VrProfile.OnPimaxHeadset). */
const noPimax = p => vdRoute(p) || steamVrHeadsetRoute(p);
// </uses-rules>
/** The entry of the headset menu a profile's route is: Virtual Desktop has two headsets, a Quest 3 and a Quest Pro. */
const headsetOf = p => metaLinkRoute(p) ? 'MetaLink' : picoRoute(p) ? 'Pico' : steamVrHeadsetRoute(p) ? 'SteamVr' : vdRoute(p) && p.questPro ? 'QuestPro' : p.runtime;
const routeOf = p => ROUTES[headsetOf(p)] || ROUTES.Pimax;
/** A Quest 3 has no eye tracking; a Quest Pro has (C# VrProfile.HeadsetWithoutGaze). Over Link and on another SteamVR
 *  headset the pilot chooses: it depends on the headset. */
// <uses-rules>
const noEyes = p => vdRoute(p) && !p.questPro && !p.metaLink, NO_EYES = 'Quest 3 has no eye tracking.';
// </uses-rules>
/** The headset menu: [route, name, line, tag]. Optimizations only leaves DCS's VR settings, the runtime and the headset alone. */
const HEADSETS = [['Pimax','Pimax headset','Connected through Pimax Play'],['SboysSteamVr','Pimax through SteamVR','Needs the Sboys driver'],['VirtualDesktop','Meta Quest 3','Streamed with Virtual Desktop'],['QuestPro','Meta Quest Pro','Virtual Desktop, with eye tracking'],['MetaLink','Meta Quest (Link)','Link cable or Air Link','Experimental'],['SteamVr','SteamVR headset','Bigscreen Beyond, Index, Vive, PS VR2, Reverb G2 (Oasis)','Experimental'],['Pico','PICO Connect','Pico 4, 4 Ultra and others','Experimental'],['Desktop','Optimizations only','Any headset or monitor. DCS keeps its own VR settings.']];
const routeName = p => HEADSETS.find(h => h[0] === (p.desktop ? 'Desktop' : headsetOf(p)))?.[1] ?? 'Pimax headset';
// <uses-rules>
/** Quest 3 starting focus values, the same as C# HeadsetRoute.WithQuest3Focus (fixed focus 0.55 × 0.75, periphery 0.40). */
const QUEST3_FOCUS = {foveaSource:'Profile', gaze:'Fixed', foveaWidth:.55, foveaHeight:.75, peripheralScale:.4, quadFocusScale:1, quadEdgeBlend:.2, quadVerticalOffset:0, quadHorizontalOffset:0};
/** Quest 3 refresh rates in Virtual Desktop, the only ones the VD route accepts (C# ProfileValidation.Quest3RefreshHz); its slider snaps to them. */
const QUEST3_REFRESH = [72, 80, 90, 120];
/** The Quest 3 rate nearest to hz (144 becomes 120). */
const questRefresh = (hz, rates = QUEST3_REFRESH) => rates.reduce((best, r) => Math.abs(r - hz) < Math.abs(best - hz) ? r : best);
/** The same for a Quest Pro (C# HeadsetRoute.WithQuestProFocus, ProfileValidation.QuestProRefreshHz): the focus follows the eyes, 90 Hz at most. */
const QUESTPRO_FOCUS = {foveaSource:'Profile', gaze:'EyeTracked', foveaWidth:.5, foveaHeight:.5, peripheralScale:.4, quadFocusScale:1, quadEdgeBlend:.2, quadVerticalOffset:0, quadHorizontalOffset:0};
const QUESTPRO_REFRESH = [72, 80, 90];
const questRates = p => p.questPro ? QUESTPRO_REFRESH : QUEST3_REFRESH;
/** The starting focus values of each route without Pimax Play (C# HeadsetRoute.WithQuest3Focus, WithQuestProFocus, WithMetaLinkFocus, WithSteamVrHeadsetFocus, WithPicoConnectFocus). */
const ROUTE_FOCUS = {VirtualDesktop:QUEST3_FOCUS, QuestPro:QUESTPRO_FOCUS, MetaLink:QUEST3_FOCUS, SteamVr:QUEST3_FOCUS, Pico:QUEST3_FOCUS};
/** The runtime each headset menu entry is saved with; its marks say the rest. */
const ROUTE_RUNTIME = {QuestPro:'VirtualDesktop', MetaLink:'VirtualDesktop', SteamVr:'SboysSteamVr', Pico:'SboysSteamVr'};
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
  p.runtime = runtime; p.questPro = target === 'QuestPro'; p.metaLink = target === 'MetaLink'; p.picoConnect = target === 'Pico'; p.steamVrHeadset = target === 'SteamVr' || p.picoConnect;
  if (focus) Object.assign(p, focus, vdRoute(p) ? {headsetRefreshHz: questRefresh(p.headsetRefreshHz, questRates(p))} : {});
  else if (leaving) {
    const before = preVdFocus; preVdFocus = null;
    Object.assign(p, before || (target === 'Pimax' ? {foveaSource:'PimaxPlay', gaze:'EyeTracked'} : {foveaSource:'PimaxPlay'}));
  }
}
/** The focus movement that goes back to a Pimax with the rest of the focus from before; null when there is none to give back. */
const gazeBefore = (p, target) => noPimax(p) && ['Pimax','SboysSteamVr'].includes(target) ? preVdFocus?.gaze ?? null : null;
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
  // This is a copy, and guided setup makes several: the focus to give back is not used up by it.
  else if (route) { const kept = preVdFocus; p.desktop = false; switchRoute(p, route); preVdFocus ??= kept; }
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
  // On a CPU with one thread per core Above normal stays Normal (BoostPlanner.DcsPriority): the state says which one it is.
  const priority = p.boostDcsPriority === 'AboveNormal' && state?.boostPriority === 'Normal' ? 'Normal' : p.boostDcsPriority;
  return ['DCS at ' + (PRIORITY[priority] || priority), apps ? `${apps} app${apps > 1 ? 's' : ''} moved aside` : null, ...helpers].filter(Boolean).join(' · ');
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
/** Foveated frame generation is worth offering: normal NVIDIA frame generation with an eye-tracked focus that is not very large, and
 *  the graphics card was the limit in at least half of a last flight of a minute or more (10 s reports) that flew with it. */
function foveatedFgOffer(p) {
  const flown = flight?.running ? null : flight?.flight, cap = flown?.framegen ? flown.cap : null;
  return Boolean(cap && !(state?.appliedDraft && usesFoveatedFg(state.appliedDraft)) && cap.reports >= 6 && cap.gpuReports / cap.reports >= .5 && foveatedFgCan(p) && !p.frameGenFoveated && p.gaze === 'EyeTracked' && !largeFocus(p));
}
/** Quad Views draws four views for two, so it has to save enough pixels. A focus area that follows the eyes can be small; a
 *  fixed one has to be large: the Quest 3's leaves 57 % of the pixels, and flew slower than no Quad Views (GitHub #119). Not
 *  offered on a Pimax, whose picture is large enough either way, nor where something chosen runs on the focus area. */
const quadFixedTip = p => !p.desktop && noPimax(p) && quad(p) && p.gaze === 'Fixed' && !p.quadViewsLayerDirectory && !p.neuralRendering && !usesFoveatedFg(p) && !p.farDepth && !p.quadHeadFocus;
/** The other way round: a Quest Pro without Quad Views, and the graphics card the limit in at least half of a last flight of a minute or more. */
function quadTrackedTip(p) {
  const cap = flight?.running ? null : flight?.flight?.cap;
  return Boolean(cap && cap.reports >= 6 && cap.gpuReports / cap.reports >= .5 && !p.desktop && headsetOf(p) === 'QuestPro' && !quad(p));
}
const OPENXR_TOOLKIT = 'XR_APILAYER_MBUCCHIA_toolkit';
/** What Home offers about the VR add-ons and other programs found (C# AddOnOffers), about the last flight and for the headset, each until it is done or closed for good. One without an action only tells. */
const ADDON_OFFERS = {
  toolkitOff:{title:'OpenXR Toolkit found', text:'It does not work with Quad Views. Other games keep it.', action:'Turn off for DCS', done:'OpenXR Toolkit is off for DCS from the next launch.', open:['addons','addOnList'],
    path:'layersOffForDcs', isDone:p => p.desktop || layerOffForDcs(p, OPENXR_TOOLKIT), apply:() => setLayerOffForDcs(OPENXR_TOOLKIT, true)},
  oneCpuManager:{title:'Process Lasso is running', text:'It does a similar job to CPU Boost. Let only one of them manage DCS: turn off CPU Boost here, or the rules for DCS in Process Lasso.', action:'Turn off CPU Boost', done:'CPU Boost is off from the next launch.', open:['boost'],
    path:'cpuBoost', isDone:p => !p.cpuBoost, apply:() => { profile.cpuBoost = false; boostChanged(); }},
  headRotation:{title:'VectorXR found', text:'To use its head rotation in DCS, turn it on here.', action:'Turn on', done:'VectorXR head rotation is on from the next launch.', open:['addons','group-rotation'],
    path:'keepVectorXrHeadRotation', isDone:p => p.desktop || Boolean(p.keepVectorXrHeadRotation), apply:() => { profile.keepVectorXrHeadRotation = true; }},
  reShade:{title:'ReShade found', text:'The largest optimizations run with it. Some smaller ones, Fix stars and Fix sun glare stay off: Checks lists them.', open:['engine'], isDone:p => !p.engineOptimizations},
  reShadeVrem:{title:'ReShade with VREM found', text:'Multi-threaded G-buffer, one of the largest optimizations, stays off with VREM. Its colors and sharpening add to those of DCS Control: use one or the other.', open:['engine'], isDone:p => !p.engineOptimizations},
  reShadeAddOn:{title:'ReShade add-on found', text:'With it, the largest optimizations stay off: multi-threaded shadows and G-buffer. For their gain, remove the add-on from DCS.', open:['engine'], isDone:p => !p.engineOptimizations},
  foveatedFg:{title:'Graphics card at its limit', text:'It was in your last flight. Foveated frame generation takes less of its time.', action:'Turn on', done:'Foveated frame generation is on from the next launch.', open:['framegen','setting-frameGenFoveated'],
    path:'frameGenFoveated', isDone:p => !foveatedFgOffer(p), apply:() => { profile.frameGenFoveated = true; }},
  quadFixed:{title:'Tip: try without Quad Views', text:'Without eye tracking it saves less, and it needs more from the processor. With eye tracking, choose Eye tracked instead.', action:'Turn off Quad Views', done:'Quad Views is off from the next launch.', open:['foveation'],
    path:'quadViews', isDone:p => !quadFixedTip(p), apply:() => setFeature(profile, 'quad', false)},
  quadTracked:{title:'Tip: try Quad Views', text:'The graphics card was at its limit in your last flight. Your headset has eye tracking: Quad Views draws full detail only where you look.', action:'Turn on Quad Views', done:'Quad Views is on from the next launch.', open:['foveation'],
    path:'quadViews', isDone:p => !quadTrackedTip(p), apply:() => { setFeature(profile, 'quad', true); profile.gaze = 'EyeTracked'; showProfile(['gaze']); }}
};
const offerClosedKey = id => 'addOnOfferClosed:'+id;
const offerClosed = id => { try { return localStorage.getItem(offerClosedKey(id)) === '1'; } catch { return false; } };
function renderAddOnOffers() {
  const open = !profile ? [] : [...(state?.addOnOffers ?? []), 'foveatedFg', 'quadFixed', 'quadTracked'].filter(id => ADDON_OFFERS[id] && !ADDON_OFFERS[id].isDone(profile) && !offerClosed(id));
  const html = open.map(id => { const o = ADDON_OFFERS[id]; return `<section class="notice" id="offer-${id}" aria-label="${o.title}"><button type="button" class="icon-button home-card-close" data-offer-close="${id}" aria-label="Don't show again" title="Don't show again">×</button><b>${o.title}</b><p>${o.text}</p><div class="banner-links">${o.action ? `<button type="button" class="link-button" data-offer-apply="${id}">${o.action}</button>` : ''}<button type="button" class="link-button" data-offer-open="${id}">Open settings</button></div></section>`; }).join('');
  const box = $('addOnOffers'); if (box.dataset.html !== html) { box.dataset.html = html; box.innerHTML = html; } box.hidden = !open.length;
}
function initializeAddOnOffers() {
  $('addOnOffers').addEventListener('click',e => {
    const {offerClose, offerApply, offerOpen} = e.target.closest('button')?.dataset ?? {};
    if (offerClose) { try { localStorage.setItem(offerClosedKey(offerClose),'1'); } catch { } renderAddOnOffers(); }
    if (offerOpen) navigate(...ADDON_OFFERS[offerOpen].open);
    if (offerApply && !busy) { const o = ADDON_OFFERS[offerApply]; o.apply(); showProfile([o.path]); change(); renderAddOnOffers(); say(o.done, undoLast); }
  });
}
function noteHtml([kind,text,path,action,keep]) { return `<div class="feature-note ${kind}"><span>${escape(text)}</span>${path ? `<button class="link-button" data-reveal="${path}"${action === 'Select file' ? ' data-browse-after="1"' : ''}>${escape(action)}</button>` : ''}${keep ? '<button type="button" class="link-button" data-keep-focus>Keep this size</button>' : ''}</div>`; }
/** Home's rows, the presets and the facts beside the open tab. */
function renderFeatures() { if (!profile) return; renderHomeRows(); renderPresets(); renderInfo(); }
/** Back to the applied profile's settings, exactly as Launch DCS would use them. */
function resetToApplied() {
  if (busy || !state?.appliedDraft) return;
  setCombinations(appliedCombinations());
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
