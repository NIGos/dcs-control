// Called by the hidden host on a fresh page for each saved draft. The last
// restart only verifies the previous edit. No native file picker is opened.
window.checkHelmetProfile = async function({expected,choice,width,height,scale}) {
  const check = (ok,message) => { if (!ok) throw new Error(message); };
  for (let i=0; i<300 && !window.uiReady; i++) await new Promise(resolve => setTimeout(resolve,20));
  check(window.uiReady,'Helmet page did not start');
  const ui = window.dcsUi, $ = id => document.getElementById(id), path = 'frameGenHelmetSymbols';
  const group = $('seg-'+path), row = $('setting-'+path), area = $('scrollArea'), buttons = [...group.querySelectorAll('button')];
  const selected = value => ui.profile[path] === value && $('input-'+path).value === value &&
    buttons.filter(b => b.getAttribute('aria-checked') === 'true').map(b => b.dataset.value).join() === value;
  const pick = value => { buttons.find(b => b.dataset.value === value).click(); check(selected(value),'Could not choose '+value); };
  ui.navigate('framegen');
  check(selected(expected),'Wrong helmet choice on startup');
  check(innerWidth === width && innerHeight === height && devicePixelRatio === scale,
    'Wrong viewport '+innerWidth+' × '+innerHeight+' @ '+devicePixelRatio);
  // Each choice says under the buttons what it does; the longest text must fit as well.
  for (const shown of ['Faster',expected]) {
    pick(shown);
    row.scrollIntoView({block:'center',behavior:'instant'});
    const bounds = area.getBoundingClientRect();
    check(!row.closest('[hidden]') && area.scrollWidth <= area.clientWidth && document.documentElement.scrollWidth <= innerWidth,
      'Frame generation overflows at '+scale);
    for (const e of [row,group,...buttons,$('mean-'+path)]) {
      const rect = e.getBoundingClientRect();
      check(rect.width > 0 && rect.height > 0 && rect.left >= bounds.left-1 && rect.right <= bounds.right+1 &&
        rect.top >= bounds.top-1 && rect.bottom <= bounds.bottom+1 && e.scrollWidth <= e.clientWidth+1 && e.scrollHeight <= e.clientHeight+1,
        'Clipped '+(e.id || e.textContent)+' at '+scale);
    }
  }
  if (!choice) return true;
  pick(choice);
  const saved = () => ui.savedDraft === JSON.stringify(ui.draft()) && $('presetSaved').textContent === 'Saved';
  for (let i=0; i<200 && !saved(); i++) await new Promise(resolve => setTimeout(resolve,20));
  check(saved(),'Helmet edit did not autosave');
  const click = async id => {
    ui.navigate('presets');
    const before = ui.commandsStarted; $(id).click();
    check(ui.commandsStarted > before,id+' did not start');
    await ui.commandDone;
  };
  await click('saveProfile');
  ui.navigate('framegen'); pick(choice === 'Off' ? 'Best' : 'Off');
  await click('importProfile');
  check(selected(choice),'Import did not restore '+choice);
  await flushDraft();
  await ui.run('apply');
  await flushDraft();
  ui.navigate('framegen');
  row.scrollIntoView({block:'center',behavior:'instant'});
  check(selected(choice),'Apply lost the helmet choice');
  // The text can paint over the status dot even when the header has no scrollbar.
  const title = document.createRange(); title.selectNodeContents($('statusTitle'));
  const text = title.getBoundingClientRect(), dot = $('statusDot').getBoundingClientRect();
  check(text.width > 0 && dot.right < text.left && dot.left > $('routeButton').getBoundingClientRect().right &&
    text.right < $('launch').getBoundingClientRect().left, 'Header overlaps at '+scale);
  return true;
};

window.runWebSmoke = async function(userGuide) {
  const checks = [], ui = window.dcsUi, $ = id => document.getElementById(id);
  // webSmokeProgress: what the host names when the whole run takes too long.
  function check(name,value,detail) { if (!value) throw new Error(detail === undefined ? name : name + " " + detail); checks.push(name); window.webSmokeProgress = {passed:checks.length,last:name}; }
  // Every editable profile control, by path (in page order). Adding or removing a control means adding or removing it
  // here; a failure names the paths that differ. frameGenPipelinedDeepHold is deliberately absent: it follows the
  // Smoothness buffer and stays in the profile file only, as does frameGenLeaderLeadFixed (off until a flight shows a gain), and frameGenHelmetSymbologyOff (#64's A/B).
  const PROFILE_FIELDS = [
    'quadViews','gaze','quadSaccadeLead','quadSaccadeTail','quadGazeStabilize','quadLostGazeEase','quadTurbo','quadViewsLayerDirectory','foveaSource','quadFocusScale','headsetPicture','headsetPictureScale','pimaxPeripheral','pimaxHorizontalFov','pimaxVerticalFov','pimaxVerticalOffset','pimaxHorizontalOffset',
    'quadHeadFocus','quadHeadYawGain','quadHeadPitchGain','quadHeadYawDeadzone','quadHeadPitchDeadzone',
    'quadHideFocusEdge','evenLightsCity','evenLightsStars','evenLightsSun','quadGazeGlideMs','quadEdgeMatch','quadFocusFadeIn','quadKeepHistoryOnSaccade','quadBandMatch','quadBandMatchColor','quadEdgeBlend','quadRoundFocus','quadSharpening','quadPeripheryContrast','quadSharpenTaper',
    'neuralRendering','neuralRuntimePath','neuralModel','keepOtherDxgi','neuralFocusArea','neuralWorkingScale','neuralIntensity','neuralStyle','quadNeuralEdgeFade','neuralBeforeUpscaling',
    'focusDlssPreset','peripheryDlssPreset','dlssImprovements','dlssEdgeRepair','dlssLightMotion','dlssEdgeRepairEffects','dlssEdgeRepairGlass','dlssAutoExposure','dlssEdgeRepairLight','foveatedDlss','foveatedDlssCenterPreset','foveatedDlssPeripheryPreset','foveatedDlssPeripheralScale','foveaWidth','foveaHeight','neuralLocalTone','neuralLocalStructure','neuralSkinStructure','neuralAutomaticMask','neuralUiCorrection','neuralColorStrength',
    'neuralTransferStrength','neuralPaperWhiteScale','neuralBrightnessMatch','neuralDepth','neuralMotionScaleX','neuralMotionScaleY',
    'frameGen','frameGenFactor','frameGenAdaptiveCadence','frameGenFoveated','frameGenPassThrough','frameGenDeepPipeline','frameGenTripleDepthKeep','frameGenParallelEyes','fpsLimit','renderedFpsCap','refreshFromHeadset','headsetRefreshHz','disableDcsVSync',
    'headTurnCompensation','frameGenHelmetSymbols','frameGenHudSymbology','smoothCursor','frameGenSkyOcclusion','frameGenCover','frameGenHudGuard','frameGenEdgeChoice','frameGenMaskBand','nvidiaFlowScale','flowPreset','bidirectionalFlow','showOverlay','diagnosticRecorder','diagnosticFrameRecords','frameGenAsyncArm',
    'cpuBoost','boostDcsPriority','boostMoveVrRuntime','boostMoveBackgroundApps','boostBackgroundApps','boostElevated','freeVram','freeVramApps','freeVramReopen',
    'freeVramForce','frameGenLowMemory','pauseTobiiDesktop','smallDcsWindow','unloadMenuHangar','lowerMonitor','flightDisplayMode',
    'engineOptimizations','engineRecordersEmulatedLists','engineGBufferRecorder','engineModelAllocator','engineShaderTimeCache','engineTaskQueueClock','boostPrefetch','engineShadowRecorder',
    'engineShadowInstancing','engineCostWeights','enginePartitionBoost','engineTextureDedupe','engineEffectBufferSkip','enginePlainCounter','engineFrameHeap',
    'engineStateFilter','engineEmptyItemSkip','engineComputeCull','engineFastShaderPaths','engineBillboardSpread','engineBillboardPack','engineTreeCull','engineAsubGpuGrid','engineBeeps','engineShadowCache','engineWaterSkip','engineIdleEffectSkip','engineCpuOptInflate','engineCpuOptTerrain','engineCpuOptGroundRoutes','engineCpuOptLowPowerPacer','engineCpuOptSoundCull','engineShaderCachePrewarm','engineShaderCompileWorkers','engineTimerRefreshUs','engineDevMode','engineDevPayloadPath','engineDevIniPath','engineDiagnosticHooks',
    'dcs','options','keepDcsLauncher',
    'eyeDistance','eyeDistanceMm','pupilShift','pupilShiftEyeRadiusMm','pupilShiftVirtualImageM','peripheryStability','peripheryStabilityStrength','farDepth','farDepthPreset',
    'depthBoost','ownAircraftTrueDepth','depthBoostMode','depthBoostRealisticMax','depthBoostFarStartM','depthBoostFarFullM','depthBoostMax','depthBoostNearM','depthBoostMinAglM',
    'colorMode','colorGradingOff','panelGamut','colorFixExposureEv','colorFixNightEv','colorFixSaturation','colorFixWarmth','colorFixAdaptBright','colorFixAdaptDark','colorEnhancedExposureEv',
    'colorEnhancedNightEv','colorEnhancedSaturation','colorEnhancedWarmth','colorEnhancedAdaptBright','colorEnhancedAdaptDark','nightVision','nightVisionStrength',
    'glare','glareStrength','nightVisionBlue','nightVisionBlur','nightVisionScotopic','nightVisionPhotopic','glareThresholdEv','glareRadius','glareStreak',
    'gazeDof','gazeDofStrength','gazeDofMaxArcmin','gazeDofSaccadeRelease','gazeDofSettleMs','gazeDofFadeInMs','gazeDofToleranceD','gazeDofFoveaGuardDeg','gazeDofPupilMm',
    'gVision','gVisionStrength','gVisionUseGaze','gVisionRedout','gVisionTolerance','gVisionMode',
    'binauralAudio','headCircumferenceCm','binauralHrtf','binauralLateHeadTracking','cockpitSpace','binauralNearField','cockpitSpaceFamily','cockpitSpaceCanopy','binauralMaxObjects','binauralLevelTrimDb','binauralCpuBudgetPercent','binauralLogVoices',
    'headsetPanel','diagnosticOverlayAtStart','headsetPanelPosition','diagnosticVram','diagnosticOverlayKey','frameGenModeKey','engineToggleKey','neuralToggleKey','pupilShiftToggleKey','farDepthToggleKey',
    'depthBoostToggleKey','colorModeKey','audioToggleKey','keepVectorXrHeadRotation','runtimeManifestPath'];
  // Every group with an Advanced fold (details.advanced, "more-" and the group).
  const ADVANCED_FOLDS = ['engine','boost','helpers','quad','framegen','fgimage','limit','dlss','dlss5','color','night','gvision','dof','depthboost','pupil','audio','dcs'].map(g => 'more-'+g);
  /** The names an Advanced line lists. */
  const foldText = path => $('setting-'+path).closest('details').querySelector(':scope > summary > small').textContent;
  /** Whether that line names exactly the settings of the fold that show. */
  const foldTrue = d => { const names = ui.fields.filter(f => d.contains(f.element) && !f.element.hidden && !f.element.closest('[data-dev][hidden]')).map(f => f.title), text = d.querySelector(':scope > summary > small').textContent; return d.hidden ? !names.length : text === names.length+' more: '+names.join(', '); };
  /** What a group still needs, under its name ('' when nothing). */
  const need = g => { const e = $('group-'+g).querySelector('.group-why'); return e.hidden ? '' : e.textContent; };
  /** Every Advanced line that shows does not name its settings, by id. */
  const foldsWrong = () => [...document.querySelectorAll('details.advanced[id^=more-]')].filter(d => !foldTrue(d)).map(d => d.id);
  /** The tag that says when a setting applies while DCS flies ('' when it shows none). */
  const liveTag = path => $('live-'+path).hidden ? '' : $('live-'+path).textContent;
  /** " (missing: …; extra: …)" between an expected list and the actual one; '' when they hold the same names once each. */
  const listDiff = (expected,actual) => { const missing = expected.filter(x => !actual.includes(x)), extra = actual.filter(x => !expected.includes(x)), twice = actual.filter((x,i) => actual.indexOf(x) !== i);
    return missing.length || extra.length || twice.length || expected.length !== actual.length ? ` (missing: ${missing.join(', ') || 'none'}; extra: ${extra.join(', ') || 'none'}${twice.length ? '; twice: '+twice.join(', ') : ''})` : ''; };
  function edit(path,value) { const f = ui.fields.find(x => x.path === path); if(f.type === 'toggle') f.input.checked = value; else f.input.value = value; f.input.dispatchEvent(new Event(f.type === 'toggle' || f.type === 'select' || f.type === 'hotkey' ? 'change' : 'input',{bubbles:true})); }
  // Bind & Sound, as a pilot uses it: a key given as the profile holds it is chosen from the lists; Save, or Off with 'Off'.
  const openBind = async path => { window.comboEditor.open(ui.fields.find(f => f.path === path)); await until(() => window.comboEditor.devices.length); };
  const chooseKeys = (vk, mods) => { if (!$('comboClear').disabled) $('comboClear').click(); $('comboDevice').value = 'keyboard'; $('comboDevice').dispatchEvent(new Event('change'));
    for (const key of [mods & 1 && 17, mods & 2 && 18, mods & 4 && 16, vk].filter(Boolean)) { $('comboInput').value = 'k'+key; $('comboAddListed').click(); } };
  /** What the dialog says against it ('' when it was saved and closed). */
  const bind = async (path, vk, mods) => { await openBind(path); chooseKeys(vk, mods); $('comboSave').click(); if ($('comboStatus').classList.contains('error')) { const said = $('comboStatus').textContent; $('comboCancel').click(); return said; }
    await until(() => !$('comboDialog').open); return ''; };
  const sleep = ms => new Promise(r => setTimeout(r,ms));
  // An edit is saved after 70 ms here, not 700, so 250 ms after one its save has started; but for the window's close, below.
  ui.draftTest.quick = true;
  // The right panel's checklist, profile name and setup buttons fit without scrolling at the 1320 × 920 verification size.
  const panelFits = () => { const t = document.querySelector('.top'); return t.scrollWidth <= t.clientWidth && $('launch').getBoundingClientRect().right <= document.querySelector('.window-controls').getBoundingClientRect().left; };
  // Waits (at most tries x 20 ms) until test() holds, and returns whether it does: the way to wait for a reply or a render, instead of a fixed sleep.
  const until = async (test, tries = 1500) => { for (let i = 0; i < tries && !test(); i++) await sleep(20); return test(); };
  const waitIdle = async () => { for(let i=0;i<3000 && document.body.classList.contains('busy');i++) await new Promise(r => setTimeout(r,20)); };
  // The command a click or a submit starts, waited for by its own end (the page starts it inside the event, so it is
  // counted before fn returns), not by a fixed sleep; one more turn lets the handler's own lines after it run.
  // command: fn must start one (the smoke stops, saying so, when it does not). settle: it may start one or none.
  const settle = async fn => { fn?.(); await ui.commandDone; await sleep(0); };
  const command = async fn => { await ui.commandDone; const before = ui.commandsStarted; fn(); if (ui.commandsStarted === before) throw new Error('No command started: '+String(fn).replace(/\s+/g,' ').slice(0,160)); await ui.commandDone; await sleep(0); };
  // The right-panel checklist, used exactly as a user would: route switch, then one checkbox per feature.
  // The row on Home of each checklist feature: DLSS 5 has its own, beside DLSS improvements.
  const rowOf = key => key === 'dlss' ? 'dlss5' : key;
  function select(route,features) {
    if (ui.profile.runtime !== route) document.querySelector(`#routeMenu [data-route="${route}"]`).click();
    for (const [key] of ui.FEATURES) { const box = $('featureCheck-'+rowOf(key)); if (box.checked !== Boolean(features[key])) { box.checked = Boolean(features[key]); box.dispatchEvent(new Event('change',{bubbles:true})); } }
  }
  try {
    check('Real WebView2 bridge bootstrap with the features on Home',[...document.querySelectorAll('#featureList input[data-group]')].map(b => b.dataset.group).join() === 'engine,boost,quad,framegen,audio,dlss,color,far,depthboost,stability,rotation,dlss5' && !$('profilePreset'));
    // Updates and What's new, against the host's fixtures (never the network): the settings record an earlier version,
    // so this version's notes open once at start; GitHub's fixture list offers the next patch version.
    { const until = async test => { for (let i = 0; i < 1500 && !test(); i++) await sleep(20); return test(); };
      const notes = $('whatsNewNotes'), next = window.offlineFixture.updateVersion, short = next.split('-')[0];
      // The version's new feature comes first, once: its pictures, and the settings and the notes a click away.
      { const dialog = $('compareDialog'), {group, pictures} = UI.introduction, shown = await until(() => dialog.open), loaded = async () => { const both = [$('compare-off'),$('compare-on')]; await Promise.all(both.map(i => i.decode())); return both.map(i => i.getAttribute('src').split('/').pop()).join(); };
        const picture = path => ['off','on'].map(side => `${UI.settings[path].compare.pictures}-${side}.webp`).join(), buttons = [...$('introPictures').children], first = await loaded(); buttons[1].click(); const second = await loaded();
        check('The first start of a new version presents its new feature, with a picture of each part, before the notes',shown && dialog.classList.contains('introduction') && $('compareTitle').textContent === UI.groups[group].name && $('introLead').textContent && $('introBug').textContent === UI.introduction.bug && !$('whatsNewDialog').open
          && buttons.map(b => b.textContent).join() === pictures.map(p => p[0]).join() && first === picture(pictures[0][1]) && second === picture(pictures[1][1]) && buttons.map(b => b.getAttribute('aria-pressed')).join() === 'false,true',[shown,first,second].join(' | '));
        const start = page; $('introSettings').click(); const there = !dialog.open && !$('group-'+group).closest('[hidden]'), released = await until(() => !$('compare-off').getAttribute('src')); ui.navigate(start);
        check('Open settings goes to the new feature\'s settings, and its pictures are let go',there && released,[there,released].join());
        openIntroduction(); $('introAlsoOpen').click(); const other = !dialog.open && !$('group-'+UI.introduction.also.group).closest('[hidden]'), named = $('introAlsoName').textContent === UI.groups[UI.introduction.also.group].name; ui.navigate(start);
        check('The second new feature is named below the first, and its button goes to its settings',other && named && !$('introAlso').hidden,[other,named].join());
        $('introNotes').click(); }
      check("What's new opens at the first start of a new version with only this version's notes, as text",await until(() => $('whatsNewDialog').open)
        && [...notes.querySelectorAll('h3.note-section')].map(h => h.textContent).join(', ') === 'Added, Fixed'
        && notes.querySelectorAll(':scope > ul').length === 2 && notes.querySelector('li b')?.textContent === 'Fixture notes' && notes.textContent.includes('<b>not markup</b>') && !notes.querySelector('b b, script, img') && notes.querySelectorAll('li').length === 2 && !notes.textContent.includes('Older notes'));
      $('whatsNewClose').click();
      check("What's new shows once per version, and so does the new feature",await (async () => { const r = await ui.request('whatsNew',{startup:true, feature:UI.introduction.id}); return !$('whatsNewDialog').open && !$('compareDialog').open && !r.show && !r.introduce; })());
      { const box = document.createElement('div'); box.append(ui.notesFragment('**Presets.** A new **Presets** page, kept in `presets`.\n\n**Loose bold** stays in its sentence.\n\n**Fixes:**\n- One <b>fix</b>\n- Two'));
        const item = box.querySelector('.note-item');
        check("What's new lays the notes out: an entry with its title, a Fixes section, code as code, nothing as markup",box.querySelectorAll('.note-item').length === 1 && item.querySelector('.note-title').textContent === 'Presets'
          && item.querySelector('p').textContent === 'A new Presets page, kept in presets.' && item.querySelector('p code').textContent === 'presets' && box.querySelector('h3.note-section').textContent === 'Fixes'
          && box.querySelectorAll('li').length === 2 && box.querySelector('li').textContent === 'One <b>fix</b>' && !box.querySelector('li b') && [...box.children].some(e => e.tagName === 'P' && e.querySelector('b')?.textContent === 'Loose bold')); }
      check('Ko-fi is one quiet click away in Help & support and What\'s new; the rail\'s Support opens a menu of the links links.json sets',$('railSupport').getAttribute('aria-haspopup') === 'menu' && !$('railSupport').hasAttribute('data-support') && $('supportCardOpen').closest('#page-help') && $('supportCardOpen').textContent.trim() === 'Ko-fi'
        && $('whatsNewDialog').querySelector('[data-support]').textContent.includes('Ko-fi') && document.querySelectorAll('[data-support]').length === 2);
      { const asked = [], before = page; let answer; for (const p of Object.keys(UI.manual)) { ui.navigate(p); if (page === p) asked.push([p, (answer = await ui.request('manual',{section:UI.manual[p]})).page]); }
        ui.navigate(before); const cover = (await ui.request('manual')).page, mark = $('pageManual').getBoundingClientRect(), title = $('pageTitle').getBoundingClientRect();
        check('Every page has a ? next to its title that opens the user manual at its section',asked.length > 12 && asked.every(([,n]) => n > 1) && cover === 1 && mark.left >= title.right && mark.width >= 20,JSON.stringify(asked)); }
      { $('railSupport').click(); const menu = $('supportMenu'), shown = [...menu.querySelectorAll('[data-link]')].filter(b => !b.hidden).map(b => b.dataset.link).join(',');
        const open = !menu.hidden && $('railSupport').getAttribute('aria-expanded') === 'true', inView = (r => r.top >= 0 && r.bottom <= innerHeight && r.left >= 0 && r.right <= innerWidth)(menu.getBoundingClientRect());
        document.body.dispatchEvent(new PointerEvent('pointerdown',{bubbles:true})); check('The Support menu lists Patreon first, then Ko-fi, YouTube and GitHub, in the window, says where links open, and closes with a click elsewhere',open && inView && shown === 'patreon,kofi,youtube,github' && menu.querySelector('[data-link]').dataset.link === 'patreon' && menu.textContent.includes('Links open in your browser.') && menu.hidden && !/early access|preview/i.test(menu.textContent)); }
      { const links = await ui.request('supportLinks'); let refused = '';
        try { await ui.request('supportLink',{key:'kofi'}); } catch (e) { refused = e.message; }
        let unknown = ''; try { await ui.request('supportLink',{key:'https://example.com'}); } catch (e) { unknown = e.message; }
        check('The page learns only which links are set, never an address, and a link opens only from links.json',links.urls.patreon === true && links.urls.kofi === true && !JSON.stringify(links).includes('https:') && links.video.thumbnail === 'video-thumb.svg' && refused.includes('offline') && unknown === 'This link is not set in this version.'); }
      { // The shipped links.json leaves Patreon, YouTube and the video empty until those pages exist (the bridge then sends
        // only the set keys and no video, as here): the page hides each of them, nothing points at an unset link.
        const saved = ui.homeLinks, prompt = ui.supportPrompt;
        ui.homeLinks = {urls:{kofi:true, github:true, manual:true, releases:true}, video:null, tips:['Ctrl+K finds any setting.']}; ui.supportPrompt = true; ui.renderSupportMenu();
        const menu = [...$('supportMenu').querySelectorAll('[data-link]')].filter(b => !b.hidden).map(b => b.dataset.link).join(','), side = $('homeSide').querySelectorAll('[data-link]');
        const unsetShown = [...side].filter(b => ['patreon','youtube','video'].includes(b.dataset.link)).length, kofiShown = !$('supportBanner').hidden && $('supportOpen').textContent === 'Ko-fi';
        const videoCard = document.getElementById('homeCard-video');
        ui.homeLinks = saved; ui.supportPrompt = prompt; ui.renderSupportMenu();
        check('Links links.json leaves empty (Patreon, YouTube, the video) are hidden: the Support menu shows Ko-fi and GitHub only, Home has no video card and no Patreon button',
          menu === 'kofi,github' && unsetShown === 0 && kofiShown && !videoCard && !$('supportMenu').querySelector('hr').hidden); }
      $('appVersionButton').click(); check("The rail's version number opens What's new again",await until(() => $('whatsNewDialog').open) && $('whatsNewTitle').textContent.includes(ui.state.version.split('-')[0]));
      $('whatsNewClose').click();
      check('An available update shows a banner on Home and a dot on the version',await until(() => !$('updateBanner').hidden) && $('updateBannerText').textContent === `DCS Control ${short} is available`
        && !$('railUpdate').hidden && ui.updates.update.version === next && ui.updates.update.canInstall && $('updateAuto').checked);
      check('Drafts, malformed tags and older releases are never offered',!ui.updates.update.version.startsWith('99.') && $('updateCheckStatus').textContent.includes(short));
      $('updateNotesOpen').click(); const box = $('updateNotes');
      check("The update's release notes are escaped text with paragraphs and bullets",$('updateDialog').open && !box.querySelector('img, script') && window.notesInjected === undefined
        && box.textContent.includes('<img src=x') && box.querySelector('b')?.textContent === 'Hostile notes check' && box.querySelectorAll('li').length === 3 && box.querySelector('li ul li')
        && box.textContent.includes('First bullet with code') && box.textContent.includes('A link in a paragraph') && !box.textContent.includes('example.invalid'));
      check('An unzipped copy says where the update installs and that this folder can be deleted',!ui.updates.portable || (!$('updatePortable').hidden && $('updatePortable').textContent.includes('can delete')));
      await ui.installUpdate();
      check('A download whose signature does not match is refused',$('updateStatus').textContent.includes('signature does not match') && $('updateStatus').classList.contains('error') && !$('updateInstall').disabled);
      await ui.installUpdate();
      check('A verified download hands over to the setup (offline: not started)',$('updateStatus').textContent.includes("signature was verified") && !$('updateStatus').classList.contains('error') && !$('updateProgressRow').hidden);
      $('updateLater').click();
      $('updateAuto').click();
      check('Turning the update check off is saved and hides the banner',await until(() => ui.updates && !ui.updates.enabled) && $('updateBanner').hidden && $('railUpdate').hidden && !(await ui.request('updateStatus')).enabled);
      $('updateAuto').click(); await until(() => ui.updates.enabled);
      await ui.checkUpdates(true);
      check('Check now finds the update again with the check back on',ui.updates.enabled && !$('updateBanner').hidden && $('updateAuto').checked);
      $('updateHide').click(); check('The banner can be hidden until the next start',$('updateBanner').hidden && !$('railUpdate').hidden);
      // Go back, against the same fixtures. The host is not an installation: the test says which version it "replaced"
      // (updateStatus simulatePrevious), and the fixture release list carries that version's signed setup.
      { const button = $('rollbackButton'), text = $('rollbackText');
        const replaced = async previous => { ui.updates = await ui.request('updateStatus',{simulatePrevious:previous}); ui.renderUpdates(); };
        await replaced(ui.state.version);
        check('Go back is off and says why when this already is the earlier version',$('updatesCard').contains(button) && button.disabled && !ui.updates.rollback.available && text.textContent.includes('already went back'));
        await replaced('previous'); const back = ui.updates.rollback;
        check('Go back names the version this installation replaced',back.available && !button.disabled && back.version !== ui.state.version && Boolean(back.short) && button.textContent === `Go back to ${back.short}` && text.textContent.includes('put back'));
        button.click();
        check('Go back asks once, in place, and says in a sentence what happens to DCS and to the settings',button.textContent === `Go back to ${back.short}? Click again` && text.textContent.includes('DCS goes back to stock') && text.textContent.includes('Settings changed since stay with this version. Presets made since come back when you update again'));
        document.body.click();
        check('A click anywhere else takes the question back',button.textContent === `Go back to ${back.short}` && !text.textContent.includes('made since'));
        await ui.request('dcsStatus',{simulate:true}); button.click(); button.click();
        check('Go back is refused while DCS runs',await until(() => text.classList.contains('error') && !ui.updates.rollingBack) && text.textContent.includes('Close DCS'));
        await waitIdle(); await ui.request('dcsStatus',{simulate:false}); ui.state.dcsRunning = false; ui.refreshWorkflow();
        const draftBefore = JSON.stringify(ui.draft().profile), seenBefore = (await ui.request('whatsNew',{startup:true})).show;
        // Cancelled first: the full run after it ends with its fixture download removed, as the verification expects.
        button.click(); button.click(); await ui.request('updateCancel');
        await until(() => (text.textContent.includes('was not started') || text.classList.contains('error')) && !ui.updates.rollingBack);
        // The page refreshes after a refusal and Go back is off while that runs: the refresh ends first.
        await sleep(20); await waitIdle();
        { const cancelled = text.classList.contains('error') && text.textContent.includes('cancelled. Nothing changed.')
            && JSON.stringify(ui.draft().profile) === draftBefore && button.textContent === `Go back to ${back.short}` && !button.disabled;
          check('Cancel right after Go back stops it before anything changes'+(cancelled ? '' : ' ['+text.textContent+']'),cancelled); }
        await waitIdle();
        button.click(); button.click();
        await until(() => (text.textContent.includes('was not started') || text.classList.contains('error')) && !ui.updates.rollingBack);
        check("Go back verifies the earlier version's signed setup and switches the settings (offline: put back, setup not started)"+(text.classList.contains('error') ? ' ['+text.textContent+']' : ''),text.textContent.includes('was not started')
          && text.textContent.includes(back.short) && !text.classList.contains('error') && !ui.updates.installing && !button.disabled);
        check('After the offline run the draft and What\'s new are as before',JSON.stringify(ui.draft().profile) === draftBefore && !seenBefore && !(await ui.request('whatsNew',{startup:true})).show);
        // Cancel: honoured until DCS is put back to stock, and the button says so from then on.
        check('The update status says whether a run can still be cancelled',ui.updates.cancellable === false);
        { const idle = ui.updates;
          ui.updates = {...idle, installing:true, rollingBack:true, cancellable:true}; ui.renderUpdates();
          const early = button.textContent === 'Cancel' && !button.disabled;
          ui.updates = {...idle, installing:true, rollingBack:true, cancellable:false}; ui.renderUpdates();
          check('Go back shows Cancel only while a click still stops it, then a disabled "Going back…"',early && button.textContent === 'Going back…' && button.disabled);
          ui.updates = idle; ui.renderUpdates(); }
        await replaced(''); button.click(); document.body.click();
        check('With nothing on record, Go back looks the previous release up when asked',ui.updates.rollback.available && ui.updates.rollback.version === null && button.textContent === 'Go back to the previous version' && !button.disabled
          && text.textContent.includes('put back')); } }
    check('One primary action: Launch DCS; Launch in 2D, Apply only, the file list and Back to stock DCS are in the menu beside it',!$('preview') && $('launch').classList.contains('launch') && ['launch2d','apply','reviewPlan','openRecovery','endDcs'].every(id => $('launchMenu').contains($(id)) && $(id).getAttribute('role') === 'menuitem') && $('launchMenu').hidden
      && ['launch2d','apply','reviewPlan','openRecovery'].map(id => $(id).querySelector('b').textContent).join() === 'Launch in 2D,Apply only,Files Launch DCS writes,Back to stock DCS');
    { const diff = listDiff(PROFILE_FIELDS,ui.fields.map(f => f.path));
      check('All editable profile controls available'+diff,!diff && document.querySelectorAll('#routeMenu [data-route]').length === 8); }
    check('Quality presets, self-reported limiters and the unused Sboys folder are gone',!$('tuningPreset') && !$('undoTune') && !$('tuningDialog') && !$('budgets') && !['externalLimiter','externalLimiterFps','runtimeReprojection','sboysDriverDirectory'].some(p => ui.fields.some(f => f.path === p)));
    const folds = [...document.querySelectorAll('details.advanced')], foldDiff = listDiff(ADVANCED_FOLDS,folds.map(d => d.id));
    check('Background preparation sits in the Frame generation Advanced fold with the pacing settings and the per-frame records; the deep hold has no control',$('setting-frameGenAsyncArm').closest('details') === $('more-framegen') && ['frameGenDeepPipeline','showOverlay','diagnosticFrameRecords'].every(p => $('setting-'+p).closest('details') === $('more-framegen')) && !$('setting-frameGenPipelinedDeepHold') && ui.fields.find(f => f.path === 'frameGenAsyncArm').page === 'framegen');
    check('Rarely changed settings start folded away'+foldDiff,!foldDiff && folds.every(d => !d.open) &&$('setting-quadViewsLayerDirectory').closest('details') && $('setting-runtimeManifestPath').closest('details') && $('setting-neuralLocalTone').closest('details') && $('setting-diagnosticRecorder').closest('details') && $('setting-engineTimerRefreshUs').closest('details') && $('setting-colorFixWarmth').closest('details') && $('setting-gazeDofSettleMs').closest('details') && !$('setting-colorMode').closest('details'));
    // Turbo (GitHub #66) is for every pilot: shown without developerOptions, usable with frame generation off, greyed out
    // with its reason while frame generation is on.
    { const was = {qv:ui.profile.quadViews, dir:ui.profile.quadViewsLayerDirectory, fg:ui.profile.frameGen, dev:ui.profile.developerOptions}, state = () => [!$('setting-quadTurbo').hidden, !$('input-quadTurbo').disabled, $('why-quadTurbo').hidden ? '' : $('why-quadTurbo').textContent];
      delete ui.profile.developerOptions; Object.assign(ui.profile,{quadViewsLayerDirectory:null,frameGen:'Off'}); edit('quadViews','QuadViewsFoveated'); const [offShown, offUsable] = state();
      ui.profile.frameGen = 'Nvidia'; ui.invalidate(); const [onShown, onUsable, onWhy] = state();
      Object.assign(ui.profile,{quadViewsLayerDirectory:was.dir,frameGen:was.fg}); if (was.dev !== undefined) ui.profile.developerOptions = was.dev; edit('quadViews',was.qv);
      check('Turbo mode shows without Developer options: usable with frame generation off, greyed out with its reason while it is on',offShown && offUsable && onShown && !onUsable && onWhy === 'Not with frame generation. Go there'); }
    // Developer options (VrProfile.DeveloperOptions, set by hand in the profile): without it the Alternative provider,
    // DLSS 5's depth and motion guides, the Engine page's Developer options and the prefetch fix's Observe are hidden.
    { const shown = () => [!$('setting-quadViewsLayerDirectory').hidden, !$('setting-neuralDepth').hidden,
        !$('setting-engineDevMode').hidden, !$('seg-boostPrefetch').querySelector('[data-value="Observe"]').hidden];
      const off = shown(); ui.profile.developerOptions = true; ui.invalidate(); const on = shown(); delete ui.profile.developerOptions; ui.invalidate(); const back = shown();
      check('Developer-only settings are hidden without developerOptions and shown with it',off.every(x => !x) && on.every(x => x) && back.every(x => !x)
        && [...$('seg-boostPrefetch').querySelectorAll('button')].filter(b => !b.hidden).map(b => b.dataset.value).join() === 'Off,Skip'); }
    // Generate both eyes in parallel (REVIEW_R7 #8): Developer options only while off; shown whenever it is on, so a
    // profile that still has it on can turn it off.
    { const was = {par:ui.profile.frameGenParallelEyes, dev:ui.profile.developerOptions}, shown = () => !$('setting-frameGenParallelEyes').hidden;
      delete ui.profile.developerOptions; ui.profile.frameGenParallelEyes = false; ui.invalidate(); const offHidden = !shown();
      ui.profile.frameGenParallelEyes = true; ui.invalidate(); const onShown = shown();
      ui.profile.developerOptions = true; ui.profile.frameGenParallelEyes = false; ui.invalidate(); const devShown = shown();
      ui.profile.frameGenParallelEyes = was.par; if (was.dev === undefined) delete ui.profile.developerOptions; else ui.profile.developerOptions = was.dev; ui.invalidate();
      check('Generate both eyes in parallel: hidden when off without Developer options, shown when on or with them',offHidden && onShown && devShown); }
    // The frame generation Fine-tune fold: Developer options only (data-dev), with NVIDIA; hidden with FidelityFX (data-hide).
    { const keep = ['frameGen','developerOptions','engineOptimizations','desktop','dlssImprovements','dlssEdgeRepair'], was = Object.fromEntries(keep.map(k => [k, ui.profile[k]]));
      const FINE = ['frameGenSkyOcclusion','frameGenCover','frameGenHudGuard','frameGenEdgeChoice','frameGenMaskBand'], fold = () => !$('dev-fgimage').hidden && FINE.every(k => !$('setting-'+k).hidden), set = (k, v) => { if (v === undefined) delete ui.profile[k]; else ui.profile[k] = v; };
      Object.assign(ui.profile,{frameGen:'Nvidia',engineOptimizations:true,desktop:false,dlssImprovements:false,dlssEdgeRepair:true}); delete ui.profile.developerOptions; ui.invalidate(); const pilotOff = fold();
      ui.profile.dlssImprovements = true; ui.invalidate(); const pilotEdge = fold();
      ui.profile.dlssEdgeRepair = false; ui.invalidate(); const pilotNoEdge = fold();
      ui.profile.dlssEdgeRepair = true; ui.profile.developerOptions = true; ui.invalidate(); const dev = fold();
      ui.profile.frameGen = 'FidelityFx'; ui.invalidate(); const fidelity = fold();
      keep.forEach(k => set(k, was[k])); ui.invalidate();
      check('Frame generation Fine-tune: never shown to pilots, shown to developers with NVIDIA, hidden with FidelityFX',!pilotOff && !pilotEdge && !pilotNoEdge && dev && !fidelity
        && !$('dev-fgimage').querySelector('.tag')); }
    // Pimax Play's page exactly as Pimax Play shows it (labels, order, rounding), from the fixture's Quick 33 % or Fine 33/10 · 33/33.
    const fineFixture = window.offlineFixture.pimaxMode === 'Fine', pimaxShows = () => ui.state.pimax.controls.map(x => x.label+' '+x.value).join(', ');
    const expectedControls = fineFixture
      ? 'Center Resolution 113%, Peripheral Resolution 20%, Top → Center 33%, Bottom → Center 33%, L-Eye Left → Center 33%, L-Eye Right → Center 10%, R-Eye Left → Center 10%, R-Eye Right → Center 33%, Transition Mode Alpha, Transition Range 5%, Alpha 50%'
      : 'Center Resolution 113%, Peripheral Resolution 20%, Horizontal FOV 33%, Vertical FOV 33%, Vertical Offset 0, Transition Mode Alpha';
    // 33/10 · 33/33 puts the focus 0.23 of half the view toward the nose of Pimax's centre, 0.172 of ours; Quick with Vertical Offset 0 keeps it centred.
    check('Pimax Play\'s focus position is read',(ui.state.pimax.converted.sideOffset || 0) === (fineFixture ? -.172 : 0) && !ui.state.pimax.converted.verticalOffset && (ui.state.pimax.converted.rightSideOffset ?? null) === null,JSON.stringify(ui.state.pimax.converted));
    const expectedShort = fineFixture ? 'Fine 33/10 · 33/33 · 113% · 20%' : 'Quick 33% × 33% · 113% · 20%', focusW = fineFixture ? .57 : .33, focusH = fineFixture ? .34 : .33;
    check('Pimax Play values are shown exactly as Pimax Play shows them ('+window.offlineFixture.pimaxMode+')',ui.state.pimax.found && ui.state.pimax.mode === window.offlineFixture.pimaxMode && pimaxShows() === expectedControls && ui.state.pimax.short === expectedShort && !ui.state.pimax.mismatch);
    check('Pimax Play '+expectedShort+' converts to its focus size at 1.125x',Math.abs(ui.state.pimax.converted.width - focusW) < 1e-6 && Math.abs(ui.state.pimax.converted.height - focusH) < 1e-6 && ui.state.pimax.converted.focusScale === 1.125 && Math.abs(ui.state.pimax.converted.peripheralScale - .198062) < 1e-6);
    check('The focus size in pixels is that share of 5424 x 5356 at 1.125x',ui.state.pimax.eyeResolution?.width === 5424 && ui.state.pimax.eyeResolution.focusWidth === (fineFixture ? 3478 : 2014) && ui.state.pimax.eyeResolution.focusHeight === (fineFixture ? 2048 : 1988));
    { const before = ui.profile.runtime; edit('quadViews','PimaxNative'); document.querySelector('#routeMenu [data-route="SboysSteamVr"]').click(); check('Switching to Sboys replaces Pimax native Quad Views',ui.profile.runtime === 'SboysSteamVr' && ui.profile.quadViews === 'QuadViewsFoveated');
      check('The Sboys driver card shows on the Sboys route',!$('sboysCard').hidden); document.querySelector('#routeMenu [data-route="Pimax"]').click(); check('The Sboys driver card is hidden on the Pimax route',$('sboysCard').hidden); document.querySelector(`#routeMenu [data-route="${before}"]`).click(); }
    { const inventory = ui.state.inventory; check('No other-runtime line with Pimax\'s or SteamVR\'s runtime',$('otherRuntime').hidden || Boolean(inventory?.otherOpenXrRuntime));
      ui.state.inventory = {...inventory,otherOpenXrRuntime:'Varjo'}; ui.invalidate();
      check('Another headset\'s OpenXR runtime gets one plain line on the DCS & headset page',!$('otherRuntime').hidden && $('otherRuntime').textContent === 'Your OpenXR runtime is Varjo. Engine Optimizations and CPU Boost work with it; the VR features need Pimax Play, SteamVR, Virtual Desktop, Meta Horizon Link or PICO Connect.');
      ui.state.inventory = {...inventory,otherOpenXrRuntime:'Virtual Desktop (VDXR)'}; { const runtime = ui.profile.runtime; ui.profile.runtime = 'VirtualDesktop'; ui.invalidate();
        check('No other-runtime line on the Quest 3 VD route, which runs on VDXR',$('otherRuntime').hidden); ui.profile.runtime = runtime; }
      ui.state.inventory = inventory; ui.invalidate(); check('and it goes when the runtime is Pimax\'s again',$('otherRuntime').hidden === !inventory?.otherOpenXrRuntime); }
    { const keys = ['runtime','quadViews','gaze','foveaSource','foveaWidth','foveaHeight','peripheralScale','quadFocusScale','quadEdgeBlend','headsetRefreshHz','neuralRendering','foveatedDlss','frameGen','frameGenFoveated'], before = Object.fromEntries(keys.map(k => [k,ui.profile[k]]));
      edit('quadViews','PimaxNative'); ui.profile.headsetRefreshHz = 144; const preVd = Object.fromEntries(['gaze','foveaSource','foveaWidth','foveaHeight','peripheralScale','quadFocusScale','quadEdgeBlend'].map(k => [k,ui.profile[k]])); document.querySelector('#routeMenu [data-route="VirtualDesktop"]').click(); const p = ui.profile;
      check('Quest 3 VD snaps 144 Hz to 120 and its slider stops at 120',p.headsetRefreshHz === 120 && $('range-headsetRefreshHz').max === '120' && $('range-headsetRefreshHz').min === '72');
      { const range = $('range-headsetRefreshHz'); range.value = 100; range.dispatchEvent(new Event('input',{bubbles:true}));
        check('Quest 3 VD: the refresh slider snaps to a Quest 3 rate (100 to 90)',ui.profile.headsetRefreshHz === 90 && range.value === '90');
        edit('headsetRefreshHz','100'); check('and a typed 100 Hz is refused',ui.profile.headsetRefreshHz === 90 && $('setting-headsetRefreshHz').classList.contains('invalid'));
        edit('headsetRefreshHz','120'); check('while 120 Hz is taken',ui.profile.headsetRefreshHz === 120 && !$('setting-headsetRefreshHz').classList.contains('invalid')); }
      check('Quest 3 VD hides the eye-tracking options (focus movement toggles, Eye-focus blur, G vision\'s Follow my eyes)',['quadSaccadeLead','quadSaccadeTail','quadGazeStabilize','quadLostGazeEase','gazeDof','gVisionUseGaze'].every(k => $('setting-'+k).hidden));
      edit('frameGen','Nvidia'); check('Quest 3 VD offers Foveated frame generation with NVIDIA frame generation and bundled Quad Views',!$('input-frameGenFoveated').disabled);
      check('Quest 3 VD greys out Pupil shift and Depth boost',$('input-pupilShift').disabled && $('input-depthBoost').disabled);
      edit('neuralRendering',true); check('Quest 3 VD leaves DLSS 5 available, as on the other routes',ui.profile.neuralRendering && !$('input-neuralRendering').disabled && !$('featureCheck-dlss5').disabled);
      check('Switching to Virtual Desktop loads the Quest 3 focus values with a fixed focus',p.runtime === 'VirtualDesktop' && p.quadViews === 'QuadViewsFoveated' && p.gaze === 'Fixed' && p.foveaSource === 'Profile' && p.foveaWidth === .55 && p.foveaHeight === .75 && p.peripheralScale === .4 && p.quadFocusScale === 1);
      check('Virtual Desktop hides eye tracking, the Pimax Play source and the Sboys card',$('setting-gaze').hidden && $('setting-foveaSource').hidden && $('setting-refreshFromHeadset').hidden && $('sboysCard').hidden && p.name.startsWith('Quest 3 VD · '));
      edit('quadHeadFocus',true);
      check('Head angle under Advanced enables both axes', [...document.querySelectorAll('.rows-head')].some(h => h.textContent === 'Head angle' && !h.hidden) && $('more-quad').contains($('setting-quadHeadFocus')) && !$('setting-quadHeadFocus').hidden && !$('setting-quadHeadYawGain').hidden && !$('setting-quadHeadPitchDeadzone').hidden);
      check('The preview says a head-angle focus follows the head',$('coverageGaze').textContent === 'Follows your head');
      edit('quadHeadFocus',false);
      document.querySelector('#routeMenu [data-route="QuestPro"]').click(); { const q = ui.profile, shown = ['gaze','quadSaccadeLead','quadGazeStabilize','quadLostGazeEase','gazeDof','gVisionUseGaze'].filter(k => $('setting-'+k).hidden);
        check('Quest Pro is Virtual Desktop with eye tracking: its focus values, 90 Hz at most and the eye-tracking options shown'+(shown.length ? ' (hidden: '+shown.join(', ')+')' : ''),q.runtime === 'VirtualDesktop' && q.questPro === true && q.gaze === 'EyeTracked' && q.foveaSource === 'Profile' && q.foveaWidth === .5 && q.foveaHeight === .5 && q.headsetRefreshHz === 90 && $('range-headsetRefreshHz').max === '90' && !shown.length && $('setting-foveaSource').hidden && !$('input-pupilShift').disabled && !$('input-depthBoost').disabled && $('routeName').textContent === 'Meta Quest Pro' && q.name.startsWith('Quest Pro VD · '));
        edit('gaze','Fixed'); check('and a fixed focus can be chosen on it',ui.profile.gaze === 'Fixed' && ui.profile.questPro === true);
        check('Head angle is hidden on Quest Pro', $('setting-quadHeadFocus').hidden); }
      document.querySelector('#routeMenu [data-route="VirtualDesktop"]').click(); check('Back to the Quest 3: a fixed focus again, no eye tracking',ui.profile.questPro === false && ui.profile.gaze === 'Fixed' && ui.profile.foveaWidth === .55 && $('setting-gaze').hidden && $('input-pupilShift').disabled);
      // The three newest routes: marks on Virtual Desktop's and on Sboys' runtime, with one small tag in the menu and nowhere else.
      for (const [id,name,own,mark,software] of [['MetaLink','Meta Quest (Link)','VirtualDesktop','metaLink','Quest Link'],['SteamVr','SteamVR headset','SboysSteamVr','steamVrHeadset','SteamVR'],['Pico','PICO Connect','SboysSteamVr','picoConnect','PICO']]) {
        document.querySelector(`#routeMenu [data-route="${id}"]`).click(); const q = ui.profile;
        check(name+': its runtime and mark, a fixed focus of its own, nothing of Pimax or Sboys',q.runtime === own && q[mark] === true && q.questPro === false && q[mark === 'metaLink' ? 'steamVrHeadset' : 'metaLink'] === false && q.gaze === 'Fixed' && q.foveaSource === 'Profile' && q.foveaWidth === .55 && q.peripheralScale === .4 && $('setting-foveaSource').hidden && $('sboysCard').hidden && $('routeName').textContent === name && q.name.startsWith(software+' · '),q.name);
        check(name+': the tag is in the menu only',$('routeMenu').querySelector(`[data-route="${id}"] .tag`)?.textContent === 'Experimental' && $('routeMenu').querySelectorAll('.tag').length === 3);
        edit('gaze','EyeTracked'); check(name+': Eye tracked can be chosen, and its options show',ui.profile.gaze === 'EyeTracked' && !$('setting-gaze').hidden && !$('setting-quadSaccadeLead').hidden && !$('input-pupilShift').disabled && $('setting-quadHeadFocus').hidden);
        edit('gaze','Fixed'); check(name+': the fixed focus can follow the head',!$('setting-quadHeadFocus').hidden); }
      // Every change of headset is one line named Headset, and its Put back gives that headset again (the marks are left out of profile.json when off).
      { const routes = ui.HEADSETS.map(h => h[0]), at = {}, wrong = [];
        for (const id of routes) { document.querySelector(`#routeMenu [data-route="${id}"]`).click(); at[id] = JSON.parse(JSON.stringify(ui.profile)); for (const mark of ['questPro','steamVrHeadset','picoConnect','metaLink']) if (!at[id][mark]) delete at[id][mark]; }
        const idOf = p => p.desktop ? 'Desktop' : ui.headsetOf(p);
        for (const a of routes) for (const b of routes) { if (a === b) continue;
          const lines = ui.changesBetween(at[a],at[b]), route = lines.filter(c => c.key === 'route'), back = {...at[b]}; (route[0]?.props ?? []).forEach(k => { if (at[a][k] === undefined) delete back[k]; else back[k] = at[a][k]; });
          if (route.length !== 1 || route[0].name !== 'Headset' || lines.some(c => ['questPro','steamVrHeadset','picoConnect','metaLink'].includes(c.key)) || idOf(back) !== a) wrong.push(a+' to '+b); }
        check('Every change of headset is one line named Headset, and Put back gives that headset',routes.length === 8 && !wrong.length,wrong.join(', '));
        document.querySelector('#routeMenu [data-route="VirtualDesktop"]').click(); }
      document.querySelector('#routeMenu [data-route="Pimax"]').click(); check('The marks go with their route',ui.profile.metaLink === false && ui.profile.steamVrHeadset === false && ui.profile.picoConnect === false); check('Leaving Virtual Desktop gives back the focus, focus movement and refresh rate the profile had before it',Object.entries(preVd).every(([k,v]) => ui.profile[k] === v) && ui.profile.headsetRefreshHz === 144 && !$('setting-gaze').hidden);
      { const sboys = ui.withFeatures({...ui.profile, runtime:'VirtualDesktop', gaze:'Fixed', foveaSource:'Profile'}, {route:'SboysSteamVr', features:ui.featureState(ui.profile)});
        check('A profile that started on Virtual Desktop keeps its fixed focus on Sboys (no Pimax eye tracking forced) and follows Pimax Play',sboys.runtime === 'SboysSteamVr' && sboys.gaze === 'Fixed' && sboys.foveaSource === 'PimaxPlay'); }
      document.querySelector(`#routeMenu [data-route="${before.runtime}"]`).click(); Object.assign(ui.profile,before); ui.invalidate(); ui.showProfile(); }
    { const before = {runtime:ui.profile.runtime,quadViews:ui.profile.quadViews,frameGen:ui.profile.frameGen,neural:ui.profile.neuralRendering};
      document.querySelector('#routeMenu [data-route="Desktop"]').click();
      ui.navigate('framegen'); const vrPageOpened = page === 'framegen'; ui.navigate('home');
      check('Optimizations only keeps the VR settings for later, hides their rows and pages and never opens them',!vrPageOpened && ui.profile.desktop === true && ui.profile.quadViews === before.quadViews && ui.profile.frameGen === before.frameGen && $('feature-quad').hidden && $('feature-dlss5').hidden && $('feature-framegen').hidden && !$('feature-boost').hidden && [...document.querySelectorAll('#featureList .feature:not([hidden])')].map(r => r.id.replace('feature-','')).join() === 'engine,boost,audio,dlss' && ['tab-quad','tab-framegen','tab-dlss5','tab-fsr','nav-vision','nav-depth'].every(id => $(id).hidden) && ['tab-dlss','tab-engine','nav-picture','nav-sound'].every(id => !$(id).hidden) && !$('homeOutput') && ui.profile.name === 'Optimizations only' && ui.profile.id === 'desktop-optimizations');
      // 0.7.4: DLSS improvements work on a monitor, with or without Engine Optimizations: the DLSS page stays with them alone.
      { ui.navigate('dlss'); const dlssShown = page === 'dlss' && !$('tab-dlss').hidden;
        const vrHidden = ['group-dlss5','group-fsr','group-quad','group-framegen'].every(id => $(id).hidden);
        const eo = ui.profile.engineOptimizations; edit('engineOptimizations',false);
        const usable = !$('setting-dlssImprovements').hidden && !$('input-dlssImprovements').disabled, presetsHidden = $('setting-focusDlssPreset').hidden && $('setting-peripheryDlssPreset').hidden;
        edit('engineOptimizations',eo); ui.navigate('home');
        check('Optimizations only keeps the DLSS page with DLSS improvements alone, usable without Engine Optimizations; the VR cards and the presets are hidden',dlssShown && vrHidden && usable && presetsHidden); }
      { const title = $('pageTitle').textContent, runs = ui.runsWith(ui.profile), vrOn = ui.featureState(ui.profile);
        check('With Optimizations only, what runs names only what runs on a monitor, and Home\'s status title does not repeat it',(vrOn.quad || vrOn.framegen || vrOn.dlss) && runs.startsWith('Optimizations only · ') && !/Quad Views|DLSS 5|Foveated|Frame generation/.test(runs) && !title.includes('Optimizations only')); }
      { const found = query => { $('searchInput').value = query; $('searchInput').dispatchEvent(new Event('input')); return [...$('searchResults').querySelectorAll('b')].map(b => b.textContent); };
        $('searchOpen').click();
        const panel = found('headset panel'), keys = found('in-flight keys'), focus = found('not applied'), helpers = found('small dcs window');
        $('searchDialog').close();
        check('With Optimizations only search leaves out hidden settings and cards: the headset panel, its key, DLSS 5 on the focus area and the VR helpers',!panel.includes('Headset panel (OSD)') && !panel.includes('Headset panel') && keys.includes('In-flight keys') && !focus.includes('DLSS 5 not applied') && !helpers.length); }
      ui.navigate('osd');
      check('With Optimizations only the Keys and panel page shows the keys alone',page === 'keys' && $('tab-panel').hidden && !$('panel-keys').hidden && $('panel-panel').hidden);
      ui.navigate('home');
      document.querySelector(`#routeMenu [data-route="${before.runtime}"]`).click();
      check('Pimax or Sboys after Optimizations only brings the VR features back',ui.profile.desktop === false && ui.profile.runtime === before.runtime && ui.profile.quadViews === before.quadViews && ui.profile.frameGen === before.frameGen && ui.profile.neuralRendering === before.neural && !$('feature-quad').hidden && !$('tab-quad').hidden); }
    check('Legacy defaults preserve the DCS frame limit and VSync',ui.profile.fpsLimit === 'Preserve' && !ui.profile.disableDcsVSync);
    for (const sec of ui.UI.sections) for (const id of sec.tabs.length ? sec.tabs : [sec.id]) { ui.navigate(id); check('Navigate '+id,page === id && !$('page-'+sec.id).hidden && $('nav-'+sec.id).getAttribute('aria-current') === 'page' && (!sec.tabs.length || !$('panel-'+id).hidden && (sec.tabs.length < 2 || $('tab-'+id).getAttribute('aria-selected') === 'true'))); }
    // The names earlier versions gave their pages still lead to what they are now.
    { const led = {overview:'home',foveation:'quad',visual:'color',osd:'keys',perception:'far',diagnostics:'help',checks:'help',support:'help',recovery:'help',stock:'help',guide:'help',updates:'help'}, wrong = Object.keys(led).filter(id => { ui.navigate('home'); ui.navigate(id); return page !== led[id]; });
      check('Earlier page names still lead to their place'+(wrong.length ? ' ('+wrong.join(', ')+')' : ''),!wrong.length); }
    ui.navigate('home'); document.dispatchEvent(new KeyboardEvent('keydown',{key:'0',code:'Digit0',ctrlKey:true,bubbles:true,cancelable:true}));
    check('Ctrl and a number open the first ten pages in order, and their buttons say so',page === 'presets' && ui.UI.sections.slice(0,10).every((x,i) => { const n = (i+1) % 10; document.dispatchEvent(new KeyboardEvent('keydown',{key:String(n),code:'Digit'+n,ctrlKey:true,bubbles:true,cancelable:true})); return !$('page-'+x.id).hidden && $('nav-'+x.id).title === x.name+' (Ctrl '+n+')'; }));
    document.dispatchEvent(new KeyboardEvent('keydown',{key:'C',code:'KeyC',ctrlKey:true,shiftKey:true,bubbles:true,cancelable:true}));
    check('Ctrl+Shift+C opens Checks',page === 'help' && $('checksBlock').getClientRects().length > 0);
    check('The frame generation tab is called Frame generation',$('tab-framegen').textContent === 'Frame generation' && (ui.navigate('framegen'), $('pageTitle').textContent === 'Picture'));
    { ui.navigate('guide'); const wanted = Object.values(ui.UI.groups).filter(g => g.feature && !(ui.profile.desktop && g.vr)).map(g => g.id), wrong = [];
      const rows = () => [...$('featureGuide').querySelectorAll('tbody tr')], open = $('guideBlock').open, listed = rows().map(r => r.querySelector('[data-open-group]').dataset.openGroup), full = rows().every(r => r.children.length === 5 && r.children[1].textContent && r.children[2].textContent);
      for (const id of wanted) { ui.navigate('guide'); rows().find(r => r.querySelector('[data-open-group="'+id+'"]'))?.querySelector('[data-open-group]').click(); if (page === 'help' || !$('group-'+id).getClientRects().length) wrong.push(id); }
      check('All features lists each feature once with its gain, cost, needs and key, and opens its settings'+(wrong.length ? ' ('+wrong.join(', ')+')' : ''),open && full && listed.length >= 10 && listed.join() === wanted.join() && !wrong.length); ui.navigate('home'); }
    // Home: launch status, the features and the last flight, read from the fixture's logs.
    ui.navigate('home');
    { const result = await ui.request('lastFlight'), f = result.flight;
      check('Last flight is read from the logs: headset frames, 2x/3x share, frame time, DLSS 5, CPU Boost and the terrain prefetch fix',!result.running && f && f.closed && f.dcsPid === 4242 && f.headset.seconds > 60 && f.headset.averageFps > 80 && f.framegen.seconds2x > 0 && f.framegen.seconds3x > 0 && f.frameTime.p90Ms >= f.frameTime.p50Ms && f.dlss5.state === 'ran' && (f.dlss5.version === null || /^\d+\.\d+/.test(f.dlss5.version)) && f.dlss5.toggles === 2 && f.dlss5.onAtExit === true && !f.dlss5.error && f.boost.moved === 3 && f.boost.errors.length === 1 && f.prefetch.skippedPercent > 90);
      check('Last flight reads the engine optimizations from the module log: all on after the warm-up, none turned off',f.engine && f.engine.on === 18 && f.engine.configured === 18 && !f.engine.turnedOff.length && !f.engine.offSeconds && f.engine.warmupSeconds === 95);
      check('Last flight reads 3D headphone audio from the module log: on, 32 sounds at 0.21 ms',f.audio && f.audio.state === 'running' && f.audio.sounds === 32 && Math.abs(f.audio.costMs - 0.21) < 1e-9 && f.audio.hrtf === 'default' && f.audio.headTracking === true && !f.audio.backoffs);
      ui.loadFlight(0); await until(() => $('flightStrip').children.length === 4);
      { const cells = [...$('flightStrip').children].map(c => c.querySelector('span').textContent+'='+c.querySelector('b').textContent), body = $('flightBody').textContent, line = [...$('homeFlight').querySelectorAll('b')].map(b => b.textContent);
        check('Last flight shows smoothness, frame rate with the frame generation it mostly used, frame time and length, and its details, with 3D audio'+' ('+cells.join('; ')+')',/^of the time at 90 Hz=\d+%$/.test(cells[0]) && /^FPS in the headset, mostly 2×=\d+$/.test(cells[1]) && /^typical DCS frame time=[\d.]+ ms$/.test(cells[2]) && /^length=\d+ min$/.test(cells[3])
          && !$('flightDetails').hidden && $('flightBody').querySelectorAll('.flight-item').length === 8 && body.includes('32 sounds · 0.21 ms p99') && body.includes('18 of 18 parts running') && body.includes('warm-up 2 min') && !$('flightTitle').textContent.includes('min') && body.includes('3×') && /DLSS 5\s*Ran/.test(body) && !$('flightShare').hidden);
        check('Home shows the last flight in one line that opens its page'+' ('+line.join('; ')+')',!$('homeFlight').hidden && line.length === 3 && /^\d+ min$/.test(line[0]) && /^Smooth \d+% of the time$/.test(line[1]) && /^\d+ FPS in the headset$/.test(line[2]) && $('homeFlight').querySelector('[data-open-page=flight]')); }
      { const seen = ui.flight, provider = ui.profile.runtime, strip = () => [...$('flightStrip').children].map(c => c.querySelector('span').textContent+'='+c.querySelector('b').textContent).join('; ');
        ui.flight = {...seen,flight:{...seen.flight,headset:null,framegen:null,frameTime:null,dcsRate:{fps:89.9,slowFps:85.1,reports:236}}}; ui.profile.runtime = 'VirtualDesktop'; ui.renderFlight();
        const body = $('flightBody').textContent;
        check('Last flight without Pimax software: the frame rate of DCS, and why the headset has none ('+strip()+')',strip().startsWith('typical DCS FPS=90; length=') && body.includes('under 85 FPS in the slowest 10%') && body.includes('Only Pimax software logs'));
        ui.flight = seen; ui.profile.runtime = provider; ui.renderFlight(); }
      check('Home opens with the launch status and the checks in one line, without a separate list of problems',!$('overviewNotes') && $('pageTitle').textContent && $('dashStatus').querySelector('.dash-main .sub').textContent && Boolean($('dashStatus').querySelector('.dash-side [data-open-page=checks]')) === ui.checkItems().some(c => c.group !== 'ok') && $('featureList').querySelectorAll('.feature').length >= 5 && $('featureList').closest('#page-home')); }
    { await until(() => $('homeCard-news')?.textContent.includes('Fixture notes') && $('homeSide').querySelector('.home-video img')); const side = $('homeSide'), ids = () => [...side.querySelectorAll('.home-card:not([hidden]), .home-tip')].map(c => c.id.replace('homeCard-','')).join();
      const before = ids(), prompted = ui.supportPrompt; ui.supportPrompt = false; const without = $('supportBanner').hidden; ui.supportPrompt = true; const banner = !$('supportBanner').hidden && $('supportBanner').textContent.includes('Ko-fi') && $('supportBanner').textContent.includes("Don't show again");
      $('supportHide').click(); const closed = $('supportBanner').hidden && !ui.supportPrompt; ui.supportPrompt = prompted;
      side.querySelector('[data-hide-card=news]').click(); const hiddenNews = ids(), remembered = (localStorage.getItem('homeHiddenCards') || '').includes('news');
      side.querySelector('[data-unhide-cards]').click(); const back = ids();
      const bullets = ui.newsBullets('# 9.9.9\n\n## Compatibility\n\n- **DCS** 2.9\n\n## Added\n\n- **One** (page): text.\n- **One** again.\n- Plain bullet\n\n## Changed\n\n- **Two.** text\n\n## Fixed\n\n- **Three** text\n- **Four** text\n\n## Saved profiles\n\n- **Five** text');
      check('Help holds What\'s new, the video and a tip; a hidden card stays hidden until Show hidden cards; the support note is one line on Home, only when it is due'+' ('+before+' / '+hiddenNews+')',before === 'news,video,tip' && side.closest('#page-help') && without && banner && closed && hiddenNews === 'video,tip' && remembered && back === before
        && side.querySelector('.home-video img').getAttribute('src') === 'video-thumb.svg' && $('homeCard-news').textContent.includes('Fixture notes') && $('page-help').textContent.includes('Report a problem') && $('page-help').textContent.includes('User manual')
        && bullets.join('|') === 'One|Changed: Two|Fixed: Three|Fixed: Four'); }
    // The project's notices (a signed fixture feed; none in the documentation views) and the DCS build line on Home.
    { await ui.loadNotices(); const box = $('homeNotices'), ids = () => [...box.querySelectorAll('.home-notice')].map(s => s.id.replace('notice-','')).join();
      if (window.offlineFixture?.notices === false) check('Notices: none without a feed', ids() === '' && box.hidden && ui.notices?.enabled === true);
      else {
        const first = ids(), info = $('notice-fixture-info'), important = $('notice-fixture-important'), hostile = $('notice-fixture-hostile');
        check('Notices: the signed feed shows the notices for this version, important first; old-version and ended ones stay out; markup stays text and a link outside the project is dropped ('+first+')',
          first === 'fixture-important,fixture-info,fixture-hostile' && !important.querySelector('[data-notice-dismiss]') && info.querySelector('[data-notice-dismiss]') && info.querySelector('[data-notice-open]')
          && info.querySelector('p').textContent === 'A short note.\nSecond line.' && !hostile.querySelector('img') && hostile.querySelectorAll('b').length === 1 && hostile.textContent.includes('<img') && hostile.textContent.includes('Markup <b>stays</b> text') && !hostile.querySelector('[data-notice-open]') && !window.noticeInjected);
        info.querySelector('[data-notice-dismiss]').click(); await until(() => !$('notice-fixture-info'));
        const closed = ids(); await ui.loadNotices(); const reloaded = ids();
        let refused = false; try { await ui.request('noticesDismiss',{notice:'fixture-important'}); } catch { refused = true; }
        $('noticesAuto').click(); await until(() => ui.notices && !ui.notices.enabled); const off = box.hidden && ids() === '' && !$('noticesAuto').checked;
        $('noticesAuto').click(); await until(() => ui.notices?.enabled && ids() !== '');
        check('Notices: a closed notice stays closed, an important one cannot be closed, and the setting hides them all ('+closed+')',
          closed === 'fixture-important,fixture-hostile' && reloaded === closed && refused && off && ids() === closed && $('noticesAuto').checked);
      }
      const saved = ui.notices, parts = ['Sharp HUD is <b>off</b>.','Faster distant trees is off.','Faster asset decompression is off: not checked on this DCS version.'];
      check('Home\'s DCS build line: none when the logs show nothing to say', $('compatBanner').hidden && !saved.compat);
      ui.notices = {...saved, compat:{kind:'refused', build:'2.9.34.40000', short:'2.9.34', count:3, text:'DCS 2.9.34 detected. 3 engine optimizations could not find their code and are off; everything else works.', parts}};
      const shown = !$('compatBanner').hidden && $('compatText').textContent.startsWith('DCS 2.9.34 detected. 3 engine') && $('compatText').title === 'DCS 2.9.34.40000' && $('compatParts').hidden;
      $('compatDetails').click();
      const details = !$('compatParts').hidden && $('compatParts').querySelectorAll('li').length === 4 && $('compatParts').textContent.includes('Sharp HUD is <b>off</b>.') && !$('compatParts').querySelector('b') && $('compatParts').querySelector('[data-open-page=engine]') && $('compatDetails').getAttribute('aria-expanded') === 'true';
      $('compatDetails').click();
      ui.notices = {...saved, compat:{kind:'unchecked', build:'2.9.34.40000', short:'2.9.34', count:0, text:'DCS 2.9.34 has not been checked with this version of DCS Control yet.', parts:[]}};
      const unchecked = !$('compatBanner').hidden && $('compatDetails').hidden && !$('compatUpdates').hidden && $('compatBanner').classList.contains('unchecked');
      $('compatHide').click(); const hid = $('compatBanner').hidden;
      ui.notices = {...saved, compat:{kind:'unchecked', build:'2.9.35.1', short:'2.9.35', count:0, text:'DCS 2.9.35 has not been checked with this version of DCS Control yet.', parts:[]}}; const nextBuild = !$('compatBanner').hidden;
      localStorage.removeItem('compatHidden'); ui.notices = saved;
      check('Home\'s DCS build line: how many optimizations stayed off with what (as text), the line before a first flight on a new build, hidden with one click until the build changes', shown && details && unchecked && hid && nextBuild && $('compatBanner').hidden); }    edit('fpsLimit','MatchRefresh');
    // Following the headset while its rate is not known: no rate and no limit made from the profile's number.
    const followed = ui.profile.refreshFromHeadset, readRefresh = ui.state.headsetRefresh; const routeNow = ui.profile.runtime, ownLimit = ui.state.ownFrameLimit; ui.state.ownFrameLimit = 60; ui.state.headsetRefresh = null; ui.profile.runtime = 'Pimax'; ui.profile.headsetRefreshHz = 91; edit('refreshFromHeadset',false); edit('refreshFromHeadset',true);
    check('The headset\'s refresh rate not known: said so, no frame limit derived from the profile\'s number',$('cadenceMetrics').textContent.includes('Unknown') && !/\b(91|45\.5)\b/.test($('cadenceMetrics').textContent) && $('cadenceMetrics').textContent.includes('60 FPS') && $('cadenceWarnings').textContent.startsWith('DCS keeps your own limit of 60 FPS') && $('input-headsetRefreshHz').disabled && $('cadenceMetrics').textContent.includes('refresh rate is not known now'));
    ui.profile.runtime = 'SboysSteamVr'; ui.invalidate(); check('SteamVR without a refresh rate set: the profile\'s number is used and can be changed',$('cadenceMetrics').textContent.includes('91 Hz') && !$('input-headsetRefreshHz').disabled);
    ui.profile.runtime = routeNow; ui.state.headsetRefresh = readRefresh; ui.state.ownFrameLimit = ownLimit; edit('refreshFromHeadset',false); edit('headsetRefreshHz',90); edit('frameGen','Nvidia');
    check('OFXR matching mode with frames only when needed lets DCS render up to 90 FPS at 90 Hz',$('cadenceMetrics').textContent.includes('90 FPS'));
    edit('frameGenAdaptiveCadence',false);
    check('OFXR matching mode shows 45 rendered FPS for 90 Hz',$('cadenceMetrics').textContent.includes('45 FPS') && $('cadenceMetrics').textContent.includes('Up to 90 FPS'));
    edit('frameGenAdaptiveCadence',true);
    edit('frameGen','Off'); check('Turning framegen off restores a 90 FPS cadence',$('cadenceMetrics').textContent.includes('90 FPS') && !$('cadenceMetrics').textContent.includes('45 FPS'));
    { const flowShown = () => ['nvidiaFlowScale','flowPreset'].map(f => !$('setting-'+f).hidden);
      check('NVIDIA-only optical flow settings stay greyed while frame generation is off',flowShown().every(Boolean) && $('input-flowPreset').disabled);
      { const was = ui.profile.bidirectionalFlow, hidden = () => $('setting-bidirectionalFlow').hidden; ui.profile.bidirectionalFlow = false; delete ui.profile.developerOptions; ui.invalidate(); const off = hidden();
        ui.profile.bidirectionalFlow = true; ui.invalidate(); const on = hidden(); ui.profile.bidirectionalFlow = false; ui.profile.developerOptions = true; ui.invalidate(); const dev = hidden();
        delete ui.profile.developerOptions; ui.profile.bidirectionalFlow = was; ui.invalidate();
        check('Bidirectional flow is shown with Developer options or while it is on (options review 2026-12-02)',off && !on && !dev); }
      { const was = ui.profile.engineShadowCache, wasDev = ui.profile.developerOptions, hidden = () => $('setting-engineShadowCache').hidden;
        ui.profile.engineShadowCache = false; delete ui.profile.developerOptions; ui.invalidate(); const off = hidden();
        ui.profile.engineShadowCache = true; ui.invalidate(); const on = hidden(); ui.profile.engineShadowCache = false; ui.profile.developerOptions = true; ui.invalidate(); const dev = hidden();
        if (wasDev === undefined) delete ui.profile.developerOptions; else ui.profile.developerOptions = wasDev; ui.profile.engineShadowCache = was; ui.invalidate();
        check('Cache distant shadows is shown with Developer options or while it is on (0.7.6: no saving in flight)',off && !on && !dev); }
      edit('frameGen','FidelityFx'); check('With FidelityFX the NVIDIA-only optical flow settings are gone',!flowShown().some(Boolean)); edit('frameGen','Off');
      { const was = ui.profile.flowPreset, slow = () => !$('seg-flowPreset').querySelector('[data-value="Slow"]').hidden; ui.profile.flowPreset = 'Medium'; delete ui.profile.developerOptions; ui.invalidate(); const off = slow();
        ui.profile.flowPreset = 'Slow'; ui.invalidate(); const chosen = slow(); ui.profile.flowPreset = 'Medium'; ui.profile.developerOptions = true; ui.invalidate(); const dev = slow();
        delete ui.profile.developerOptions; ui.profile.flowPreset = was; ui.invalidate();
        check('Optical flow quality Slow is shown with Developer options or while chosen (options review 2026-12-02)',!off && chosen && dev); }
      const refreshOn = ui.profile.refreshFromHeadset, hz = ui.state.headsetRefresh?.hz; edit('refreshFromHeadset',true);
      check('Read from the headset: the refresh rate help says which value is used',$('help-headsetRefreshHz').textContent === (hz ? `Read from the headset: ${hz} Hz.` : ui.profile.runtime !== 'Pimax' ? 'SteamVR has no refresh rate set: this value is used.' : 'Not known now, so Match refresh sets no limit. It is read while the headset is on.'));
      edit('refreshFromHeadset',false); check('Set by hand: the refresh rate help is the plain description',$('help-headsetRefreshHz').textContent === ui.fields.find(f => f.path === 'headsetRefreshHz').description); edit('refreshFromHeadset',refreshOn); }
    edit('fpsLimit','Custom'); edit('renderedFpsCap',30); edit('frameGen','Nvidia');
    check('With frames only when needed, a low cap says it keeps frames always generated',$('cadenceWarnings').textContent.startsWith('Only when needed needs a frame limit equal to the refresh rate') && $('cadenceWarnings').textContent.includes('frames are always generated. Set Frame limit to Match refresh.') && $('cadenceWarnings').children.length === 1);
    edit('frameGenAdaptiveCadence',false); check('Low cap exposes output shortfall',$('cadenceWarnings').textContent.includes('below'));
    check('Only the real cadence problem is warned about',$('cadenceWarnings').children.length === 1);
    edit('frameGenAdaptiveCadence',true);
    edit('fpsLimit','Preserve'); edit('refreshFromHeadset',followed);
    { const before = ui.profile.frameGenFactor; edit('frameGenFactor',2); const deep = ui.fields.find(f => f.path === 'frameGenDeepPipeline');
      check('Smoothness buffer sits under Frame generation, on by default and editable in 2x',deep.page === 'framegen' && ui.profile.frameGenDeepPipeline === true && !$('input-frameGenDeepPipeline').disabled);
      edit('frameGenDeepPipeline',false); check('Smoothness buffer off is kept in the profile',ui.profile.frameGenDeepPipeline === false);
      edit('frameGenDeepPipeline',true); edit('frameGenFactor',3); check('Smoothness buffer stays editable in 3x',!$('input-frameGenDeepPipeline').disabled && $('setting-frameGenDeepPipeline').textContent.includes('arriving late'));
      edit('frameGenFactor',0); check('Smoothness buffer stays editable in Auto',!$('input-frameGenDeepPipeline').disabled);
      edit('frameGenFactor',before); }
    ui.navigate('dlss'); check('Inactive neural controls disabled', $('input-neuralIntensity').disabled);
    edit('foveaWidth',''); check('Incomplete numeric entry blocks Launch, Apply and Review',$('launch').disabled && $('apply').disabled && $('reviewPlan').disabled && ui.invalid.has('foveaWidth') && $('statusTitle').textContent === 'Check the marked values');
    edit('foveaWidth','1.1'); check('Out-of-range numeric entry blocks save',$('saveProfile').disabled);
    edit('foveaWidth','0.612345678901234'); check('Exact numeric value preserved',ui.profile.foveaWidth === .612345678901234 && !ui.invalid.size);
    $('searchOpen').click(); $('searchInput').value = 'pimax play focus'; $('searchInput').dispatchEvent(new Event('input')); check('Search finds the Pimax Play focus values',[...$('searchResults').querySelectorAll('b')].some(b => b.textContent === 'Focus area settings'));
    $('searchInput').value = 'black strip head turn'; $('searchInput').dispatchEvent(new Event('input')); check('Search finds Fast head-turn compensation by what a pilot sees',$('searchResults').querySelector('b')?.textContent === 'Fast head-turn compensation');
    $('searchInput').value = 'happens at launch'; $('searchInput').dispatchEvent(new Event('input')); check('Search finds the CPU Boost plan',[...$('searchResults').querySelectorAll('b')].some(b => b.textContent === 'CPU Boost at launch'));
    $('searchInput').value = 'paper white'; $('searchInput').dispatchEvent(new Event('input')); check('Search filters settings',$('searchResults').querySelectorAll('button').length === 1); $('searchResults').querySelector('button').click(); check('Search opens a folded DLSS 5 setting',page === 'dlss5' && $('more-dlss5').open);
    $('more-dlss5').open = false;
    check('Motion follows Windows only: no Reduce motion toggle, a prefers-reduced-motion rule instead',!$('reducedMotion') && !document.querySelector('.motion') && [...document.styleSheets].some(sheet => [...sheet.cssRules].some(r => r.media?.mediaText?.includes('prefers-reduced-motion'))));
    { const snow = window.dcsSnow, on = () => Boolean(document.getElementById('snow'));
      const quiet = !on(), days = [[2026,11,1,true],[2027,0,6,true],[2027,0,7,false],[2026,10,30,false]].every(([y,m,d,want]) => snow.inSeason(new Date(y,m,d,12)) === want);
      snow.preview(true,2); const falls = on() && snow.flakes > 0 && !$('snowRow').hidden && getComputedStyle($('snow')).pointerEvents === 'none';
      const was = ui.state.dcsRunning; ui.state.dcsRunning = true; await new Promise(r => setTimeout(r,120)); const stops = !on(); ui.state.dcsRunning = was;
      $('snowOn').click(); snow.preview(true); const off = !on(); $('snowOn').click(); const again = on(); snow.preview(false);
      check('Holiday snow: 1 December to 6 January only, never in checks and pictures unasked, clicks go through it, it stops while DCS runs and with its switch',quiet && days && falls && stops && off && again && !on()); }
    let preferencesRefused = false; try { await ui.request('preferences',{reducedMotion:true}); } catch(e) { preferencesRefused = /Unknown interface command/.test(e.message); } check('The motion preference command is gone',preferencesRefused);
    select('Pimax',{quad:true,dlss:true,framegen:true,boost:true});
    check('Smoke runs at the 1320 x 920 verification size',innerWidth === 1320 && innerHeight === 920);
    const panelSizes = () => { const t = document.querySelector('.top'); return ` (content ${t.scrollWidth} px in ${t.clientWidth} px; ` + [...t.children].map(c => (c.className || c.tagName)+' '+Math.round(c.getBoundingClientRect().width)).join(', ') + ')'; };
    check('Top bar fits with every feature on: route, status and Launch DCS in one line, nothing under the window buttons'+(panelFits() ? '' : panelSizes()),panelFits() && $('statusTitle').getBoundingClientRect().width > 0 && $('featureList').querySelectorAll('.feature').length >= 5);
    check('Each feature is one row: a switch, and its name with a short line that wraps, opening its settings',[...document.querySelectorAll('#featureList .feature')].every(row => { const id = row.id.replace('feature-',''), summary = $('featureSummary-'+id), name = summary.closest('.home-name'); return row.querySelector('input.switch').dataset.group === id && name?.dataset.openGroup === id && getComputedStyle(summary).whiteSpace === 'normal' && getComputedStyle(row.querySelector('input')).appearance === 'none' && summary.title === summary.textContent && summary.textContent && !/^(On|Off) · /.test(summary.textContent); }));
    check('Dependency notes are short and only where they apply',[...document.querySelectorAll('#featureList .feature-note span')].every(n => n.textContent.length <= 40) && $('featureNotes-framegen').textContent === '' && $('featureNotes-boost').textContent === '');
    // Compact settings: segmented choices, short help with More, fold values, folded program lists, toggle lists, density.
    { const SEGMENTED_S1 = ['quadViews','gaze','foveaSource','headsetPicture','frameGen','frameGenFactor','frameGenPassThrough','fpsLimit','frameGenHelmetSymbols','nvidiaFlowScale','flowPreset','boostDcsPriority','peripheryDlssPreset','foveatedDlssPeripheryPreset'];
      const SEGMENTED = [...SEGMENTED_S1,'neuralStyle','neuralModel','dlssEdgeRepairLight','neuralDepth','boostPrefetch','eyeDistance','depthBoostMode','farDepthPreset','colorMode','panelGamut','gVisionMode','engineShaderCompileWorkers','cockpitSpace'];
      const radios = p => [...$('seg-'+p).querySelectorAll('[role=radio]')], segDiff = listDiff(SEGMENTED,ui.fields.filter(f => f.segments).map(f => f.path));
      check('Short choices are segmented buttons over their select, one per option in the same order'+segDiff,!segDiff && SEGMENTED.every(p => { const f = ui.fields.find(x => x.path === p), g = $('seg-'+p);
        return f.type === 'select' && f.input.tagName === 'SELECT' && g?.getAttribute('role') === 'radiogroup' && radios(p).map(b => b.dataset.value).join('|') === [...f.input.options].map(o => o.value).join('|'); }));
      check('With DLSS 5 on, Pimax native is a disabled segment that says why',ui.profile.neuralRendering && $('seg-quadViews').querySelector('[data-value=PimaxNative]').disabled && $('seg-quadViews').querySelector('[data-value=PimaxNative]').title.toLowerCase().includes('not with dlss 5')
        && !$('segnote-quadViews').hidden && $('segnote-quadViews').textContent.includes('not with DLSS 5') && $('seg-quadViews').getAttribute('aria-describedby').split(' ').includes('segnote-quadViews'));
      // Home and End pick the first and last choice that can be picked; arrows skip a disabled one (Pimax native with DLSS 5 on).
      { const provider = ui.profile.quadViews, at = v => $('seg-quadViews').querySelector(`[data-value=${v}]`), key = (b,k) => b.dispatchEvent(new KeyboardEvent('keydown',{key:k,bubbles:true,cancelable:true}));
        ui.navigate('foveation'); const from = radios('quadViews').find(b => b.getAttribute('aria-checked') === 'true'); from.focus();
        key(from,'Home'); const home = ui.profile.quadViews === 'None' && document.activeElement === at('None');
        key(at('None'),'End'); const end = ui.profile.quadViews === 'QuadViewsFoveated' && document.activeElement === at('QuadViewsFoveated');
        key(at('QuadViewsFoveated'),'ArrowRight'); const skip = ui.profile.quadViews === 'None' && document.activeElement === at('None');
        edit('quadViews',provider);
        check('Home and End pick the first and last choice, and arrow keys skip a disabled one',home && end && skip && ui.profile.quadViews === provider && radios('quadViews').filter(b => b.tabIndex === 0).length === 1); }
      // Search (revealSetting) puts the focus on the selected segment, since the select under it is hidden.
      { ui.navigate('home'); ui.revealSetting(ui.fields.find(f => f.path === 'fpsLimit')); const chosen = $('seg-fpsLimit').querySelector('[aria-checked=true]');
        check('Opening a segmented choice from search focuses its selected option',page === 'framegen' && chosen && document.activeElement === chosen); $('setting-fpsLimit').classList.remove('highlight'); }
      // Every More button and list summary is named with the setting or card it belongs to.
      { const name = el => (el.getAttribute('aria-labelledby') || '').split(' ').map(id => $(id)?.textContent.trim() || '').join(' ');
        const unnamed = [...document.querySelectorAll('.more-toggle')].filter(b => { const title = b.closest('.setting')?.querySelector('.setting-label');
          return !title || !name(b).startsWith(b.textContent) || !name(b).endsWith(title.textContent.trim()); }).map(b => b.getAttribute('aria-controls'));
        check('More buttons and program lists are named with their setting or card'+(unnamed.length ? ' ('+unnamed.join(', ')+')' : ''),!unnamed.length
          && name($('listsum-boostBackgroundApps')).startsWith('Background apps') && name($('listsum-freeVramApps')).startsWith('Programs to close')); }
      const fg = ui.profile.frameGen, factor = ui.profile.frameGenFactor; ui.navigate('framegen'); edit('frameGen','Off');
      check('A segmented choice follows its select',radios('frameGen').every(b => b.getAttribute('aria-checked') === String(b.dataset.value === 'Off')));
      check('A greyed-out segmented choice cannot be clicked, and its select stays out of sight',radios('frameGenFactor').every(b => b.disabled) && $('seg-frameGenFactor').getAttribute('aria-disabled') === 'true'
        && $('setting-frameGenFactor').classList.contains('inactive') && getComputedStyle($('input-frameGenFactor')).opacity === '0' && $('input-frameGenFactor').getBoundingClientRect().height <= 2
        && (bg => radios('frameGenFactor').every(b => (b.getAttribute('aria-checked') === 'true') === (getComputedStyle(b).backgroundColor !== bg)))(getComputedStyle(radios('frameGenFactor').find(b => b.getAttribute('aria-checked') !== 'true')).backgroundColor));
      $('seg-frameGen').querySelector('[data-value=Nvidia]').click();
      check('Clicking a segment sets the profile and the select',ui.profile.frameGen === 'Nvidia' && $('input-frameGen').value === 'Nvidia' && radios('frameGen').filter(b => b.getAttribute('aria-checked') === 'true').map(b => b.dataset.value).join() === 'Nvidia');
      { const path = 'frameGenHelmetSymbols', original = ui.profile[path], buttons = radios(path), hud = ui.profile.frameGenHudSymbology;
        const row = $('setting-'+path), group = $('seg-'+path), label = $('label-'+path), mean = $('mean-'+path), reason = $('why-'+path), said = [];
        check('Helmet symbols is on the Frame generation tab, in Picture and cursor, in sight',row.closest('#panel-framegen') && row.closest('.group').id === 'group-fgimage' && !row.closest('details') && row.getClientRects().length && label.textContent === 'Helmet symbols');
        check('Helmet group has one name, three radios and readable help',group.getAttribute('role') === 'radiogroup' && buttons.map(b => b.textContent).join() === 'Best,Faster,Off' &&
          group.getAttribute('aria-labelledby') === label.id && buttons.every(b => b.getAttribute('role') === 'radio') &&
          ['help-','mean-','why-'].every(prefix => group.getAttribute('aria-describedby').split(' ').includes(prefix+path)) &&
          $('input-'+path).getAttribute('aria-hidden') === 'true' && $('input-'+path).tabIndex === -1 && $('help-'+path).textContent.includes('head turns'));
        for (const b of buttons) { b.click(); said.push(mean.textContent); }
        check('The line under Helmet symbols says what each choice does, its cost and which one is the default'+' ('+said.join(' | ')+')',said[0].includes('whole focus area') && said[0].includes('Default') && said[1].includes('Saves video memory') && said[1].includes('cut off at the edge') && !said[1].includes('Default') && said[2].includes('can double'));
        buttons[0].click(); buttons[0].focus();
        for (const [key,index] of [['ArrowLeft',2],['Home',0],['ArrowRight',1],['End',2]]) {
          document.activeElement.dispatchEvent(new KeyboardEvent('keydown',{key,bubbles:true,cancelable:true}));
          check('Helmet keyboard '+key+' moves focus, checked state and the single Tab stop',document.activeElement === buttons[index] &&
            ui.profile[path] === buttons[index].dataset.value && buttons.every((b,i) => b.tabIndex === (i===index ? 0 : -1) && b.getAttribute('aria-checked') === String(i===index)));
        }
        { const paragraph = userGuide.replaceAll('**','').split(/\r?\n\s*\r?\n|\r?\n- /).find(p => p.includes('The Helmet symbols setting reduces double images'));
          check('The packaged user guide agrees with Helmet symbols',paragraph?.includes('Sharp HUD on or off') && paragraph.includes('Best (default)') && paragraph.includes('saves video memory') && !paragraph.includes('not covered')); }
        for (const sharp of [true,false]) {
          const before = ui.profile[path]; edit('frameGenHudSymbology',sharp);
          check('Sharp HUD '+(sharp?'on':'off')+' keeps Helmet symbols available and unchanged',buttons.every(b => !b.disabled) && ui.profile[path] === before);
          for (const b of buttons) { b.click(); check('Helmet symbols selects '+b.dataset.value+' with Sharp HUD '+(sharp?'on':'off'),ui.profile[path] === b.dataset.value && ui.profile.frameGenHudSymbology === sharp); }
        }
        const available = ui.fields.find(f => f.path === path).condition;
        const override = {...ui.profile,frameGenHelmetSymbologyOff:true};
        check('The profile override only disables helmet correction without Sharp HUD',!available(override) && available({...override,frameGenHudSymbology:true}));
        edit('frameGenHudSymbology',hud);
        const disabled = () => buttons.every(b => b.disabled && b.tabIndex === -1) && group.getAttribute('aria-disabled') === 'true';
        edit('frameGen','Off'); buttons[0].click();
        check('Helmet choice waits with a reason while frame generation is off ('+need('fgimage')+reason.textContent+')',disabled() && ui.profile[path] === 'Off' && (need('fgimage') || (reason.hidden ? '' : reason.textContent)).startsWith('Turn on Frame generation first.'));
        edit('frameGen','FidelityFx'); check('FidelityFX keeps the choice',ui.profile[path] === 'Off' && buttons.every(b => !b.disabled));
        ui.profile.desktop = true; ui.invalidate(); ui.navigate('framegen');
        check('Optimizations only leaves the Frame generation tab out, with the helmet choice kept',disabled() && page !== 'framegen' && $('tab-framegen').hidden && ui.profile[path] === 'Off');
        ui.profile.desktop = false; ui.invalidate(); ui.navigate('framegen');
        edit('frameGen','Nvidia'); edit(path,original); }
      { const group = radios('frameGenFactor'), from = group.find(b => b.getAttribute('aria-checked') === 'true'), next = group[(group.indexOf(from)+1) % group.length];
        from.focus(); from.dispatchEvent(new KeyboardEvent('keydown',{key:'ArrowRight',bubbles:true,cancelable:true}));
        check('Arrow keys move a segmented choice and its focus, with one Tab stop in the group',String(ui.profile.frameGenFactor) === next.dataset.value && document.activeElement === next && group.filter(b => b.tabIndex === 0).length === 1 && next.tabIndex === 0); }
      edit('frameGenFactor',factor); edit('frameGen',fg);
      const detailed = ui.fields.filter(f => f.detail), badMore = detailed.filter(f => { const more = $('more-'+f.path), b = f.element.querySelector(`.more-toggle[aria-controls="more-${f.path}"]`);
        return !more || !more.hidden || !b || b.getAttribute('aria-expanded') !== 'false' || !(f.segments ? f.segments.group : f.input).getAttribute('aria-describedby').split(' ').includes('more-'+f.path) || more.textContent !== f.detail; }).map(f => f.path);
      check('Long help is a short lead with the rest behind More, still read by screen readers'+(badMore.length ? ' ('+badMore.join(', ')+')' : ''),detailed.length >= 20 && !badMore.length);
      // A long lead of several sentences is split, single strings included (a "Word: …" pair stays together).
      const longLeads = ui.fields.filter(f => f.description.length > 70 && !f.description.includes('<') && /[.!?]\s+[A-Z0-9(]/.test(f.description) && !/[.!?]\s+\w[\w ]*:/.test(f.description)).map(f => f.path);
      check('A long help of several sentences keeps one sentence on screen and the rest behind More'+(longLeads.length ? ' ('+longLeads.join(', ')+')' : ''),!longLeads.length && $('facts-freeVramForce').textContent.includes('Unsaved work in them is lost'));
      { const b = $('setting-frameGenDeepPipeline').querySelector('.more-toggle'); b.click(); const opened = !$('more-frameGenDeepPipeline').hidden && b.getAttribute('aria-expanded') === 'true' && b.textContent === 'Less';
        b.click(); check('More shows the detail and Less hides it again',opened && $('more-frameGenDeepPipeline').hidden && b.getAttribute('aria-expanded') === 'false' && b.textContent === 'More'); }
      { const long = [...document.querySelectorAll('.group-line')].filter(p => p.textContent.length > 90).map(p => p.closest('.group').id);
        check('Every group says in one short line what it gives'+(long.length ? ' ('+long.join(', ')+')' : ''),!long.length && $('group-stability').querySelector('.group-line').textContent.includes('shimmer')); }
      $('searchOpen').click(); $('searchInput').value = 'arriving late'; $('searchInput').dispatchEvent(new Event('input'));
      check('Search also finds the words behind More',[...$('searchResults').querySelectorAll('b')].some(b => b.textContent === 'Smoothness buffer')); $('searchDialog').close();
      { const provider = ui.profile.quadViews, fg = ui.profile.frameGen, wrong = [...foldsWrong()];
        edit('frameGen','FidelityFx'); wrong.push(...foldsWrong()); edit('frameGen','Off'); wrong.push(...foldsWrong()); edit('frameGen',fg); edit('quadViews','None'); wrong.push(...foldsWrong()); edit('quadViews',provider);
        ui.profile.developerOptions = true; ui.invalidate(); wrong.push(...foldsWrong()); delete ui.profile.developerOptions; ui.invalidate(); wrong.push(...foldsWrong());
        check('Every Advanced line names the settings behind it, also after other choices and with Developer options'+(wrong.length ? ' ('+[...new Set(wrong)].join(', ')+')' : ''),!wrong.length && ui.profile.frameGen === fg && ui.profile.quadViews === provider && document.querySelectorAll('details.advanced[id^=more-]').length === ADVANCED_FOLDS.length); }
      { ui.navigate('boost'); const apps = ui.profile.boostBackgroundApps || [], sum = $('listsum-boostBackgroundApps'), text = () => sum.querySelector('.list-summary-text').textContent;
        check('Program lists start folded into a one-line summary with their count',$('input-boostBackgroundApps').hidden && $('input-freeVramApps').hidden && sum.getAttribute('aria-expanded') === 'false'
          && text().startsWith(apps.length ? `${apps.length} program` : 'None') && !$('listsum-freeVramApps').disabled);
        edit('boostBackgroundApps','a\nb'); const two = text().startsWith('2 programs: a, b'); edit('boostBackgroundApps',apps.join('\n'));
        check('The list summary follows the list',two && ui.profile.boostBackgroundApps.join('|') === apps.join('|'));
        sum.click(); check('Edit opens the list and says Done',!$('input-boostBackgroundApps').hidden && sum.getAttribute('aria-expanded') === 'true' && sum.querySelector('.list-summary-action').textContent === 'Done');
        sum.click(); ui.revealSetting(ui.fields.find(f => f.path === 'freeVramApps'));
        check('Opening a folded list from search shows its programs',$('input-boostBackgroundApps').hidden && !$('input-freeVramApps').hidden && $('listsum-freeVramApps').getAttribute('aria-expanded') === 'true');
        $('listsum-freeVramApps').click(); $('setting-freeVramApps').classList.remove('highlight');
        // While a command runs the summary is disabled with the rest of the page, and enabled again after it.
        ui.setBusy(true); ui.invalidate(); const locked = sum.disabled && $('listsum-freeVramApps').disabled; ui.setBusy(false);
        check('A folded program list cannot be opened while a command runs',locked && !sum.disabled && !$('listsum-freeVramApps').disabled && $('input-boostBackgroundApps').hidden); }
      { const fold = $('more-engine'), out = [...ui.ENGINE_PARTS,'boostPrefetch','engineBeeps','engineWaterSkip','engineFastShaderPaths','engineBillboardSpread','engineBillboardPack','engineTreeCull','engineAsubGpuGrid','engineShadowCache','engineIdleEffectSkip','engineComputeCull'].filter(p => $('setting-'+p).closest('details') !== fold);
        check('The individual engine optimizations sit together under Advanced'+(out.length ? ' ('+out.join(', ')+')' : ''),!out.length && !$('setting-engineOptimizations').closest('details')); }
      { // Each lever that comes with a default on or off, by the profile's own values (LEVERS-UI): shown to everyone, live or not.
        const shown = p => !$('setting-'+p).hidden, was = ui.profile.engineEmptyItemSkip;
        edit('engineTreeCull',false); const treesOff = shown('engineTreeCull'); edit('engineTreeCull',true);
        const trees = ui.fields.find(x => x.path === 'engineTreeCull').condition, treesBase = {engineOptimizations:true,engineBillboardSpread:true,engineBillboardPack:true};
        check('Cull hidden distant trees is shown to everyone, also while off, and needs Engine Optimizations and both tree options',treesOff && !$('setting-engineTreeCull').closest('[data-dev]') && trees(treesBase) && Object.keys(treesBase).every(k => !trees({...treesBase,[k]:false}))); edit('engineEmptyItemSkip',false); const offShown = shown('engineEmptyItemSkip'); edit('engineEmptyItemSkip',was);
        const f = ui.fields.find(x => x.path === 'engineComputeCull'), base = {...ui.profile,engineOptimizations:true,engineStateFilter:true,desktop:false,quadViews:'QuadViewsFoveated'}, can = f.condition;
        check('Leave out empty terrain items is shown to everyone, also while off; Leave out tiny terrain triangles needs State filter and Quad Views',offShown && !$('setting-engineEmptyItemSkip').closest('[data-dev]') && can(base) && !can({...base,engineStateFilter:false}) && !can({...base,quadViews:'None'}) && !can({...base,engineOptimizations:false})); }
      { const keys = ['engineCpuOptInflate','engineCpuOptTerrain','engineCpuOptGroundRoutes','engineCpuOptLowPowerPacer','engineCpuOptSoundCull'];
        const fold = $('more-engine');
        const before = {engine:ui.profile.engineOptimizations, audio:ui.profile.binauralAudio, inflate:ui.profile.engineCpuOptInflate, cull:ui.profile.engineCpuOptSoundCull};
        check('The five CPU optimization switches start off, together on the Engine page', keys.every(k => !ui.profile[k] && $('setting-'+k).closest('details') === fold && $('setting-'+k).closest('.page').id === 'page-performance'));
        edit('engineOptimizations',true); edit('binauralAudio',false); edit('engineCpuOptInflate',true); edit('engineCpuOptSoundCull',true);
        const selected = !$('input-engineCpuOptInflate').disabled && !$('input-engineCpuOptSoundCull').disabled;
        edit('binauralAudio',true);
        check('CPU optimization selections reflect the headphone-audio priority and keep the saved sound choice',
          selected && !$('input-engineCpuOptInflate').disabled && $('input-engineCpuOptSoundCull').disabled && ui.profile.engineCpuOptSoundCull && !$('why-engineCpuOptSoundCull').hidden);
        edit('engineCpuOptInflate',before.inflate); edit('engineCpuOptSoundCull',before.cull); edit('binauralAudio',before.audio); edit('engineOptimizations',before.engine);
        // Low-power frame pacing (AMD): shown with Developer options, or while on (options review 2026-12-02).
        const pacer = ui.profile.engineCpuOptLowPowerPacer, hiddenOff = $('setting-engineCpuOptLowPowerPacer').hidden; ui.profile.engineCpuOptLowPowerPacer = true; ui.invalidate();
        const shownOn = !$('setting-engineCpuOptLowPowerPacer').hidden; ui.profile.engineCpuOptLowPowerPacer = false; ui.profile.developerOptions = true; ui.invalidate();
        const shownDev = !$('setting-engineCpuOptLowPowerPacer').hidden; delete ui.profile.developerOptions; ui.profile.engineCpuOptLowPowerPacer = pacer; ui.invalidate();
        check('Low-power frame pacing (AMD) is shown with Developer options or while it is on',hiddenOff && shownOn && shownDev); }
      { // Where each setting sits is said once, in catalog.js: main in sight, the rest under its group's Advanced.
        const wrong = ui.fields.filter(f => f.group && (f.level === 'main') === Boolean(f.element.closest('details.advanced'))).map(f => f.path), far = ui.fields.filter(f => f.group && f.level !== 'main' && f.element.closest('details.advanced')?.id !== 'more-'+f.group).map(f => f.path);
        check('Each group shows its main settings and keeps the others under its own Advanced'+([...wrong,...far].length ? ' ('+[...wrong,...far].join(', ')+')' : ''),!wrong.length && !far.length);
        const sight = ['quadViews','gaze','foveaSource','quadHideFocusEdge','evenLightsCity','evenLightsStars','evenLightsSun','quadSharpening','quadPeripheryContrast','neuralRendering','neuralRuntimePath','neuralModel','neuralFocusArea','neuralWorkingScale','neuralIntensity','neuralStyle','frameGen','frameGenFactor','frameGenAdaptiveCadence','frameGenFoveated','fpsLimit','headsetRefreshHz','frameGenHudSymbology','smoothCursor','cpuBoost','boostDcsPriority','freeVram','freeVramApps','pauseTobiiDesktop','lowerMonitor','pupilShift','headsetPanel','dcs','options'].filter(k => $('setting-'+k).closest('details'));
        check('The settings pilots change most are in sight'+(sight.length ? ' ('+sight.join(', ')+')' : ''),!sight.length);
        const fg = ui.profile.frameGen, flow = ['nvidiaFlowScale','flowPreset'], hidden = () => flow.every(k => $('setting-'+k).hidden); edit('frameGen','Nvidia'); const nvidia = flow.every(k => !$('setting-'+k).hidden); edit('frameGen','FidelityFx'); const gone = hidden() && !$('setting-smoothCursor').hidden; edit('frameGen',fg);
        check('The optical flow settings are there with NVIDIA and gone with FidelityFX; Smooth mouse cursor stays',nvidia && gone); }
      // Soft focus edge is one of Hide the focus edge's parts: in its Fine-tune fold, greyed out with it, counted by it. The fold
      // counts only the parts that can work (as their rows say), so the glide row, hidden on Quest 3 VD, is not counted there.
      { const fold = $('setting-quadGazeGlideMs').closest('details'), provider = ui.profile.quadViews, hide = ui.profile.quadHideFocusEdge, blend = ui.profile.quadEdgeBlend;
        edit('quadViews','QuadViewsFoveated'); edit('quadHideFocusEdge',true); const p = ui.profile, parts = ['quadGazeGlideMs','quadEdgeMatch','quadFocusFadeIn','quadKeepHistoryOnSaccade','quadBandMatch','quadBandMatchColor'], usable = ui.HIDE_PARTS.filter(([,can]) => can(p));
        const counted = usable.length && parts.every((k,i) => ui.HIDE_PARTS[i][1](p) === (!$('input-'+k).disabled && !$('setting-'+k).hidden));
        const tracked = Object.assign({},p,{gaze:'EyeTracked',quadViewsLayerDirectory:''}), vd = !ui.HIDE_PARTS[0][1](Object.assign({},tracked,{runtime:'VirtualDesktop'})) && ui.HIDE_PARTS[0][1](Object.assign({},tracked,{runtime:'Pimax'})); edit('quadHideFocusEdge',false); const off = $('input-quadEdgeMatch').disabled && [...fold.querySelectorAll('.why:not([hidden])')].some(w => w.textContent.includes('Hide the focus edge')); edit('quadHideFocusEdge',hide); edit('quadViews',provider);
        check('The parts of Hide the focus edge sit under Advanced, greyed out while it is off; only those that can work are open (not the glide on Quest 3 VD)',$('setting-quadEdgeMatch').closest('details') === fold && fold.contains($('setting-quadBandMatchColor')) && counted && vd && off && ui.profile.quadEdgeBlend === blend);
        // Every part says why it is greyed out: the glide needs an eye-tracked focus, Steady periphery needs Periphery stability.
        const why = (k,q) => { const f = ui.fields.find(x => x.path === k); return f.condition(q) ? null : [].concat(typeof f.why === 'function' ? f.why(q) : f.why); };
        const fixed = Object.assign({},p,{quadViews:'QuadViewsFoveated',quadViewsLayerDirectory:'',quadHideFocusEdge:true,gaze:'Fixed',peripheryStability:false,runtime:'Pimax',desktop:false}), hideOff = Object.assign({},fixed,{quadHideFocusEdge:false});
        const glide = why('quadGazeGlideMs',fixed), history = why('quadKeepHistoryOnSaccade',fixed);
        check('Smooth small moves and Steady periphery through eye jumps say why they are greyed out',glide?.[0] === 'Needs eye tracking.' && history?.[0] === 'Turn on Periphery stability first.' && history[1] === 'peripheryStability'
          && parts.every(k => why(k,hideOff)?.[0] === 'Turn on Hide the focus edge first.')); }
      // The light fixes: a tab of their own under Color and vision, three switches on for a new profile, each on its own, with any Quad Views provider.
      { const provider = ui.profile.quadViews, parts = ['evenLightsCity','evenLightsStars','evenLightsSun'], usable = k => !$('input-'+k).disabled, fresh = parts.every(k => ui.profile[k] === true), dot = () => groupOn('lights',ui.profile);
        const why = k => { const f = ui.fields.find(x => x.path === k); return [].concat(typeof f.why === 'function' ? f.why(ui.profile) : f.why)[0]; };
        edit('quadViews','PimaxNative'); const native = parts.every(usable) && dot(); edit('evenLightsCity',false); const alone = parts.every(usable) && dot(); edit('evenLightsStars',false); edit('evenLightsSun',false); const off = !dot();
        parts.forEach(k => edit(k,true)); edit('quadViews','None'); const none = !parts.some(usable) && !dot() && parts.every(k => why(k) === 'Turn on Quad Views first.'); edit('quadViews',provider);
        check('The light fixes are three switches on a tab of their own, on, each on its own, for every Quad Views provider, and say what they wait for',parts.every(k => $('group-lights').contains($('setting-'+k)) && !$('setting-'+k).closest('details')) && $('group-lights').querySelectorAll('.setting').length === 3 && fresh && native && alone && off && none); }
      // Compare: no picture is loaded or shown until it is opened; then the same moment off and on, one slider between them, and back to the button.
      { const buttons = [...document.querySelectorAll('.compare-open')], compared = Object.keys(UI.settings).filter(k => UI.settings[k].compare), dialog = $('compareDialog'), range = $('compareRange');
        check('Compare stands beside the settings with pictures, and nothing is loaded before it is opened',buttons.length === compared.length && compared.length >= 2 && buttons.every(b => compared.includes(b.dataset.compare) && $('setting-'+b.dataset.compare).contains(b) && !b.getAttribute('aria-expanded')) && !dialog.open && !$('compare-off').getAttribute('src'));
        for (const b of buttons) {
          b.click(); const pictures = [$('compare-off'),$('compare-on')]; await Promise.all(pictures.map(i => i.decode()));
          const same = pictures[0].naturalWidth > 1000 && pictures[0].naturalWidth === pictures[1].naturalWidth && pictures[0].naturalHeight === pictures[1].naturalHeight, shown = at => { range.value = at; range.dispatchEvent(new Event('input',{bubbles:true})); return $('compareStage').style.getPropertyValue('--at'); };
          check('Compare shows both pictures of '+b.dataset.compare+' with one slider',dialog.open && same && pictures.every(i => i.alt) && $('compareTitle').textContent === UI.settings[b.dataset.compare].name && $('compareNote').textContent && shown(20) === '20%' && shown(80) === '80%' && document.activeElement === range);
          $('compareClose').click(); check('Compare closes',!dialog.open); } }
      // Low-memory frame generation: with the other memory helpers, on, for normal frame generation only, and it says why it waits.
      { const before = ['quadViews','frameGen','frameGenFoveated'].map(k => [k,ui.profile[k]]), f = ui.fields.find(x => x.path === 'frameGenLowMemory'), why = () => [].concat(f.why(ui.profile))[0], usable = () => !$('input-frameGenLowMemory').disabled;
        const isOn = ui.profile.frameGenLowMemory === true; edit('frameGen','Off'); const waits = !usable() && why() === 'Turn on Frame generation first.'; edit('quadViews','QuadViewsFoveated'); edit('frameGen','Nvidia'); edit('frameGenFoveated',false); const normal = usable();
        edit('frameGenFoveated',true); const foveated = !usable() && why() === 'Foveated frame generation already saves this memory.'; before.forEach(([k,v]) => edit(k,v));
        check('Low-memory frame generation is a memory helper, on by default, for normal frame generation only, and says what it waits for',$('group-helpers').contains(f.element) && isOn && waits && normal && foveated,[isOn,waits,normal,foveated].join()); }
      // DLSS improvements: one switch on the DLSS card beside the presets, its five parts in its fold, greyed out while it
      // is off (saying why) and counted by it; each part runs on its own: Wing vapour trails alone, with Canopy frame and aircraft
      // trails off, stays usable and counted.
      { const fold = $('more-dlss'), parts = ui.DLSS_PARTS;
        const keep = ['engineOptimizations','desktop','dlssImprovements',...parts], was = Object.fromEntries(keep.map(k => [k, ui.profile[k]]));
        const whyOf = k => { const f = ui.fields.find(x => x.path === k); return [].concat(typeof f.why === 'function' ? f.why(ui.profile) : f.why)[0]; };
        ui.profile.desktop = false; ui.invalidate(); edit('engineOptimizations',true); edit('dlssImprovements',false);
        const off = parts.length === 5 && parts.every(k => $('setting-'+k).closest('details') === fold && $('input-'+k).disabled && whyOf(k) === 'Turn on DLSS improvements first.');
        edit('dlssImprovements',true); parts.forEach(k => edit(k,false)); edit('dlssEdgeRepairEffects',true);
        const alone = parts.every(k => !$('input-'+k).disabled) && !ui.profile.dlssEdgeRepair && ui.profile.dlssEdgeRepairEffects;
        const master = !$('setting-dlssImprovements').closest('details') && $('setting-dlssImprovements').parentElement === $('setting-peripheryDlssPreset').parentElement;
        for (const k of [...parts,'dlssImprovements','engineOptimizations']) edit(k,was[k]); ui.profile.desktop = was.desktop; ui.invalidate();
        check('DLSS improvements: one switch beside the DLSS presets, its five parts under Advanced, greyed out while it is off, each usable on its own',off && alone && master);
        // The parts, their labels and help come from C# (DlssParts.All, window.dcsCatalog); the labels name the trouble.
        check('DLSS improvements\' parts come from the app\'s list with labels that name the trouble; every part on by default (DLSS auto exposure too, as in 0.7.4); auto exposure says that it applies at the next mission',window.dcsCatalog?.dlssParts?.length === 5 && parts.join() === 'dlssEdgeRepair,dlssLightMotion,dlssEdgeRepairEffects,dlssEdgeRepairGlass,dlssAutoExposure'
          && ['Canopy frame and aircraft trails','Light and afterburner trails','Wing vapour trails','Cockpit glass trails','DLSS auto exposure'].every((l,i) => $('setting-'+parts[i]).textContent.includes(l))
          && !$('panel-dlss').textContent.includes('Remove edge trails') && !$('panel-dlss').textContent.includes('rain on the canopy')
          && window.dcsCatalog.dlssParts.every(x => x.default)
          && $('more-dlssAutoExposure').textContent === 'Applies at the next mission.'
          && parts.filter(k => k !== 'dlssAutoExposure').every(k => !$('setting-'+k).textContent.includes('next mission'))); }
      // Fix canopy and aircraft trails (when that part runs): right under Canopy frame and aircraft trails, greyed out with
      // what to turn on, usable while that part runs.
      { const keep = ['desktop','dlssImprovements','dlssEdgeRepair'], was = Object.fromEntries(keep.map(k => [k, ui.profile[k]]));
        const f = ui.fields.find(x => x.path === 'dlssEdgeRepairLight'), reason = () => [].concat(typeof f.why === 'function' ? f.why(ui.profile) : f.why)[0];
        const under = $('setting-dlssEdgeRepair').nextElementSibling === $('setting-dlssEdgeRepairLight');
        Object.assign(ui.profile,{desktop:false,dlssImprovements:false,dlssEdgeRepair:true}); ui.invalidate(); const offWhy = f.input.disabled && reason() === 'Turn on DLSS improvements first.';
        Object.assign(ui.profile,{dlssImprovements:true,dlssEdgeRepair:false}); ui.invalidate(); const partWhy = f.input.disabled && reason() === 'Turn on Canopy frame and aircraft trails first.';
        ui.profile.dlssEdgeRepair = true; ui.invalidate(); const usable = !f.input.disabled;
        for (const k of keep) { if (was[k] === undefined) delete ui.profile[k]; else ui.profile[k] = was[k]; } ui.invalidate();
        check('Fix canopy and aircraft trails sits right under its part and says what to turn on while greyed out',under && offWhy && partWhy && usable && $('label-dlssEdgeRepairLight').textContent === 'Fix canopy and aircraft trails'); }
      // The graphics savings say that the picture stays the same, those that show something say what.
      { const exact = ['engineFastShaderPaths','engineBillboardSpread','engineBillboardPack','engineTreeCull','engineAsubGpuGrid','engineIdleEffectSkip','engineEmptyItemSkip','engineComputeCull'], quiet = exact.filter(k => !/same picture/i.test($('facts-'+k)?.textContent+$('help-'+k).textContent));
        check('Every graphics saving that changes nothing in the picture says so'+(quiet.length ? ' ('+quiet.join(', ')+')' : ''),!quiet.length && $('help-engineBillboardSpread').textContent.includes('shadows') && $('facts-engineComputeCull').textContent.includes('156 MB')); }
      { const contents = $('packageCard').querySelector('details.package-contents'), closed = !contents.open;
        check('The diagnostic package says when to create it and, folded, what is in it',closed && $('packageCard').querySelector('p').textContent.includes('before DCS starts again') && contents.textContent.includes('dcs.log') && contents.textContent.includes('<user>')); }
      check('No setting, group or page is called experimental',!/experimental/i.test($('pages').textContent) && !/experimental/i.test(JSON.stringify(ui.UI)));
      // DLSS off in DCS: the DLSS tab says so by itself, before anything on it is turned on; DLAA counts as on, and
      // settings that were not read say nothing. The settings stay editable.
      { const was = {desktop:ui.profile.desktop, nr:ui.profile.neuralRendering, sr:ui.profile.foveatedDlss, on:ui.profile.dlssImprovements}, inventory = ui.state.inventory, kept = inventory?.dcsSettings;
        Object.assign(ui.profile,{desktop:false,neuralRendering:false,foveatedDlss:false,dlssImprovements:false});
        const says = values => { inventory.dcsSettings = values; ui.invalidate(); return need('dlss'); };
        const off = says({'graphics.Upscaling':'"OFF"','graphics.AA':'"OFF"'}), usable = !$('input-dlssImprovements').disabled, dlaa = says({'graphics.Upscaling':'"OFF"','graphics.AA':'"DLAA"'}),
          on = says({'graphics.Upscaling':'"DLSS"','graphics.AA':'"DLAA"'}), fsr = says({'graphics.Upscaling':'"FSR"','graphics.AA':'"TAA"'}), unread = says({});
        inventory.dcsSettings = kept; Object.assign(ui.profile,{desktop:was.desktop,neuralRendering:was.nr,foveatedDlss:was.sr,dlssImprovements:was.on}); ui.invalidate();
        check('The DLSS tab says when DLSS is off in DCS, and only then',off.startsWith('DLSS is off in DCS') && usable && fsr === off && !dlaa && !on && !unread);
        // Optimizations only keeps DLSS 5 in the profile for the next VR flight, but does not run it: DCS's DLSS stays off.
        Object.assign(ui.profile,{desktop:true,neuralRendering:true}); const monitor = says({'graphics.Upscaling':'"OFF"','graphics.AA':'"OFF"'});
        // Changed in the running DCS: the poll brings the new values, and the note goes without an edit here.
        Object.assign(ui.profile,{desktop:false,neuralRendering:false}); const before = says({'graphics.Upscaling':'"OFF"','graphics.AA':'"OFF"'}); ui.takeDcsSettings?.({'graphics.Upscaling':'"OFF"','graphics.AA':'"DLAA"'}); const polled = need('dlss');
        inventory.dcsSettings = kept; Object.assign(ui.profile,{desktop:was.desktop,neuralRendering:was.nr,foveatedDlss:was.sr,dlssImprovements:was.on}); ui.invalidate();
        check('The DLSS note also shows with Optimizations only while the profile keeps DLSS 5',monitor === off);
        check('DLSS turned on in the running DCS takes the note away',before === off && !polled); }
      // A subheading goes with its settings: Head angle has none on a Pimax headset.
      { const orphans = () => [...document.querySelectorAll('.rows-head')].filter(h => { if (h.hidden) return false; for (let e = h.nextElementSibling; e && !e.classList.contains('rows-head'); e = e.nextElementSibling) if (e.classList.contains('setting') && !e.hidden) return false; return true; }).map(h => h.textContent);
        check('No subheading stands without a setting'+(orphans().length ? ' ('+orphans().join(', ')+')' : ''),!orphans().length); }
      check('Focus width and height do not call a share of the view Pimax Play\'s number',['pimaxHorizontalFov','pimaxVerticalFov'].every(k => !/Pimax/.test($('help-'+k).textContent) && $('help-'+k).textContent.includes('of the view’s')));
      // Red-out: greyed out unless G vision does the full effect (Full, or Auto with DCS's G-EFFECT read as None; not read,
      // the engine's Auto complements DCS: REVIEW_R5 #11) (options review 2026-12-02).
      { const was = {g:ui.profile.gVision, mode:ui.profile.gVisionMode, desktop:ui.profile.desktop}, editable = () => !$('input-gVisionRedout').disabled;
        const settings = ui.state.inventory?.dcsSettings, hadKey = settings && 'difficulty.geffect' in settings, wasG = settings?.['difficulty.geffect'];
        const setG = v => { if (!settings) return; if (v === undefined) delete settings['difficulty.geffect']; else settings['difficulty.geffect'] = v; };
        Object.assign(ui.profile,{gVision:true,desktop:false,gVisionMode:'Complement'}); ui.invalidate(); const complement = editable(), whyComplement = $('why-gVisionRedout')?.textContent ?? '';
        ui.profile.gVisionMode = 'Full'; ui.invalidate(); const full = editable();
        ui.profile.gVisionMode = 'Auto'; setG(undefined); ui.invalidate(); const autoUnread = editable(), why = $('why-gVisionRedout')?.textContent ?? '';
        setG('"none"'); ui.invalidate(); const autoNone = editable();
        setG('"realistic"'); ui.invalidate(); const autoRealistic = editable(), whyRealistic = $('why-gVisionRedout')?.textContent ?? '';
        setG(hadKey ? wasG : undefined);
        Object.assign(ui.profile,{gVision:was.g,gVisionMode:was.mode,desktop:was.desktop}); ui.invalidate();
        check('Red-out is greyed out with Complement and with Auto while DCS\x27s G-EFFECT is not read or not None, saying what to choose; editable with Full and with Auto at None',
          !complement && full && !autoUnread && why.startsWith('Set DCS G effect to Full first.') && whyComplement.startsWith('Set DCS G effect to Full first.')
          && (!settings || autoNone && !autoRealistic && whyRealistic.startsWith('Set DCS G effect to Full, or G-EFFECT to None in DCS.'))); }
      ui.navigate('framegen'); const refreshInput = getComputedStyle($('input-headsetRefreshHz')).minHeight, row = getComputedStyle($('setting-headsetRefreshHz'));
      ui.navigate('dcs'); const pathInput = getComputedStyle($('input-dcs')).minHeight;
      check('Density: 34 px controls and 12 px setting rows at 1320 x 920',innerWidth === 1320 && refreshInput === '34px' && pathInput === '34px' && row.paddingTop === '12px' && row.paddingBottom === '12px'); }
    // In-flight keys: click the field, press the combination.
    ui.navigate('dlss'); { const nrKey = $('input-neuralToggleKey'), before = ui.profile.neuralToggleKey, note = path => $('keynote-'+path);
      check('The DLSS 5 key only shows its key as it reads: Bind & Sound beside it assigns it',ui.fields.find(f => f.path === 'neuralToggleKey').type === 'hotkey' && nrKey.tagName === 'DATA' && nrKey.textContent === ui.keyLabel(ui.parseKey(before)) && $('combo-neuralToggleKey').textContent === 'Bind & Sound');
      nrKey.click(); check('Clicking the key itself does nothing',!$('comboDialog').open && ui.profile.neuralToggleKey === before);
      { const said = await bind('neuralToggleKey',75,0); check('A letter without a modifier is refused',said.includes('needs Ctrl') && ui.profile.neuralToggleKey === before,said); }
      { const said = await bind('neuralToggleKey',115,2); check('A Windows combination is refused',said.includes('used by Windows') && ui.profile.neuralToggleKey === before,said); }
      { const said = await bind('neuralToggleKey',75,3); check('Ctrl+Alt+K is saved as virtual-key:modifiers, with no combination',said === '' && ui.profile.neuralToggleKey === '75:3' && nrKey.textContent === 'Ctrl+Alt+K' && note('neuralToggleKey').textContent === 'Works while DCS is in front.',said); }
      { const said = await bind('diagnosticOverlayKey',75,3); check('The other in-flight key cannot take the same combination',said.includes('Ctrl+Alt+K is already used by the DLSS 5 key') && ui.profile.diagnosticOverlayKey !== '75:3',said); }
      { const said = await bind('neuralToggleKey',120,3); check('Ctrl+Alt with F9 stays reserved',said.includes('reserved by Engine Optimizations') && ui.profile.neuralToggleKey === '75:3',said); }
      { const panelKey = ui.profile.diagnosticOverlayKey; await bind('neuralToggleKey',75,7); await bind('diagnosticOverlayKey',75,6);
        const notes = ['neuralToggleKey','diagnosticOverlayKey'].map(note), said = notes.map(n => n.textContent).join(' ');
        check('The same key with Alt beside one with Ctrl+Alt is accepted, with a note under both that AltGr works the other too',ui.profile.neuralToggleKey === '75:7' && ui.profile.diagnosticOverlayKey === '75:6'
          && notes.every(n => n.classList.contains('warn') && n.textContent.includes('AltGr')),said);
        edit('diagnosticOverlayKey',panelKey); }
      await bind('neuralToggleKey',76,1); check('A DCS default binding is accepted with a note',ui.profile.neuralToggleKey === '76:1' && note('neuralToggleKey').classList.contains('warn') && note('neuralToggleKey').textContent.includes('DCS also uses Ctrl+L'));
      await openBind('neuralToggleKey'); $('comboOn').click(); const dimmed = $('comboBody').inert && $('comboOnText').textContent === 'Off' && $('comboLead').textContent.startsWith('Not assigned'); $('comboSave').click(); await until(() => !$('comboDialog').open);
      check('The switch at Off leaves the key not assigned, and the page says so',dimmed && ui.profile.neuralToggleKey === 'Off' && nrKey.textContent === 'Not assigned' && nrKey.classList.contains('unset'));
      await openBind('neuralToggleKey'); const waits = !$('comboOn').checked && $('comboInputs').children.length === 2; $('comboOn').click(); $('comboSave').click(); await until(() => !$('comboDialog').open);
      check('Turned on again it has the key it had',waits && ui.profile.neuralToggleKey === '76:1' && nrKey.textContent === 'Ctrl+L' && !nrKey.classList.contains('unset'));
      ui.profile.neuralToggleKey = 'Ctrl+Alt+Shift+F10'; ui.invalidate(); ui.showProfile();
      check('A key saved by an earlier version still shows and works',nrKey.textContent === 'Ctrl+Alt+Shift+F10' && ui.parseKey(ui.profile.neuralToggleKey).join(':') === '121:7');
      // A legacy spelling no other key or Engine Optimizations holds, so the recording is accepted and ends.
      ui.profile.neuralToggleKey = 'Ctrl+Shift+F12'; ui.invalidate(); ui.showProfile();
      await bind('neuralToggleKey',123,5); check('Saving the same key keeps the saved spelling', ui.profile.neuralToggleKey === 'Ctrl+Shift+F12' && nrKey.textContent === 'Ctrl+Shift+F12' && $('keynote-neuralToggleKey').textContent === '');
      edit('neuralToggleKey','75:3'); const reset = $('default-neuralToggleKey');
      check('A changed key offers Default, which brings back its default key',!reset.hidden && (reset.click(), ui.profile.neuralToggleKey === 'Ctrl+Shift+F12' && reset.hidden && nrKey.textContent === 'Ctrl+Shift+F12'));
      ui.profile.neuralToggleKey = before; ui.invalidate(); ui.showProfile(); }
    // Combinations of buttons and keys: made in their dialog, saved for this PC, and shown in place of the bridge key.
    ui.navigate('keys'); { const combo = window.comboEditor, key = $('input-engineToggleKey'), before = ui.profile.engineToggleKey, wasF20 = ui.profile.neuralToggleKey, wasOn = ui.profile.engineOptimizations, dialog = $('comboDialog');
      ui.profile.engineOptimizations = true; ui.invalidate();
      const stick = '{0A0A0A0A-0000-0000-0000-000000000001}', say = () => $('comboStatus').textContent;
      const feed = (input, down) => ui.request('bindings',{step:'press',input,down}), button = b => ({deviceGuid:stick,deviceName:'Demo Stick',button:b});
      $('combo-engineToggleKey').click(); await until(() => combo.devices.length === 2);
      check('Bind & Sound opens with the devices listed, the key it has and On',dialog.open && $('comboOn').checked && combo.inputs.map(i => i.key).join() === '18,16,122' && $('comboDevice').options.length === 3 && !$('comboSave').disabled && $('comboRemove').hidden);
      $('comboRecord').click(); await until(() => combo.mode === 'record');
      const leaked = new KeyboardEvent('keydown',{keyCode:17,key:'Control',bubbles:true,cancelable:true}); $('comboRecord').dispatchEvent(leaked);
      await feed({key:17},true); await feed(button(36),true); await until(() => say().includes('button 37')); const live = say(); await feed(button(36),false); await until(() => !combo.mode);
      check('Record takes everything held together, shows it live and keeps the keys from the page',leaked.defaultPrevented && live.includes('Ctrl + Demo Stick: button 37') && combo.inputs.length === 2);
      $('comboLast').click(); await until(() => combo.mode === 'last'); await feed(button(1),true); await feed(button(63),true); await until(() => say().includes('button 64')); await feed(button(1),false); await until(() => !combo.mode); await feed(button(63),false);
      check('Record last only keeps what a controller makes of its own modifier, not the modifier',combo.inputs.length === 1 && combo.inputs[0].button === 63);
      $('comboRecord').click(); await until(() => combo.mode === 'record'); await feed({key:17},true); await feed(button(36),true); await until(() => say().includes('button 37')); await feed(button(36),false); await feed({key:17},false); await until(() => !combo.mode);
      $('comboShow').click(); await until(() => combo.mode === 'show'); await feed({deviceGuid:stick,deviceName:'Demo Stick',hat:0,direction:'Up'},true); await until(() => $('comboShown').textContent.includes('hat 1 up'));
      check('Show what I press says which button of which device it is and picks it in the lists, and adds nothing',combo.inputs.length === 2 && $('comboDevice').value === stick && $('comboInput').value === 'h0:Up');
      $('comboAddListed').click(); await feed({deviceGuid:stick,deviceName:'Demo Stick',hat:0,direction:'Up'},false); $('comboShow').click(); await until(() => !combo.mode);
      check('Add takes the one shown',combo.inputs.length === 3 && say() === 'Added Demo Stick: hat 1 up.' || combo.inputs.length === 3 && $('comboInputs').children[2].textContent.includes('Demo Stick: hat 1 up'));
      $('comboAddListed').click(); check('The same one twice is refused',combo.inputs.length === 3 && say().includes('already in the combination'));
      $('comboInput').value = 'b30'; $('comboAddListed').click();
      check('A button chosen from the lists is added, and four is the most',combo.inputs.length === 4 && combo.inputs[3].button === 30 && $('comboAddListed').disabled);
      $('comboInputs').querySelector('[data-combo-remove="2"]').click(); check('× takes one out',combo.inputs.length === 3 && combo.inputs[2].button === 30);
      const slots = [...$('comboSounds').querySelectorAll('select')], silent = slots.length === 2 && slots.every(s => s.value === '') && [...$('comboSounds').querySelectorAll('[data-sound-test]')].every(b => b.disabled);
      slots[0].value = 'rising'; slots[0].dispatchEvent(new Event('change',{bubbles:true}));
      window.soundFixture = window.offlineFixture.invalidRuntimePath; await combo.browseSound('off'); const refused = say().includes('not a WAV file') && !combo.sounds.off;
      window.soundFixture = window.offlineFixture.soundPath; await combo.browseSound('off'); window.soundFixture = null;
      check('Sound: On and Off each have one, none at first; the pilot\x27s own WAV is copied and anything else refused',silent && refused && combo.sounds.on === 'rising' && combo.sounds.off === 'file:My sound.wav' && $('comboSounds').querySelectorAll('select')[1].selectedOptions[0].textContent === 'My sound' && $('comboSoundNote').textContent.includes('confirms'));
      $('comboSave').click(); await until(() => !dialog.open);
      check('Save writes the bridge key with the combination\x27s modifiers and shows the combination',!dialog.open && ui.profile.engineToggleKey === '129:1' && key.textContent === 'Ctrl + Button 37 + 31' && $('keynote-engineToggleKey').textContent === 'Demo Stick' && $('toastText').textContent === 'Saved. Launch DCS applies the changes.');
      await until(() => window.keyLights.watching()); await window.keyLights.look();
      await feed({key:17},true); await feed(button(30),true); await sleep(200); const early = key.classList.contains('pressed'); await feed(button(36),true); await until(() => key.classList.contains('pressed'));
      const shines = key.classList.contains('pressed') && document.querySelectorAll('.hotkey-value.pressed').length === 1; await feed(button(36),false); await feed(button(30),false); await feed({key:17},false); await until(() => !key.classList.contains('pressed'));
      check('A combination lights up its key while it is held, never half of it, and goes dark when let go',!early && shines && !key.classList.contains('pressed'));
      $('combo-neuralToggleKey').click(); await until(() => combo.devices.length === 2);
      $('comboClear').click(); for (const [device,input] of [[stick,'b30'],['keyboard','k17'],[stick,'b36']]) { $('comboDevice').value = device; $('comboDevice').dispatchEvent(new Event('change')); $('comboInput').value = input; $('comboAddListed').click(); }
      const atOnce = say(); $('comboSave').click(); check('A combination already in use is refused, whatever its order, and says at once which key has it',dialog.open && atOnce === say() && say().endsWith(' is already used by the Engine Optimizations key. Change or remove it there first.') && ui.profile.neuralToggleKey === wasF20);
      $('comboCancel').click(); check('Cancel changes nothing',!dialog.open && ui.profile.neuralToggleKey === wasF20);
      $('combo-engineToggleKey').click(); await until(() => combo.devices.length === 2);
      check('Opened again it holds the combination with its sounds and offers to remove it',combo.inputs.length === 3 && combo.sounds.on === 'rising' && combo.sounds.off === 'file:My sound.wav' && !$('comboRemove').hidden);
      $('comboRemove').click(); await until(() => !dialog.open);
      check('Remove brings back the default key',!dialog.open && ui.profile.engineToggleKey !== '129:1' && !key.textContent.includes('Button'));
      check('Without a sound a key alone is no combination: the profile holds the key',ui.profile.engineToggleKey === '122:6');
      $('combo-engineToggleKey').click(); await until(() => combo.devices.length === 2); const alone = !combo.sounds.on; $('comboClear').click(); $('comboDevice').value = stick; $('comboDevice').dispatchEvent(new Event('change')); $('comboInput').value = 'b12'; $('comboAddListed').click();
      const back = combo.sounds.on === 'rising' && combo.sounds.off === 'file:My sound.wav'; $('comboSave').click(); await until(() => !dialog.open);
      check('Another combination has the sounds of the one removed; a key alone shows none',alone && back && key.textContent === 'Button 13');
      $('default-engineToggleKey').click(); $('combo-engineToggleKey').click(); await until(() => combo.devices.length === 2); $('comboClear').click(); $('comboDevice').value = stick; $('comboDevice').dispatchEvent(new Event('change')); $('comboInput').value = 'b14'; $('comboAddListed').click();
      const afterDefault = combo.sounds.on === 'rising'; $('comboSounds').querySelectorAll('select').forEach(s => { s.value = ''; }); ['on','off'].forEach(id => { const s = $('comboSounds').querySelector(`[data-sound="${id}"]`); s.value = ''; s.dispatchEvent(new Event('change',{bubbles:true})); });
      $('comboSave').click(); await until(() => !dialog.open); $('combo-engineToggleKey').click(); await until(() => combo.devices.length === 2);
      check('They are back after Default too, and No sound stays so',afterDefault && combo.inputs[0].button === 14 && !Object.keys(combo.sounds).length); $('comboRemove').click(); await until(() => !dialog.open);
      const panelOff = $('combo-diagnosticOverlayKey').disabled; $('combo-diagnosticOverlayKey').disabled = false; $('combo-diagnosticOverlayKey').click(); await until(() => combo.devices.length === 2); check('The headset panel key has a sound for On and one for Off, as the others',[...$('comboSounds').querySelectorAll('select')].map(s => s.dataset.sound).join() === 'on,off' && $('comboSoundNote').textContent.includes('confirms')); $('comboCancel').click(); $('combo-diagnosticOverlayKey').disabled = panelOff;
      edit('engineToggleKey','129:0'); check('A bridge key without a combination on this PC says so',key.textContent === 'F18' && $('keynote-engineToggleKey').textContent.includes('No combination on this PC'));
      ui.profile.engineToggleKey = before; ui.profile.engineOptimizations = wasOn; ui.invalidate(); ui.showProfile(); }
    { const engine = ['engineOptimizations','engineShaderTimeCache','enginePartitionBoost','engineTimerRefreshUs','engineDiagnosticHooks'].map(p => ui.fields.find(f => f.path === p));
      check('DCS engine optimizations sit on their own page, off by default, both measured optimizations on, the parts in the Individual optimizations fold, the rest under Developer options',engine.every(f => f && f.page === 'engine') && ui.profile.engineOptimizations === false && ui.profile.engineShaderTimeCache === true && ui.profile.enginePartitionBoost === true && ui.profile.engineShadowInstancing === true && ui.profile.engineFrameHeap === true && ui.profile.engineTaskQueueClock === true && ui.profile.engineCostWeights === true && ui.profile.engineBeeps === true && ui.profile.engineModelAllocator === true && ui.profile.engineTextureDedupe === true && ui.profile.engineEffectBufferSkip === true && ui.profile.engineStateFilter === true && ui.profile.engineFastShaderPaths === true && ui.profile.engineBillboardSpread === true && ui.profile.engineBillboardPack === true && ui.profile.engineTreeCull === true && ui.profile.engineAsubGpuGrid === true && ui.profile.engineIdleEffectSkip === true && ui.profile.engineShadowRecorder === true && ui.profile.engineGBufferRecorder === true && ui.profile.enginePlainCounter === true && ui.profile.engineTimerRefreshUs === 1000 && ui.profile.engineDiagnosticHooks === false && $('setting-engineShaderTimeCache').closest('details') === $('setting-engineGBufferRecorder').closest('details') && !$('setting-engineOptimizations').closest('details') && $('setting-engineTimerRefreshUs').closest('details') && $('setting-engineDiagnosticHooks').closest('details') && $('setting-engineDevMode').closest('details') === $('setting-engineTimerRefreshUs').closest('details') && $('setting-engineBeeps').closest('details') && ui.profile.engineDevMode === false && $('engineSuite').disabled); }
    { const paths = ['engineWaterSkip','engineIdleEffectSkip'], fs = paths.map(p => ui.fields.find(f => f.path === p)), ws = fs[0];
      const base = {...ui.profile,engineOptimizations:true,desktop:false,quadViews:'QuadViewsFoveated',quadViewsLayerDirectory:'',frameGen:'Off'};
      const why = p => [].concat(typeof ws.why === 'function' ? ws.why(p) : ws.why)[0];
      // Three views ([Views] ThreeViews) is parked since 0.7 (artefacts in the headset): no control, the profile key is ignored.
      check('0.7 engine options: toggles on the Engine page, Skip hidden water off and Skip unused effects on by default, live, and Three views has no control',fs.every(f => f && f.type === 'toggle' && f.page === 'engine') && ui.profile.engineWaterSkip === false && ui.profile.engineIdleEffectSkip === true
        && !ui.fields.some(f => f.path === 'engineThreeViews') && !$('setting-engineThreeViews')
        && why({...base,engineOptimizations:false}) === 'Turn on Engine Optimizations first.'
        && fs.every(f => f.condition(base) && !f.condition({...base,engineOptimizations:false}))); }
    { const lists = $('setting-engineRecordersEmulatedLists');
      check('Multi-threading without driver support: on the Engine page, automatic by default (on only with AMD-only or Intel-only graphics), hidden on NVIDIA with command lists (also while on), not live',lists && ui.fields.find(f => f.path === 'engineRecordersEmulatedLists').page === 'engine' && ui.profile.engineRecordersEmulatedLists == null && $('input-engineRecordersEmulatedLists').checked === Boolean(ui.state?.gpu?.autoEmulatedLists ?? ui.state?.gpu?.amdOnly) && !lists.querySelector('.tag') && (ui.state?.gpu?.amdOnly || lists.hidden) && !(ui.state?.liveFields || []).includes('engineRecordersEmulatedLists')); }
    { const prewarm = $('setting-engineShaderCachePrewarm'), threads = $('setting-engineShaderCompileWorkers');
      check('Shader preparation sits in the Engine page\'s Advanced fold: menu prep on, Auto threads by default, not live',prewarm && threads && prewarm.closest('details') && prewarm.closest('details') === threads.closest('details') && !prewarm.closest('[data-dev]') && ui.profile.engineShaderCachePrewarm === true && ui.profile.engineShaderCompileWorkers === 0 && !(ui.state?.liveFields || []).some(p => p.startsWith('engineShader')));
      const box = document.createElement('div');
      box.innerHTML = ui.engineShaderRows({state:'warming',done:120,total:200},{files:200,bytes:31457280,dcsRunning:true});
      const warm = box.querySelector('#engineWarmup'), clear = box.querySelector('#engineClearCache');
      check('While DCS warms up: one line and a thin bar; the cache row cannot be cleared while DCS runs',warm?.textContent === 'Shader warm-up: 120 of 200 ready' && warm.querySelector('progress')?.value === 120 && box.querySelector('#engineCacheRow span').textContent === 'Shader cache: 200 variants, 30 MB' && clear?.disabled);
      box.innerHTML = ui.engineShaderRows(null,{files:0,bytes:0,dcsRunning:false});
      check('Warm-up done or idle: no warm-up row; an empty cache says so',!box.querySelector('#engineWarmup') && box.querySelector('#engineCacheRow span').textContent === 'Shader cache: empty' && box.querySelector('#engineClearCache').disabled);
      box.innerHTML = ui.engineShaderRows(null,{files:3,bytes:1048576,dcsRunning:false});
      check('With DCS closed the cache can be cleared',!box.querySelector('#engineClearCache').disabled && box.querySelector('#engineCacheRow span').textContent === 'Shader cache: 3 variants, 1.0 MB');
      ui.engineShaderRows(null,null); }
    { const f = ui.fields.find(f => f.path === 'boostPrefetch');
      check('The terrain prefetch fix is an Engine Optimizations field, Skip by default and gone from CPU Boost',f && f.page === 'engine' && ui.profile.boostPrefetch === 'Skip' && $('setting-boostPrefetch').closest('details') === $('setting-engineGBufferRecorder').closest('details') && !document.querySelector('#page-boost [id="setting-boostPrefetch"]')); }
    { const was = ui.profile.engineOptimizations; edit('engineOptimizations',true); ui.navigate('engine'); const k = $('input-engineToggleKey');
      check('The engine optimizations switch has a key of its own, Alt+Shift+F11 by default',ui.fields.find(f => f.path === 'engineToggleKey').type === 'hotkey' && ui.profile.engineToggleKey === '122:6' && k.textContent === 'Alt+Shift+F11');
      const said = await bind('engineToggleKey',120,3); check('The module test keys (Ctrl+Alt+F9 to F12) are refused for the switch',said.includes('reserved by Engine Optimizations') && ui.profile.engineToggleKey === '122:6');
      edit('engineOptimizations',was); }
    { const was = {pupilShift:ui.profile.pupilShift, quadViews:ui.profile.quadViews, gaze:ui.profile.gaze, engine:ui.profile.engineOptimizations}; edit('engineOptimizations',true);
      edit('pupilShift',true); edit('quadViews','PimaxNative'); edit('gaze','EyeTracked'); ui.navigate('pupil'); const k = $('input-pupilShiftToggleKey');
      check('Pupil shift has its own tab, with its key (Ctrl+Shift+F10)',page === 'pupil' && !need('pupil') && ui.fields.find(f => f.path === 'pupilShiftToggleKey').type === 'hotkey' && ui.profile.pupilShiftToggleKey === '121:5' && k.textContent === 'Ctrl+Shift+F10');
      { const on = ui.profile.engineOptimizations; edit('engineOptimizations',true); const said = await bind('pupilShiftToggleKey',122,6); check('The pupil shift switch refuses a key another switch uses',said.includes('already used by the ') && ui.profile.pupilShiftToggleKey === '121:5',said); edit('engineOptimizations',on); }
      edit('gaze','Fixed'); ui.navigate('pupil'); check('A fixed focus on the Pimax runtime needs nothing: the layer reads the OpenXR eye gaze',!need('pupil'));
      const route = ui.profile.runtime; document.querySelector('#routeMenu [data-route="SboysSteamVr"]').click(); edit('gaze','Fixed'); ui.navigate('pupil');
      check('A fixed focus on the Sboys route needs nothing either: the layer reads the OpenXR eye gaze (0.7.4)',!need('pupil'));
      // The Quest 3 VD route has no eye gaze of its own.
      document.querySelector('#routeMenu [data-route="VirtualDesktop"]').click(); ui.profile.pupilShift = true; ui.invalidate(); ui.navigate('pupil');
      check('With Virtual Desktop the page says why it cannot run',need('pupil') === 'Quest 3 has no eye tracking.');
      document.querySelector(`#routeMenu [data-route="${route}"]`).click();
      edit('gaze',was.gaze); edit('quadViews',was.quadViews); edit('pupilShift',was.pupilShift); edit('engineOptimizations',was.engine); ui.navigate('pupil');
      await until(() => $('pupilStatus').querySelector('.engine-state')); check('The pupil shift status reads the log through the bridge',!!$('pupilStatus').querySelector('.engine-state')); }
    { const was = {on:ui.profile.peripheryStability, quadViews:ui.profile.quadViews, strength:ui.profile.peripheryStabilityStrength, neural:ui.profile.neuralRendering, foveated:ui.profile.foveatedDlss}; ui.navigate('foveation');
      const f = ui.fields.find(x => x.path === 'peripheryStabilityStrength');
      check('Periphery stability is a group on the Quad Views tab, off by default',f.page === 'quad' && $('group-stability').textContent.includes('Periphery stability') && (was.on || f.input.disabled) && ui.fields.find(x => x.path === 'peripheryStability').type === 'toggle');
      edit('peripheryStability',true); edit('quadViews','QuadViewsFoveated'); edit('peripheryStabilityStrength','0.25');
      check('With the bundled Quad Views it needs nothing and its strength is editable',!need('stability') && !f.input.disabled && ui.profile.peripheryStabilityStrength === 0.25);
      // Pimax native needs DLSS 5 and Foveated DLSS off (they force the bundled provider).
      edit('neuralRendering',false); edit('foveatedDlss',false); edit('quadViews','PimaxNative'); check('With Pimax native Quad Views the page says it needs the bundled ones',need('stability').startsWith('Needs the bundled Quad Views.'));
      edit('quadViews',was.quadViews); edit('neuralRendering',was.neural); edit('foveatedDlss',was.foveated); edit('peripheryStabilityStrength',String(was.strength)); edit('peripheryStability',was.on); ui.navigate('foveation'); }
    // Fast head-turn compensation: one switch on a tab of its own, off by default, with nothing to turn on first; hidden with Optimizations only.
    { ui.navigate('edges'); const f = ui.fields.find(x => x.path === 'headTurnCompensation'), g = $('group-edges'), shown = () => $('tab-edges').hidden === false, usable = () => !f.element.classList.contains('inactive') && !f.input.disabled;
      check('Fast head-turn compensation is one switch on its own tab of Picture, off by default, and says what it does in one line',page === 'edges' && !$('page-picture').hidden && $('tab-edges').textContent.trim() === 'Fast head-turn compensation' && ui.profile.headTurnCompensation === false && f.type === 'toggle' && g.textContent.includes('Reduces the black edges you see when you turn your head quickly.') && ui.fields.filter(x => g.contains(x.element)).length === 1);
      const was = {frameGen:ui.profile.frameGen, quadViews:ui.profile.quadViews}, everywhere = [['Off','None'],['Nvidia','QuadViewsFoveated'],['FidelityFx','None']].every(([fg,quad]) => { edit('frameGen',fg); edit('quadViews',quad); return shown() && usable() && !need('edges'); });
      edit('frameGen',was.frameGen); edit('quadViews',was.quadViews);
      check('Fast head-turn compensation works with and without frame generation and Quad Views',everywhere);
      edit('headTurnCompensation',true); check('Fast head-turn compensation on lights its tab',ui.profile.headTurnCompensation === true && $('tab-edges').classList.contains('on')); edit('headTurnCompensation',false);
      const flat = ui.profile.desktop; ui.profile.desktop = true; ui.invalidate(); ui.showProfile(); const hidden = $('tab-edges').hidden && $('group-edges').hidden; ui.profile.desktop = flat; ui.invalidate(); ui.showProfile();
      check('Fast head-turn compensation is not offered with Optimizations only',hidden && shown()); }
    // Depth boost: a card of its own on the Perception page, off by default, with its own switch; it needs the same gaze.
    { const was = {pupilShift:ui.profile.pupilShift, depthBoost:ui.profile.depthBoost, quadViews:ui.profile.quadViews, gaze:ui.profile.gaze, engine:ui.profile.engineOptimizations};
      check('Depth boost is off by default and its settings wait for it',ui.profile.depthBoost === false && ui.profile.depthBoostMax === 1.4 && ui.profile.depthBoostMode === 'Realistic' && ui.profile.depthBoostRealisticMax === 1.25 && $('input-depthBoostMax').disabled && $('setting-depthBoostMax').classList.contains('inactive') && $('input-depthBoostMode').disabled);
      edit('engineOptimizations',true); edit('quadViews','PimaxNative'); edit('gaze','EyeTracked'); edit('pupilShift',true); edit('depthBoost',true); ui.navigate('pupil');
      const k = $('input-depthBoostToggleKey');
      check('Depth boost has its own tab, with its switch as a capture field (Alt+Shift+F10)',$('group-depthboost').closest('#panel-depthboost') && $('setting-depthBoostMinAglM').textContent.includes('Off near the ground')
        && ui.fields.find(f => f.path === 'depthBoostToggleKey').type === 'hotkey' && ui.profile.depthBoostToggleKey === '121:6' && k.textContent === 'Alt+Shift+F10' && !$('input-depthBoostRealisticMax').disabled && $('input-depthBoostMax').disabled);
      { const said = await bind('depthBoostToggleKey',121,5); check('The Depth boost switch refuses the pupil shift switch',said.includes('already used by the Pupil shift key') && ui.profile.depthBoostToggleKey === '121:6',said); }
      check('No transition choice or transition key: the dual camera only moves the depth smoothly',!$('input-depthBoostTransition') && !$('input-depthBoostTransitionKey') && !$('input-ownAircraftTrueDepth').disabled && ui.profile.ownAircraftTrueDepth === true);
      check('Realistic by default: its strength and distances, not Enhanced\'s strength',!$('input-depthBoostRealisticMax').disabled && !$('input-depthBoostFarStartM').disabled && $('input-depthBoostMax').disabled);
      edit('depthBoostRealisticMax','1.6'); check('A Realistic strength beyond ×1.5 is refused',$('setting-depthBoostRealisticMax').classList.contains('invalid')); edit('depthBoostRealisticMax','1.25');
      edit('depthBoostMode','Enhanced'); check('Enhanced: its own strength, Realistic\'s settings wait',!$('input-depthBoostMax').disabled && $('input-depthBoostRealisticMax').disabled && $('input-depthBoostFarFullM').disabled);
      edit('depthBoostMax','2.5'); check('A strength beyond ×2 is refused',$('setting-depthBoostMax').classList.contains('invalid')); edit('depthBoostMax','1.4'); edit('depthBoostMode','Realistic');
      edit('pupilShift',false); edit('gaze','Fixed'); check('Without an eye-tracked gaze Depth boost says it needs it, with the way there',need('depthboost').startsWith('Needs eye tracking.') && $('group-depthboost').querySelector('.group-why [data-reveal=gaze]'));
      edit('gaze',was.gaze); edit('quadViews',was.quadViews); edit('depthBoost',was.depthBoost); edit('pupilShift',was.pupilShift); edit('engineOptimizations',was.engine); ui.navigate('pupil'); }
    { const was = {mode:ui.profile.colorMode, key:ui.profile.colorModeKey}; edit('colorModeKey','Off'); edit('colorMode','Fix'); ui.navigate('visual');
      const row = path => $('setting-'+path);
      check('Color shows only the chosen color mode\'s fine-tuning, and Night vision says what it needs',!row('colorFixSaturation').hidden && row('colorEnhancedSaturation').hidden && need('night').startsWith('Set Color mode to Enhanced first.') && $('group-night').querySelector('.group-why [data-reveal=colorMode]'));
      edit('colorMode','Enhanced'); check('With Enhanced: its own fine-tuning and no note on Night vision',row('colorFixSaturation').hidden && !row('colorEnhancedSaturation').hidden && !need('night').includes('Color mode'));
      { const tab = $('tab-night'), before = [ui.profile.nightVision, ui.profile.glare], dot = (night,glare) => { edit('nightVision',night); edit('glare',glare); return tab.classList.contains('on'); };
        const either = !dot(false,false) && dot(true,false) && dot(false,true); edit('colorMode','Fix'); const waits = !tab.classList.contains('on'); edit('colorMode','Enhanced');
        check('The Night vision and glare tab is marked on with either of its two switches, only with Enhanced',either && waits); edit('nightVision',before[0]); edit('glare',before[1]); }
      edit('colorModeKey','118:6'); check('With a color mode key, still only the chosen mode\'s fine-tuning shows',row('colorFixSaturation').hidden && !row('colorEnhancedSaturation').hidden && $('colorTuneTip').hidden);
      edit('colorMode','Off'); check('With Off, no fine-tuning, and a line says how to get it',row('colorFixSaturation').hidden && row('colorEnhancedSaturation').hidden && !$('colorTuneTip').hidden);
      check('Brightness is in stops, explained in plain words',$('help-colorEnhancedExposureEv').textContent.includes('twice as bright') && !$('setting-colorEnhancedExposureEv').textContent.includes('EV'));
      edit('colorMode',was.mode); edit('colorModeKey',was.key ?? 'Off'); }
    const nrWas = ui.profile.neuralRendering; edit('neuralRendering',true);
    ui.navigate('dlss5'); await until(() => !$('dlssFocusCard').hidden && $('dlssFocus').textContent.includes('No session'));
    check('The DLSS 5 tab says what the last session did with DLSS 5 on the focus area',!$('dlssFocusCard').hidden && $('dlssFocusCard').closest('#panel-dlss5') && $('dlssFocus').textContent.includes('No session'));
    check('Help offers the diagnostic package and the text report',$('export').closest('#page-help') && $('diagnosticPackage').closest('#page-help') && $('diagnosticPackage').textContent.startsWith('Create diagnostic package'));
    ui.navigate('flight'); await until(() => $('ranTable').querySelector('table'));
    check('Last flight shows the set and ran table of the last DCS start, with Copy',$('ranCard').closest('#page-flight') && $('ranTable').querySelector('table') && $('ranTable').textContent.includes('Quad Views') && $('ranTable').textContent.includes('DCS start') && !/not-installed|\.log|no-gaze|OFXR|Cheeky/.test($('ranTable').textContent) && $('copyRan').textContent === 'Copy');
    edit('neuralRendering',false); check('The DLSS 5 status goes while DLSS 5 is off',$('dlssFocusCard').hidden); edit('neuralRendering',nrWas);
    { const was = {quad:ui.profile.quadViews, nr:ui.profile.neuralRendering, sr:ui.profile.foveatedDlss}; edit('quadViews','None'); edit('neuralRendering',false); edit('foveatedDlss',false);
      check('The focus area without Quad Views says once why it is greyed out',$('setting-foveaWidth').classList.contains('inactive') && $('why-foveaWidth').textContent.startsWith('Turn on DLSS 5 or Foveated Super Resolution first.') && !$('why-foveaWidth').hidden && $('why-foveaHeight').hidden);
      edit('quadViews',was.quad); edit('neuralRendering',was.nr); edit('foveatedDlss',was.sr); }
    { const on = [...document.querySelectorAll('.setting:not(.inactive) .switch:checked')].find(x => !x.disabled), color = on && getComputedStyle(on).backgroundColor;
      if (on) on.disabled = true; const busyColor = on && getComputedStyle(on).backgroundColor; if (on) on.disabled = false;
      check('A switch that is on keeps its color while a command runs; only inactive settings grey out',on && busyColor === color); }
    { const cursor = ui.fields.find(f => f.path === 'smoothCursor');
      check('Smooth mouse cursor sits under Frame generation, off by default, and says the click does not move',cursor.page === 'framegen' && cursor.type === 'toggle' && ui.profile.smoothCursor === false && !$('setting-smoothCursor').closest('details') && $('setting-smoothCursor').textContent.includes("Click positions do not change.")); }
    { const vram = ui.fields.find(f => f.path === 'diagnosticVram');
      check('The VRAM counter sits with the headset panel settings, off by default',vram.page === 'panel' && vram.type === 'toggle' && $('setting-diagnosticVram').closest('.group') === $('setting-headsetPanel').closest('.group') && ui.profile.diagnosticVram === false);
      check('With Frame generation the headset panel switch gives way to a line saying the panel is always on',ui.profile.desktop || (ui.profile.frameGen !== 'Off' ? $('setting-headsetPanel').hidden && !$('headsetPanelAlways').hidden : !$('setting-headsetPanel').hidden && $('headsetPanelAlways').hidden)); }
    // The draft on screen is saved a moment after an edit, so it survives an app restart.
    edit('quadSharpening',.62); await until(() => ui.savedDraft === JSON.stringify(ui.draft()), 200); check('The draft is saved after an edit',ui.savedDraft === JSON.stringify(ui.draft()));
    check('Profile name follows the route and the checked features',ui.profile.name === 'Pimax · Quad Views + DLSS 5 + Frame generation + CPU Boost' && ui.profile.id === 'pimax-qv-dlss5-fg-boost');
    check('Home shows CPU Boost next to Engine Optimizations',$('feature-boost').closest('.home-group') === $('feature-engine').closest('.home-group') && $('feature-boost').classList.contains('on'));
    { const audioWas = Boolean(ui.profile.binauralAudio), sw = $('featureCheck-audio');
      sw.click(); const flipped = Boolean(ui.profile.binauralAudio) === !audioWas && $('input-binauralAudio').checked === !audioWas && sw.checked === !audioWas;
      sw.click(); check('3D headphone audio\'s switch on Home changes the same setting as its page, both ways',flipped && Boolean(ui.profile.binauralAudio) === audioWas && $('input-binauralAudio').checked === audioWas); }
    { const rail = [...$('navigation').querySelectorAll('[id^=nav-]')].map(e => e.id.replace('nav-','')).join(' ');
      check('The rail lists the pages in their order'+' ('+rail+')',rail === 'home performance picture vision depth sound controls live flight presets programs setup help' && $('nav-home').textContent.startsWith('Home')); }
    { // Under the Image steps: what reaches the headset (round 8 review 4, 5), in known states.
      const out = () => $('homeOutput')?.textContent, saved = JSON.stringify(ui.profile), savedInventory = ui.state.inventory, savedRunning = ui.state.dcsRunning, savedApplied = ui.state.appliedDraft, savedRefresh = ui.state.headsetRefresh;
      const base = {...JSON.parse(saved), desktop:false, refreshFromHeadset:false, headsetRefreshHz:90, fpsLimit:'Custom', renderedFpsCap:45, frameGen:'Nvidia', frameGenFactor:2, frameGenAdaptiveCadence:false};
      const st = {headsetRefresh:{hz:72}, inventory:{dcsSettings:{}}}, text = o => o ? o.fps+'@'+o.hz : 'hidden';
      const cases = [text(ui.homeOutput(base, st)), text(ui.homeOutput({...base, refreshFromHeadset:true}, st)), text(ui.homeOutput({...base, refreshFromHeadset:true}, {})),
        text(ui.homeOutput({...base, fpsLimit:'Preserve', frameGen:'Off'}, st)), text(ui.homeOutput({...base, fpsLimit:'Preserve', frameGen:'Off'}, {...st, inventory:{dcsSettings:{'graphics.maxFPS':'60'}}})),
        text(ui.homeOutput({...base, desktop:true}, st))].join(' ');
      check('The FPS line: the profile\'s Hz with follow-headset off, the headset\'s with it on, hidden while that is unread, hidden for Preserve without a maxFPS read, DCS\'s maxFPS with it, none on a monitor ('+cases+')',cases === '90@90 72@72 hidden hidden 60@90 hidden');
      Object.assign(ui.profile, base); ui.state.inventory = {...(savedInventory ?? {}), autoexecPath:null, dcsSettings:{}}; ui.state.dcsRunning = false; ui.renderDashboard();
      const custom = out() === 'In the headset: up to 90 FPS at 90 Hz.';
      Object.assign(ui.profile, {fpsLimit:'Preserve', frameGen:'Off'}); ui.renderDashboard(); const hiddenUnread = out() === undefined;
      Object.assign(ui.profile, base); ui.state.dcsRunning = true; ui.state.appliedDraft = {...base, renderedFpsCap:30}; ui.renderDashboard();
      const applied = out() === 'In the headset: up to 60 FPS at 90 Hz.';
      for (const k of Object.keys(ui.profile)) delete ui.profile[k]; Object.assign(ui.profile, JSON.parse(saved));
      ui.state.inventory = savedInventory; ui.state.dcsRunning = savedRunning; ui.state.appliedDraft = savedApplied; ui.state.headsetRefresh = savedRefresh; ui.renderFeatures(); ui.renderDashboard();
      check('On Home the FPS line reads exactly from the draft, is hidden for Preserve with no maxFPS read, and while DCS runs reads the applied profile',custom && hiddenUnread && applied); }
    { // Engine Optimizations with no part on (round 8 review 1, 2, 7, 8): the backend's facts, also for a profile that is
      // not the draft (the guided setup's preview); what runs and the tooltip follow them, an edit drops the old facts.
      const until = async test => { for (let i = 0; i < 1500 && !test(); i++) await sleep(20); return test(); };
      const none = JSON.parse(JSON.stringify(ui.profile)); none.engineOptimizations = true; none.boostPrefetch = 'Off';
      for (const k of Object.keys(none)) if (k.startsWith('engine') && k !== 'engineOptimizations' && typeof none[k] === 'boolean') none[k] = false;
      const one = {...none, engineCostWeights:true};
      await ui.loadEngineFacts(none); await ui.loadEngineFacts(one);
      check('A profile other than the draft gets its own Engine facts: nothing to run with no part on, runs with one',ui.featureSummary('engine', none) === 'No part is on, so nothing runs' && !ui.engineRuns(none)
        && ui.featureSummary('engine', one) !== 'No part is on, so nothing runs' && ui.engineRuns(one) && !ui.runsWith(none).includes('Engine Optimizations'));
      const savedEngine = ui.state.engine, savedOn = ui.profile.engineOptimizations;
      ui.profile.engineOptimizations = true; ui.state.engine = {runs:false, nothingToRun:true, moduleUsed:false}; ui.renderFeatures();
      const nothing = ui.featureSummary('engine', ui.profile) === 'No part is on, so nothing runs' && !ui.runsWith(ui.profile).includes('Engine Optimizations') && !$('featureSummary-engine').title.includes('Also runs when DCS starts');
      ui.profile.engineOptimizations = savedOn; ui.state.engine = savedEngine; ui.renderFeatures();
      ui.invalidate(); const cleared = ui.state.engine === null, back = await until(() => ui.state.engine);
      check('With no part on, what runs and the summary\'s tooltip leave Engine Optimizations out; an edit drops the draft\'s facts until the reply brings new ones',nothing && cleared && back); }
    { // links.json tips (round 8 review 9): the profile's own keys, the headset panel's tip only in VR, none with a key off.
      const p = ui.profile, eng = ui.keyLabel(ui.parseKey(p.engineToggleKey)), osd = ui.keyLabel(ui.parseKey(p.diagnosticOverlayKey));
      check('A tip names the profile\'s keys; the headset panel tip is left out with Optimizations only, a tip whose key is off is left out',ui.tipText('In flight, {engineToggleKey} turns it off', {...p, desktop:false}) === 'In flight, '+eng+' turns it off'
        && ui.tipText('{diagnosticOverlayKey} shows the panel', {...p, desktop:false}) === osd+' shows the panel' && ui.tipText('{diagnosticOverlayKey} shows the panel', {...p, desktop:true}) === null
        && ui.tipText('{engineToggleKey} x', {...p, engineToggleKey:'0:0'}) === null && ui.tipText('Ctrl+K finds any setting.', p) === 'Ctrl+K finds any setting.' && !$('homeSide').textContent.includes('{')); }
    { // Without a flight the details are gone and the page says what it will show.
      const savedFlight = ui.flight; ui.flight = {running:false, flight:null}; ui.renderFlight();
      const empty = $('flightDetails').hidden && $('homeFlight').hidden && $('flightTitle').textContent === 'No flight yet'; ui.flight = savedFlight; ui.renderFlight();
      check('Without a flight Last flight says so and shows no details',empty); }
    edit('quadViews','PimaxNative');
    check('DLSS 5 with Quad Views keeps the bundled provider and the focus adapter, explained in one short note',ui.profile.quadViews === 'QuadViewsFoveated' && ui.profile.quadFocusAdapter && $('featureNotes-quad').textContent.includes('does not run with DLSS 5') && $('featureNotes-quad').textContent.length < 60 && $('input-quadViews').querySelector('[value=PimaxNative]').disabled);
    check('DLSS 5 without its runtime file asks for it inline',ui.profile.neuralRuntimePath || $('featureNotes-dlss5').textContent.includes('Select file'));
    edit('foveaSource','PimaxPlay'); ui.navigate('foveation'); await waitIdle();
    { const box = $('pimaxFovea'), shown = [...box.querySelectorAll('.pimax-controls dt')].map((dt,i) => dt.textContent+' '+box.querySelectorAll('.pimax-controls dd')[i].textContent).join(', ');
      check('Pimax Play values replace the focus fields, read-only, in Pimax Play units',['pimaxHorizontalFov','pimaxVerticalFov','pimaxVerticalOffset','pimaxHorizontalOffset','quadFocusScale','pimaxPeripheral','foveaWidth','foveaHeight'].every(f => $('setting-'+f).hidden) && !box.hidden && box.textContent.includes(window.offlineFixture.pimaxMode+' mode') && shown === expectedControls && /focus \d+% × \d+% from Pimax Play$/.test($('featureSummary-quad').textContent));
      check('The conversion is folded away under its own heading',!box.textContent.includes('WRITES') && box.querySelector('details.pimax-details') && !box.querySelector('details.pimax-details').open && box.querySelector('details.pimax-details summary').textContent === 'How bundled Quad Views reproduces this' && box.querySelector('details.pimax-details').textContent.includes(fineFixture ? 'the focus is what is left' : 'percentage shown in Pimax Play') && box.querySelector('details.pimax-details').textContent.includes((fineFixture ? '3478 × 2048' : '2014 × 1988')+' px')); }
    // The real focus size is on the page wherever it comes from Pimax Play; a Pimax preset is rendered as measured, under its name.
    { const box = $('pimaxFovea'), pct = (w,h) => Math.round(w*100)+'% × '+Math.round(h*100)+'% of the view', more = ui.fields.find(x => x.path === 'foveaSource').detail;
      check('With Custom the page and the Coverage preview state the focus size',$('pimaxFocusSize').textContent === 'Focus area: '+pct(focusW,focusH)+(fineFixture ? ', what the sliders above leave. It sits 8.6% toward the nose from '+(ui.profile.gaze === 'Fixed' ? 'the middle of the view.' : 'the point you look at.') : ', from the numbers Pimax Play shows.') && $('coverageDetail').textContent === 'Pimax Play '+expectedShort+' · focus '+pct(focusW,focusH));
      // The position: Pimax Play's Vertical Offset and Fine's unequal sides move the area in the preview and are said in words.
      { const c = ui.state.pimax.converted, had = {...c}, gaze = ui.profile.gaze, at = () => [parseFloat($('focusBox').style.left),parseFloat($('focusBox').style.top)].map(v => Math.round(v*10)/10).join('/');
        const place = (values,g) => { Object.assign(c,{sideOffset:0,rightSideOffset:null,verticalOffset:0},values); ui.profile.gaze = g; ui.invalidate(); ui.showProfile(); return [at(),$('coverageGaze').textContent,$('pimaxFocusSize').textContent.split(' It sits ')[1] ?? '']; };
        const same = (got,want) => got.join('|') === want.join('|');
        const centred = place({},'EyeTracked'), low = place({verticalOffset:-.05},'EyeTracked'), nose = place({sideOffset:-.23,verticalOffset:-.08},'EyeTracked'), still = place({sideOffset:-.23},'Fixed'), two = place({sideOffset:-.23,rightSideOffset:0,verticalOffset:.1},'EyeTracked');
        check('A centred focus from Pimax Play is drawn on the cross, with no position said',same(centred,['50/50','Follows your eyes','']),centred.join('|'));
        check('Pimax Play\'s Vertical Offset moves the focus area down',same(low,['50/52.5','Follows your eyes, 2.5% below','2.5% below the point you look at.']),low.join('|'));
        check('Fine\'s unequal sides move it toward the nose, with eye tracking and with a fixed focus',same(nose,['61.5/54','Follows your eyes, 4% below, 11.5% toward the nose (left eye shown)','11.5% toward the nose and 4% below the point you look at.']) && same(still,['61.5/50','Fixed 11.5% toward the nose (left eye shown)','11.5% toward the nose from the middle of the view.']),nose.join('|')+' / '+still.join('|'));
        check('Two eyes that do not mirror each other are both named',two[2] === '11.5% toward the nose in the left eye and centered in the right eye, 5% above the point you look at.',two[2]);
        Object.keys(c).forEach(k => delete c[k]); Object.assign(c,had); ui.profile.gaze = gaze; ui.invalidate(); ui.showProfile(); }
      check('Focus area source describes Set here percentages, under the option\'s own name',more.includes('In Set here, 30 means 30% of the view.') && !more.includes('Custom') && !more.includes('100 minus'));
      check('Pimax native renders the same size in Fine mode, the rest of the view in Quick',Math.abs(ui.state.pimax.converted.nativeWidth - (fineFixture ? focusW : 1 - focusW)) < 1e-6 && Math.abs(ui.state.pimax.converted.nativeHeight - (fineFixture ? focusH : 1 - focusH)) < 1e-6 && !ui.state.pimax.converted.preset);
      const saved = JSON.parse(JSON.stringify(ui.state.pimax)), show = () => { ui.invalidate(); ui.showProfile(); };
      Object.assign(ui.state.pimax,{preset:true,presetName:'Balanced',level:1,short:'preset Balanced',presetNote:'Balanced as measured.',mismatch:null,capNote:null,converted:Object.assign({},saved.converted,{width:.3123,height:.3216,focusScale:1.1,peripheralScale:.32,transition:true,clamped:false,asymmetric:false,nativeWidth:.3123,nativeHeight:.3216,preset:'Balanced',fixedWidth:.4573,fixedHeight:.4546})}); const gazeBefore = ui.profile.gaze; ui.profile.gaze = 'EyeTracked'; show();
      const e = ui.effectiveFovea(ui.profile);
      check('A Pimax preset is rendered by bundled Quad Views: its name, its focus size and its resolutions',e.pimax && e.w === .3123 && e.h === .3216 && e.focus === 1.1 && e.periphery === .32 && box.querySelector('.pimax-head b').textContent === 'Pimax · Quad View preset Balanced' && $('pimaxFocusSize').textContent === 'Focus area: 31% × 32% of the view, with eye tracking.' && box.textContent.includes('Balanced as measured.') && !box.querySelector('.warn') && !box.querySelector('.pimax-controls'));
      check('The Coverage preview and Home name the preset and its focus size',$('coverageDetail').textContent === 'Pimax preset Balanced · focus 31% × 32% of the view' && $('coverageFocus').textContent.startsWith('Focus 31% × 32%') && $('featureSummary-quad').textContent.endsWith('Pimax Balanced · focus 31% × 32%'));
      ui.profile.gaze = 'Fixed'; show();
      check('With a fixed focus the preset has its larger size, the one measured without eye tracking',ui.effectiveFovea(ui.profile).w === .4573 && ui.effectiveFovea(ui.profile).h === .4546 && $('pimaxFocusSize').textContent === 'Focus area: 46% × 45% of the view, with a fixed focus.' && $('coverageDetail').textContent === 'Pimax preset Balanced · focus 46% × 45% of the view');
      // A focus area far larger than usual: said on Home and on the page until the pilot keeps the size; again when it grows.
      { const conv = ui.state.pimax.converted, at = [conv.width,conv.height,conv.fixedWidth,conv.fixedHeight], kept = localStorage.getItem('largeFocusKept'); localStorage.removeItem('largeFocusKept');
        const size = (w,h) => { Object.assign(conv,{width:w,height:h,fixedWidth:w,fixedHeight:h}); show(); return !$('largeFocus').hidden && $('featureNotes-quad').textContent.includes('Very large focus area'); };
        ui.navigate('foveation'); ui.profile.gaze = 'EyeTracked';
        const usual = size(.39,.33), large = size(.7,.7), text = $('largeFocus').textContent, short = [...document.querySelectorAll('#featureNotes-quad .feature-note span')].every(n => n.textContent.length <= 40);
        $('largeFocus').querySelector('[data-keep-focus]').click(); const closed = $('largeFocus').hidden && !$('featureNotes-quad').textContent.includes('Very large'), smaller = size(.65,.65), larger = size(.8,.8);
        ui.profile.gaze = 'Fixed'; const quest = size(.55,.75), fixed = size(.75,.75);
        document.querySelector('#featureNotes-quad [data-keep-focus]')?.click(); const home = $('largeFocus').hidden;
        check('A very large focus area is said, and Keep this size closes it until it grows',!usual && large && text.includes('70% × 70% of the view') && text.includes(fineFixture ? 'Raise the → Center sliders in Pimax Play' : 'Lower Horizontal and Vertical FOV in Pimax Play') && short && closed && !smaller && larger && !quest && fixed && home,JSON.stringify({usual,large,text,short,closed,smaller,larger,quest,fixed,home}));
        if (kept === null) localStorage.removeItem('largeFocusKept'); else localStorage.setItem('largeFocusKept',kept);
        [conv.width,conv.height,conv.fixedWidth,conv.fixedHeight] = at; ui.profile.gaze = 'Fixed'; show(); }
      // The Quest 3's tall focus area on a narrow view, and taller ones: the focus and periphery labels never touch.
      { const conv = ui.state.pimax.converted, at = [conv.fixedWidth,conv.fixedHeight];
        ui.navigate('foveation');
        const touching = [.45,.6,.75,.9,1].filter(h => { Object.assign(conv,{fixedWidth:.55,fixedHeight:h}); show();
          const a = $('coverageFocus').getBoundingClientRect(), b = $('coveragePeriphery').getBoundingClientRect();
          return !a.width || !b.width || (a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom); });
        check('The Coverage preview\u2019s labels do not overlap at any focus height',touching.length === 0,touching.join(', '));
        [conv.fixedWidth,conv.fixedHeight] = at; show(); }
      ui.profile.gaze = gazeBefore;
      Object.assign(ui.state.pimax,{preset:true,presetName:'Off',level:-1,quadViewsOff:true,short:'Quad View Off',presetNote:'Off: own values.',converted:saved.converted}); show();
      check('Quad View Off in Pimax still uses this profile\u2019s own values',!ui.effectiveFovea(ui.profile).pimax && !$('pimaxFocusSize') && box.textContent.includes('Off: own values.'));
      Object.keys(ui.state.pimax).forEach(k => delete ui.state.pimax[k]); Object.assign(ui.state.pimax,saved); show();
      check('Custom is back as read',$('coverageDetail').textContent === 'Pimax Play '+expectedShort+' · focus '+pct(focusW,focusH) && ui.effectiveFovea(ui.profile).pimax);
      // Pimax Play's Transition Mode Off: a hard edge whatever Focus edge blending says. The fold says so, and Soft focus edge
      // sends the pilot to the focus area values, not to Focus edge blending.
      { const was = ui.state.pimax.converted.transition, hide = ui.profile.quadHideFocusEdge; ui.state.pimax.converted.transition = false; edit('quadHideFocusEdge',true); show();
        const why = $('why-quadEdgeMatch');
        const hard = $('input-quadEdgeMatch').disabled && why.textContent.includes('Transition Mode') && !why.querySelector('[data-reveal=quadEdgeBlend]');
        ui.state.pimax.converted.transition = was; edit('quadHideFocusEdge',hide); show();
        check('With Pimax Play’s Transition Mode Off Soft focus edge says so and names the focus area as the other way',hard); } }
    // This profile: Pimax Quick units, converted exactly like Pimax Quick, without touching values the user does not edit.
    { const before = {w:ui.profile.foveaWidth,h:ui.profile.foveaHeight,c:ui.profile.quadFocusScale,p:ui.profile.peripheralScale};
      edit('foveaSource','Profile'); check('This profile shows the editable focus fields in Pimax Quick units',!$('setting-pimaxHorizontalFov').hidden && !$('setting-quadFocusScale').hidden && $('setting-foveaWidth').hidden && $('pimaxFovea').hidden && $('input-pimaxHorizontalFov').value === String(Math.round(before.w*100)));
      check('Showing a profile in Pimax units changes none of its values',ui.profile.foveaWidth === before.w && ui.profile.foveaHeight === before.h && ui.profile.quadFocusScale === before.c && ui.profile.peripheralScale === before.p);
      edit('pimaxHorizontalFov',33); edit('pimaxVerticalFov',33); edit('quadFocusScale',120); edit('pimaxPeripheral',20);
      check('Quick 33% × 33% · 120% · 20% maps exactly like Pimax Quick',ui.profile.foveaWidth === .33 && ui.profile.foveaHeight === .33 && ui.profile.quadFocusScale === 1.2 && ui.profile.peripheralScale === .1981 && $('featureSummary-quad').textContent.endsWith('focus 33% × 33%'));
      edit('pimaxHorizontalFov',43); edit('pimaxVerticalFov',66); check('Focus width 43% and height 66% are stored as shares of the view',ui.profile.foveaWidth === .43 && ui.profile.foveaHeight === .66);
      check('The focus fields reach no further than the 90% bundled Quad Views renders',ui.effectiveFovea(ui.profile).w <= .9);
      // A smaller size earlier versions made of Fine's sliders, kept under Set here: one line says so and names the way back (GitHub #85).
      { const box = $('pimaxFovea'), pimax = ui.state.pimax, c = pimax.converted, was = pimax.shownSize, had = {foveaWidth:ui.profile.foveaWidth,foveaHeight:ui.profile.foveaHeight,quadFocusScale:ui.profile.quadFocusScale,peripheralScale:ui.profile.peripheralScale};
        const show = () => { ui.invalidate(); ui.showProfile(); };
        Object.assign(ui.profile,{foveaWidth:.3,foveaHeight:.25,quadFocusScale:c.focusScale,peripheralScale:c.peripheralScale}); show(); const none = !was && box.hidden;
        pimax.shownSize = {width:.3,height:.25}; show();
        check('A focus kept from Fine mode says so and how to go back',none && !box.hidden && box.textContent === 'This is the size you flew with Pimax Play’s numbers before. For its real size, '+Math.round(c.width*100)+'% × '+Math.round(c.height*100)+'% of the view, choose From Pimax Play.',box.textContent);
        ui.profile.foveaWidth = .4; show(); check('Another size has no such line',box.hidden);
        pimax.shownSize = was; Object.assign(ui.profile,had); show(); }
      // Vertical offset (GitHub #24): next to Vertical FOV under Set here, in Pimax Play's Vertical Offset units; the preview moves the focus area.
      { const f = ui.fields.find(x => x.path === 'pimaxVerticalOffset'), box = $('focusBox'), order = [...$('group-quad').querySelectorAll('.setting')].map(x => x.id), top = v => Math.abs(parseFloat(box.style.top) - v) < 1e-6, gaze = ui.profile.gaze;
        const show = values => { Object.assign(ui.profile,values); ui.invalidate(); ui.showProfile(); };
        show({gaze:'EyeTracked'});
        check('Vertical offset sits right after Vertical FOV under Set here, a slider from -100 to 100 at 0',!f.element.hidden && !f.input.disabled && order.indexOf('setting-pimaxVerticalOffset') === order.indexOf('setting-pimaxVerticalFov') + 1 && f.range.min === '-100' && f.range.max === '100' && f.input.value === '0' && ui.profile.quadVerticalOffset === 0 && f.whyElement.hidden);
        check('Vertical offset says which way is down and what it is for',f.description === 'Negative values move the focus area down.' && f.detail.includes('cockpit gauges') && f.detail.includes('quarter of the view'));
        check('Without an offset the preview keeps the focus area on the cross',top(50) && $('coverageGaze').textContent === 'Follows your eyes' && !$('coverageDetail').textContent.includes('vertical position'));
        edit('pimaxVerticalOffset',-20);
        check('Vertical offset -20 is stored as Quad Views takes it (-0.1) and the preview moves the focus area down',ui.profile.quadVerticalOffset === -.1 && ui.effectiveFovea(ui.profile).offset === -.1 && top(55) && $('coverageGaze').textContent === 'Follows your eyes, 5% below' && $('coverageDetail').textContent.includes(' · vertical position -20'));
        show({gaze:'Fixed'}); edit('pimaxVerticalOffset',40);
        check('A positive offset moves it up, with a fixed focus area too',ui.profile.quadVerticalOffset === .2 && top(40) && $('coverageGaze').textContent === 'Fixed 10% above the center' && !f.element.hidden && !f.input.disabled);
        f.input.value = '120'; f.input.dispatchEvent(new Event('input',{bubbles:true}));
        check('Vertical offset refuses a value outside -100 to 100',f.element.classList.contains('invalid') && f.error.textContent === 'Enter a whole number from -100 to 100.' && ui.profile.quadVerticalOffset === .2);
        edit('pimaxVerticalOffset',-20); show({gaze:'EyeTracked'}); edit('foveaSource','PimaxPlay');
        check('With values from Pimax Play the offset is hidden, kept in the profile and not drawn',f.element.hidden && ui.profile.quadVerticalOffset === -.1 && ui.effectiveFovea(ui.profile).offset === 0 && top(50) && $('coverageGaze').textContent === (fineFixture ? 'Follows your eyes, 8.6% toward the nose (left eye shown)' : 'Follows your eyes'));
        edit('foveaSource','Profile');
        check('Set here again shows it with its value',!f.element.hidden && f.input.value === '-20' && top(55));
        { const native = Object.assign(JSON.parse(JSON.stringify(ui.profile)),{quadViews:'PimaxNative'}), other = Object.assign(JSON.parse(JSON.stringify(ui.profile)),{quadViewsLayerDirectory:'C:\\qv'});
          check('With Pimax native Quad Views the offset is hidden and not drawn: Pimax Play sets it',f.hide(native) && ui.effectiveFovea(native).offset === 0);
          check('With an alternative provider it is off like Vertical FOV, with the same reason',!f.condition(other) && [].concat(f.why(other))[0] === 'Not with an alternative Quad Views.' && [].concat(ui.fields.find(x => x.path === 'pimaxVerticalFov').why(other))[0] === 'Not with an alternative Quad Views.' && ui.effectiveFovea(other).offset === 0); }
        edit('pimaxVerticalOffset',0); show({gaze}); check('Vertical offset 0 puts the focus area back on the cross',ui.profile.quadVerticalOffset === 0 && top(50)); }
      // Horizontal offset (GitHub #58): right after Vertical offset, fixed focus only, mirrored per eye; the preview draws the left eye.
      { const f = ui.fields.find(x => x.path === 'pimaxHorizontalOffset'), box = $('focusBox'), order = [...$('group-quad').querySelectorAll('.setting')].map(x => x.id), left = v => Math.abs(parseFloat(box.style.left) - v) < 1e-6, gaze = ui.profile.gaze;
        const show = values => { Object.assign(ui.profile,values); ui.invalidate(); ui.showProfile(); };
        show({gaze:'Fixed'});
        check('Horizontal offset sits under Advanced, a slider from -100 to 100 at 0',!f.element.hidden && !f.input.disabled && f.element.closest('#more-quad') && order.includes(f.element.id) && f.range.min === '-100' && f.range.max === '100' && f.input.value === '0' && !ui.profile.quadHorizontalOffset && left(50) && $('coverageGaze').textContent === 'Fixed in the center');
        check('Horizontal offset says which way is inward',f.description === 'Negative values move the fixed focus area toward the nose.' && f.detail.includes('Mirrored for the two eyes') && f.detail.includes('quarter of the view width'));
        edit('pimaxHorizontalOffset',-20);
        check('Horizontal offset -20 is stored as Quad Views takes it (-0.1) and the left eye\'s focus area moves toward the nose',ui.profile.quadHorizontalOffset === -.1 && ui.effectiveFovea(ui.profile).side === -.1 && left(55) && $('coverageGaze').textContent === 'Fixed 5% toward the nose (left eye shown)' && $('coverageDetail').textContent.includes(' · horizontal position -20'));
        edit('pimaxHorizontalOffset',30); check('A positive offset moves it outward',ui.profile.quadHorizontalOffset === .15 && left(42.5) && $('coverageGaze').textContent.startsWith('Fixed 7.5% outward'));
        show({gaze:'EyeTracked'});
        check('With eye tracking it is greyed out, kept and not drawn',f.input.disabled && f.element.classList.contains('inactive') && [].concat(f.why(ui.profile))[0] === 'Needs a fixed focus.' && ui.profile.quadHorizontalOffset === .15 && ui.effectiveFovea(ui.profile).side === 0 && left(50));
        show({gaze:'Fixed'}); edit('foveaSource','PimaxPlay');
        check('With values from Pimax Play it is hidden and not drawn',f.element.hidden && ui.effectiveFovea(ui.profile).side === (fineFixture ? -.172 : 0) && left(fineFixture ? 58.6 : 50));
        edit('foveaSource','Profile'); edit('pimaxHorizontalOffset',0); show({gaze}); check('Horizontal offset 0 puts the focus area back in the middle',ui.profile.quadHorizontalOffset === 0 && left(50)); }
      Object.assign(ui.profile,{foveaWidth:before.w,foveaHeight:before.h,quadFocusScale:before.c,peripheralScale:before.p}); ui.invalidate(); ui.showProfile(); edit('foveaSource','PimaxPlay'); }
    const vramDefaults = ui.profile.freeVramApps.join('\n');
    check('Flight helpers start off, with a default list that leaves voice chat and recording alone',!ui.profile.freeVram && !ui.profile.smallDcsWindow && !ui.profile.lowerMonitor && !ui.profile.freeVramForce && ui.profile.freeVramApps.includes('NVIDIA Overlay') && !ui.profile.freeVramApps.some(n => /discord|obs/i.test(n)) && !ui.fields.some(f => f.path === 'boostCloseApps'));
    edit('freeVram',true); edit('freeVramApps','notepad\nsteam'); await ui.run('refresh');
    check('Free VRAM refuses to close a process that starts DCS',ui.state.issues.some(i => i.code === 'boost-launcher' && i.severity === 'Error'));
    ui.navigate('diagnostics');
    { const fix = [...$('checkGroups').querySelectorAll('.check-fix .check-row')], row = fix.find(r => r.textContent.includes('App lists'));
      check('Checks lists the problem once under To fix, one line with a link to the list it names',row && row.querySelector('[data-reveal=freeVramApps]') && getComputedStyle(row.querySelector('.check-line')).whiteSpace === 'nowrap' && fix.filter(r => r.textContent.includes('App lists')).length === 1);
      check('Checks groups To fix, To check and OK, with OK folded',$('checkGroups').querySelector('.check-group.check-fix h3').textContent.includes('To fix') && $('checkGroups').querySelector('.check-group.check-check h3').textContent.includes('To check') && (!$('checkGroups').querySelector('details.check-ok') || !$('checkGroups').querySelector('details.check-ok').open));
      row.querySelector('.check-line').click(); check('A click shows the whole text',row.classList.contains('expanded'));
      ui.navigate('home'); check('Home counts what to fix and links to Checks',$('dashStatus').querySelector('.link-button.fix[data-open-page=checks]')?.textContent.match(/^\d+ to fix$/)); }
    // The same message for CPU Boost's Background apps opens that list, inside the closed Other programs fold.
    { const boost = ui.profile.cpuBoost, move = ui.profile.boostMoveBackgroundApps, apps = (ui.profile.boostBackgroundApps || []).join('\n'), fold = $('setting-boostBackgroundApps').closest('details');
      edit('cpuBoost',true); edit('boostMoveBackgroundApps',true); edit('boostBackgroundApps','steam'); await ui.run('refresh');
      const items = ui.checkItems().filter(c => c.id === 'boost-launcher'), bg = items.find(c => c.text.startsWith('CPU Boost')), vram = items.find(c => c.text.startsWith('Free video memory'));
      fold.open = false; ui.revealSetting(ui.fields.find(f => f.path === bg?.action?.reveal)); const opened = fold.open && !$('input-boostBackgroundApps').hidden;
      edit('boostBackgroundApps',apps); edit('boostMoveBackgroundApps',move); edit('cpuBoost',boost); fold.open = false; await ui.run('refresh');
      check('Each CPU Boost app-list check opens the list it names, inside its fold',bg?.action?.reveal === 'boostBackgroundApps' && vram?.action?.reveal === 'freeVramApps' && bg.title === 'App lists' && opened); }
    edit('freeVramApps',vramDefaults); edit('freeVram',false); const boostPlan = await ui.request('boostPlan',ui.draft());
    // What happens at launch is fetched again for Boost and route edits, not for other edits.
    { const first = ui.boostRequests; ui.navigate('boost'); await until(() => ui.boostRequests > first); }
    let requests = ui.boostRequests; edit('quadSharpening',.61); edit('neuralIntensity',.8);
    // A negative check: nothing observable happens when no refetch is due, so wait past the refresh delay (300 ms) and see that none came.
    await sleep(450);
    check('Non-Boost edits do not refetch the Boost plan',ui.boostRequests === requests);
    edit('boostDcsPriority','High'); await until(() => ui.boostRequests > requests); check('Boost edits refetch the Boost plan once',ui.boostRequests === requests + 1); edit('boostDcsPriority','AboveNormal'); await until(() => ui.boostRequests > requests + 1);
    const [planA, planB] = await Promise.all([ui.request('boostPlan',ui.draft()), ui.request('pimaxFovea')]);
    check('The Boost plan answers next to other commands and is reused for unchanged Boost settings',Array.isArray(planA.plan.processes) && planB.pimax.found);
    { ui.renderBoostPlan(boostPlan); const b = boostPlan.plan, rows = $('boostPlan').querySelectorAll('.vram-table tbody tr'), select = $('input-flightDisplayMode');
      check('What happens at launch lists each program to close with its approximate VRAM and the total',rows.length === b.freeVram.length && b.freeVram.length === ui.profile.freeVramApps.length && !!$('vramTotal') && $('boostPlan').textContent.includes('approx'));
      const reported = (b.monitor?.modes || []).map(m => m.width+'x'+m.height+'@'+m.refresh), own = ui.profile.flightDisplayWidth+'x'+ui.profile.flightDisplayHeight+'@'+ui.profile.flightDisplayRefresh;
      check('The flight monitor mode offers only modes the monitor reports, and shows current to flight mode',[...select.options].every(o => reported.includes(o.value) || o.value === own) && select.value === own && (!b.monitor || $('monitorPlan').textContent.includes('→')));
      check('The small DCS window shows the options.lua values it sets',$('boostPlan').textContent.includes('graphics.width = 1280') && $('boostPlan').textContent.includes('graphics.fullScreen = false')); }
    check('What happens at launch comes from the backend without changing the draft',Array.isArray(boostPlan.plan.processes) && Array.isArray(boostPlan.plan.notes) && /dcs\.log$/i.test(boostPlan.dcsLog) && ui.profile.cpuBoost);
    // While DCS runs the plan lists no processes and reads no GPU counters: it shows what was read before DCS started.
    { await ui.request('dcsStatus',{simulate:true}); const inFlight = await ui.request('boostPlan',ui.draft()); await ui.request('dcsStatus',{simulate:false});
      ui.renderBoostPlan(inFlight); const note = $('boostPlanHeld')?.textContent || '';
      const afterFlight = await ui.request('boostPlan',ui.draft()); ui.renderBoostPlan(afterFlight);
      // The 4 s DCS poll may have run while DCS "ran": read the status again so the checks below see no DCS.
      { const r = await ui.request('dcsStatus'); ui.state.dcsRunning = r.dcsRunning; ui.state.dcsStuck = r.dcsStuck || null; ui.refreshWorkflow(); }
      check('While DCS runs, What happens at launch shows the figures from before it started, and says so',inFlight.dcsRunning && !!inFlight.readAt && Array.isArray(inFlight.plan.processes)
        && note.startsWith('DCS is running, so these figures are from before it started') && !afterFlight.dcsRunning && !afterFlight.readAt && !$('boostPlanHeld')); }
    $('featureCheck-boost').click(); check('Unchecking a feature renames the profile',!ui.profile.cpuBoost && ui.profile.name === 'Pimax · Quad Views + DLSS 5 + Frame generation');
    for (const route of ['Pimax','SboysSteamVr']) {
      select(route,{quad:true,dlss:true,framegen:true});
      edit('neuralRendering',false); edit('foveatedDlss',true); edit('quadFocusScale',150); edit('quadSharpening',.456789123456); edit('quadEdgeBlend',.15); edit('flowPreset','Slow'); edit('bidirectionalFlow',true); edit('nvidiaFlowScale',100);
      // DLSS off would bring back the Pimax native provider picked earlier: this route test uses the bundled one.
      edit('quadViews','QuadViewsFoveated');
      check(route+' with Quad Views Foveated Super Resolution stays off, so DLSS is off',!ui.profile.foveatedDlss && !ui.profile.quadFocusAdapter && need('fsr').startsWith('Works without Quad Views only.') && !$('featureCheck-dlss5').checked && $('featureSummary-dlss5').textContent === ui.UI.groups.dlss5.line);
      edit('fpsLimit','Custom'); edit('renderedFpsCap',47.5); edit('disableDcsVSync',true);
      check(route+' custom quality retained',ui.profile.quadSharpening === .456789123456 && ui.profile.flowPreset === 'Slow');
      check(route+' the focus area says it comes from Pimax Play\'s settings',ui.profile.foveaSource === 'PimaxPlay' && $('featureSummary-quad').textContent.includes('from Pimax Play') && $('input-foveaSource').querySelector('[value=PimaxPlay]').textContent === 'From Pimax Play');
      await ui.run('refresh');
      { const ok = $('statusTitle').textContent === 'Not applied yet' && !$('launch').disabled && !$('apply').disabled && $('openRecovery').hidden;
        check(route+' before the first launch the status says changes apply at launch'+(ok ? '' : ' ['+[$('statusTitle').textContent, $('status').textContent, $('launch').disabled, $('apply').disabled, $('openRecovery').hidden, $('pageTitle').textContent].join(' | ')+']'),ok); }
      await ui.run('preview'); check(route+' Review files lists every file read-only, with nothing to approve',ui.plan.files.length > 5 && !('token' in ui.plan) && page === 'help' && $('plannedFiles').children.length === ui.plan.files.length && !ui.state.launchReady && ui.state.originals.count === 0 && ui.state.status.includes('Launch DCS backs up the originals'));
      check(route+' Quad Views without DLSS 5 deploys no Cheeky file',!ui.plan.files.some(f => /CheekyFoveatedDLSS/i.test(f.path)));
      check(route+' review reads Pimax Play and reports it in Pimax Play units',ui.state.status.includes(ui.state.pimax.summary) && ui.state.pimax.summary.startsWith('Pimax Play · '+window.offlineFixture.pimaxMode+': Center Resolution 113%, Peripheral Resolution 20%') && ui.state.report.includes('Focus area from Pimax Play') && ui.plan.foveaStamp === ui.state.pimax.stamp);
      check(route+' exact FPS and VSync values reach native deployment',ui.plan.files.some(f => f.luaChanges?.some(c => c.path === 'graphics.maxFPS' && c.installedRaw === '47.5') && f.luaChanges.some(c => c.path === 'graphics.sync' && c.installedRaw === 'false')) && ui.state.cadence.dcsCap === 47.5);
      edit('renderedFpsCap',48); check(route+' an edit drops the reviewed file list',!ui.plan && $('fileCount').textContent === ''); edit('renderedFpsCap',47.5);
      // Launch DCS: one click applies with a backup and checks the launch contract; the offline host never starts DCS.
      $('launch').click(); await waitIdle();
      const firstApplied = ui.state.appliedProfile, firstAppliedName = ui.state.appliedName, firstCount = ui.state.originals.count;
      check(route+' Launch DCS backs up the originals, applies and verifies the launch contract without starting DCS',firstApplied && ui.state.launchReady && firstCount > 5 && ui.state.status.includes('DCS was not started') && ui.state.report.includes('Launch contract verified') && ui.state.report.includes('Profile: '+firstApplied));
      ui.navigate('recovery');
      check(route+' Recovery shows one Original files card with every changed file and one Back to stock DCS button',$('originals').querySelectorAll('.originals-card').length === 1 && $('originals').textContent.includes(firstCount+' files changed by DCS Control') && $('originals').querySelectorAll('.original-file').length === firstCount && !!$('restoreOriginals') && !!$('openBackups') && !$('originals').querySelector('[data-restore]'));
      ui.navigate('home');
      check(route+' the applied draft reads Ready to fly, with Back to stock DCS one click away',ui.matchesApplied() && $('statusTitle').textContent === 'Ready to fly' && $('statusDot').classList.contains('ready') && $('apply').disabled && !$('launch').disabled && !$('openRecovery').hidden && !$('openRecovery').disabled);
      check(route+' Home and the top bar say Ready to fly',$('statusTitle').textContent === 'Ready to fly' && $('dashStatus').classList.contains('ready') && $('pageTitle').textContent === 'Ready to fly' && $('dashStatus').querySelector('.dash-main p').textContent.startsWith('DCS has your settings.') && $('presetUndoAll').hidden);
      edit('quadSharpening',.33); check(route+' an edited draft offers Undo changes',$('dashStatus').classList.contains('changes') && $('pageTitle').textContent === 'Ready to launch' && $('dashStatus').textContent.includes('Launch DCS applies your changes.') && !$('presetUndoAll').hidden);
      $('presetUndoAll').click(); check(route+' Undo changes brings back the applied profile',ui.matchesApplied() && $('presetUndoAll').hidden && $('statusTitle').textContent === 'Ready to fly');
      // A combination is no part of the profile, but waits for the next launch as every setting does.
      { const input = b => ({deviceGuid:'{0A0A0A0A-0000-0000-0000-000000000001}',deviceName:'Demo Stick',button:b}), path = 'audioToggleKey', f = ui.fields.find(x => x.path === path), key = ui.profile[path], audio = ui.profile.binauralAudio;
        const make = async (...buttons) => { await openBind(path); $('comboClear').click(); $('comboDevice').value = input(0).deviceGuid; $('comboDevice').dispatchEvent(new Event('change')); for (const b of buttons) { $('comboInput').value = 'b'+b; $('comboAddListed').click(); } $('comboSave').click(); await until(() => !$('comboDialog').open); };
        await make(2); const first = !ui.matchesApplied() && ui.profile[path] === '135:0'; await ui.run('apply'); const applied = ui.matchesApplied();
        await make(4); check(route+' other buttons for the same key wait for the next launch: Apply is on and the change is listed',first && applied && ui.profile[path] === '135:0' && !ui.matchesApplied() && !$('apply').disabled && !$('tray').hidden && $('was-'+path).textContent.startsWith('Last launch: Button 3'),$('was-'+path).textContent);
        $('was-'+path).querySelector('[data-putback]').click(); check(route+' Put back brings back the buttons of the last launch',ui.matchesApplied() && f.input.textContent === 'Button 3',f.input.textContent);
        await make(5); $('presetUndoAll').click(); check(route+' Undo changes brings them back too',ui.matchesApplied() && f.input.textContent === 'Button 3',f.input.textContent);
        await openBind(path); $('comboRemove').click(); await until(() => !$('comboDialog').open); edit(path,key); await ui.run('apply'); check(route+' and without the combination it is as before',ui.matchesApplied() && ui.profile[path] === key && ui.profile.binauralAudio === audio); }
      // Undo changes with an active preset that differs from the installed settings (code review 2026-12-11, 05): the
      // preset keeps its own values and is no longer active; the installed settings are no preset's edit.
      { const act = settle, card = name => $('presetCards').querySelector(`[data-name="${name}"]`), undo = () => $('presetUndoAll').click();
        const settled = () => until(() => ui.state.presets.active === null && $('presetSaved').textContent === 'Saved', 1500);
        $('presetSaveNew').click(); await act(() => { $('presetPageInput').value = 'Undo test'; $('presetPageForm').requestSubmit(); });
        const made = ui.state.presets.active === 'Undo test';
        edit('quadSharpening',.37); await sleep(250); const savedIn = await until(() => $('presetSaved').textContent === 'Saved', 1500);
        undo(); const said = $('toastText').textContent, detached = await settled(); await sleep(250);
        const back = ui.matchesApplied() && $('presetName').textContent === 'As launched';
        await act(() => card('Undo test').querySelector('[data-act=use]').click());
        const kept = ui.state.presets.active === 'Undo test' && ui.profile.quadSharpening === .37;
        undo(); await settled(); card('Undo test').querySelector('[data-act=delete]').click(); await act(() => card('Undo test').querySelector('[data-act=delete]').click()); ui.navigate('home');
        check(route+' Undo changes leaves the active preset as it was and no longer active'+(said.includes('Preset Undo test is unchanged') ? '' : ' ['+said+']'),made && savedIn && said === 'Back to the settings of the last launch. Preset Undo test is unchanged.' && detached && back && kept && !ui.state.presets.items.length && ui.matchesApplied() && $('statusTitle').textContent === 'Ready to fly'); }
      // An Undo whose save fails (diff review 2026-12-12, F5): leaving the preset is tried again with the next save, and
      // only for the preset Undo left. A preset that became the active one meanwhile keeps following its edits.
      { const act = async fn => { fn(); await sleep(40); await waitIdle(); }, card = name => $('presetCards').querySelector(`[data-name="${name}"]`), undo = () => $('presetUndoAll').click();
        const mark = text => until(() => $('presetSaved').textContent === text, 1500), evening = 'Sera più buia', day = 'Giorno – F-16';
        const create = async name => { $('presetSaveNew').click(); await act(() => { $('presetPageInput').value = name; $('presetPageForm').requestSubmit(); }); };
        const remove = async name => { card(name).querySelector('[data-act=delete]').click(); await act(() => card(name).querySelector('[data-act=delete]').click()); };
        await create(evening); edit('quadSharpening',.37); await sleep(250); const savedIn = ui.state.presets.active === evening && await mark('Saved');
        ui.draftTest.failNext = true; undo(); const failed = await mark('Not saved');
        const pending = failed && ui.draftTest.detach === evening && ui.state.presets.active === evening && ui.matchesApplied();
        // The pilot's next step saves again: the preset is left first, then the new one is made from the settings on screen.
        ui.draftTest.sent = []; await create(day); const retried = ui.draftTest.sent.join(',') === 'saveDraft detach' && ui.draftTest.detach === null && ui.state.presets.active === day;
        ui.draftTest.sent = []; edit('quadSharpening',.41); await sleep(250); const follows = await mark('Saved') && ui.draftTest.sent.join(',') === 'saveDraft' && ui.state.presets.active === day && ui.draftTest.detach === null;
        check(route+' an Undo that could not be saved leaves its preset with the next save, and a preset made after it follows its edits',savedIn && pending && retried && follows);
        // The same with no save in between: a reply made another preset the active one before the next save went out.
        ui.draftTest.failNext = true; undo(); const failedAgain = await mark('Not saved') && ui.draftTest.detach === day;
        ui.draftTest.sent = []; ui.state.presets = {...ui.state.presets, active:evening}; edit('quadSharpening',.43); await sleep(250);
        const kept = await mark('Saved') && ui.draftTest.sent.join(',') === 'saveDraft' && ui.state.presets.active === evening && ui.draftTest.detach === null;
        ui.draftTest.sent = null; ui.state.presets = {...ui.state.presets, active:day}; undo(); const left = await until(() => ui.state.presets.active === null && $('presetSaved').textContent === 'Saved', 1500);
        await remove(evening); await remove(day); ui.navigate('home');
        check(route+' a failed Undo never takes a preset chosen later out of use',failedAgain && kept && left && ui.draftTest.detach === null && !ui.state.presets.items.length && ui.matchesApplied() && $('statusTitle').textContent === 'Ready to fly'); }
      { const appliedOptions = ui.state.appliedOptions, appliedDcs = ui.state.appliedDcs;
        check(route+' the applied DCS install and options.lua are known to the page',Boolean(appliedOptions && appliedDcs));
        edit('options',appliedOptions.toUpperCase().replace(/\\/g,'/')); check(route+' the same options.lua spelled differently is still Ready to fly',ui.matchesApplied());
        edit('options',appliedOptions.replace(/options\.lua$/i,'other\\options.lua'));
        check(route+' another options.lua is a change, not Ready to fly',!ui.matchesApplied() && $('statusTitle').textContent === 'Not applied yet' && !$('presetUndoAll').hidden);
        $('presetUndoAll').click(); check(route+' Undo changes brings back the applied options.lua',ui.matchesApplied() && $('input-options').value === appliedOptions && $('statusTitle').textContent === 'Ready to fly'); }
      const appliedCount = ui.state.originals.count, appliedAt = ui.state.originals.lastActionAt; $('launch').click(); await waitIdle();
      check(route+' Launch with no changes writes nothing and launches the applied profile',ui.state.originals.count === appliedCount && ui.state.originals.lastActionAt === appliedAt && ui.state.appliedProfile === firstApplied && ui.state.status.startsWith('Offline verification') && ui.state.report.startsWith('The applied profile is up to date.'));
      edit('quadSharpening',.44); await ui.run('refresh');
      check(route+' a changed draft says changes apply at launch after a refresh',!ui.matchesApplied() && $('statusTitle').textContent === 'Not applied yet' && $('launch').title.startsWith('Apply ') && $('launch').title.includes(' over '+firstAppliedName));
      $('launch').click(); $('launch').click(); await waitIdle();
      const secondAt = ui.state.originals.lastActionAt;
      check(route+' Launch after a change writes the draft over the applied profile, with no restore step, and checks the launch contract',secondAt !== appliedAt && ui.state.report.includes(' over '+firstAppliedName) && !ui.state.report.includes('Restored') && ui.state.status.includes('DCS was not started') && ui.matchesApplied());
      check(route+' a double click launches once and the originals stay the first ones',ui.state.originals.count === appliedCount && !$('launch').disabled);
      edit('quadSharpening',.45); check(route+' the draft differs again, so Apply without launching is offered',!$('apply').disabled && $('statusTitle').textContent === 'Not applied yet');
      $('apply').click(); await waitIdle();
      check(route+' Apply without launching applies the draft and starts nothing',ui.matchesApplied() && ui.state.originals.lastActionAt !== secondAt && ui.state.status.includes('Launch DCS so it receives') && !ui.state.status.includes('not started'));
      const verified = await ui.request('launchCheck'); check(route+' saved launch contract verified',/^Launch contract verified: \S/.test(verified?.report ?? ''));
      { const at2d = ui.state.originals.lastActionAt; $('launch2d').click(); await waitIdle();
        check(route+' Launch in 2D keeps the applied profile and starts DCS with its monitor switch',ui.matchesApplied() && ui.state.originals.lastActionAt === at2d && ui.state.status.includes('not started in 2D') && ui.state.report.includes('--force_disable_VR') && !ui.state.report.includes('--force_enable_VR')); }
      // DCS running (reported by the 4 s poll): Launch, Apply and Restore lock.
      ui.state.dcsRunning = true; ui.refreshWorkflow();
      { const draftWas = ui.profile.frameGen; edit('frameGen',draftWas === 'Off' ? 'Nvidia' : 'Off');
        check(route+' while DCS runs Home names what was applied when the switches say otherwise',$('pageTitle').textContent === 'DCS is running' && $('dashStatus').querySelector('.dash-main .sub').textContent.startsWith('In DCS now: '+ui.runsWith(ui.state.appliedDraft).split(' · ').slice(1).join(' · ')+'.') && ui.runsWith(ui.state.appliedDraft) !== ui.runsWith(ui.profile));
        edit('frameGen',draftWas); ui.refreshWorkflow(); }
      check(route+' while DCS runs Launch, Launch in 2D, Apply and Restore are locked',$('statusTitle').textContent === 'DCS is running' && $('launch').disabled && $('launch2d').disabled && $('apply').disabled && $('openRecovery').disabled && $('restoreOriginals').disabled);
      ui.state.dcsRunning = false; ui.refreshWorkflow(); check(route+' Launch unlocks when DCS closes',!$('launch').disabled && $('statusTitle').textContent === 'Ready to fly');
      $('openRecovery').click(); check('Back to stock DCS opens Recovery',page === 'help');
      $('restoreOriginals').click(); await waitIdle(); check(route+' Back to stock DCS recovered every original file',!ui.state.launchReady && ui.state.originals.count === 0 && $('openRecovery').hidden && $('originals').textContent.includes('has not changed any file'));
    }
    // Live mode: while DCS runs, a setting its component re-reads in flight is written at once; the rest waits for the next
    // launch. The offline host has no DCS: the smoke says when one "runs" (dcsStatus simulate), so the 4 s poll agrees.
    { const route = ui.profile.runtime, features = ui.featureState(ui.profile), title = path => ui.fields.find(f => f.path === path).title.replace(/<[^>]+>/g,'').trim();
      // Diagnostic hooks is a developer option: without developerOptions it loads at its safe value.
      select('Pimax',{engine:true,quad:true}); ui.profile.developerOptions = true; ui.invalidate(); $('launch').click(); await waitIdle();
      { const beepsUsable = change => { const held = {...ui.profile}; Object.assign(ui.profile, change); const f = ui.fields.find(x => x.path === 'engineBeeps'), on = f.condition(ui.profile); Object.keys(ui.profile).forEach(k => { if (!(k in held)) delete ui.profile[k]; }); Object.assign(ui.profile, held); return on; };
        check('Key beeps can be set with Engine Optimizations, or with a Color mode key alone',beepsUsable({engineOptimizations:true, colorModeKey:'Off'}) && !beepsUsable({engineOptimizations:false, colorModeKey:'Off'}) && beepsUsable({engineOptimizations:false, desktop:false, colorModeKey:'122:6'})); }
      check('Live: the applied profile lists its live settings (engine parts, Quad Views sharpening, Diagnostic hooks on) but not settings read at launch',ui.state.launchReady && ui.state.liveFields.includes('engineBeeps') && ui.state.liveFields.includes('engineShadowCache') && ui.state.liveFields.includes('engineDiagnosticHooks')
        && ui.state.liveFields.includes('quadSharpening') && ui.state.liveFields.includes('quadEdgeBlend') && !ui.state.liveFields.includes('foveaWidth') && !ui.state.liveFields.includes('quadTurbo') && !ui.state.liveFields.includes('quadFocusScale'));
      check('Live: nothing changes while DCS is not running (no switch, no tags)',$('liveSwitch').hidden && !document.body.classList.contains('live-mode') && liveTag('engineBeeps') === '');
      await ui.request('dcsStatus',{simulate:true}); ui.state.dcsRunning = true; ui.refreshWorkflow();
      { const was = ui.state.issues; ui.state.issues = [...was,{code:'dcs-running',severity:'Error',message:'Close DCS before applying or restoring a profile.'}];
        check('A running DCS is no fault to fix',!ui.checkItems().some(c => c.id === 'dcs-running' && c.group !== 'ok')); ui.state.issues = was; }
      check('Live: while DCS runs the Live switch is on and each setting says whether it changes at once',!$('liveSwitch').hidden && $('liveToggle').checked && document.body.classList.contains('live-mode')
        && $('setting-engineBeeps').classList.contains('live-field') && liveTag('engineBeeps') === 'Live' && $('setting-quadSharpening').classList.contains('live-field') && liveTag('quadSharpening') === 'Live'
        && liveTag('engineDiagnosticHooks') === 'Live' && !$('setting-quadTurbo').classList.contains('live-field') && liveTag('quadTurbo') === 'Next launch' && liveTag('foveaWidth') === 'Next launch');
      { // The soft edge of Fast head-turn compensation comes with the next start when DCS started without it: the mark says so.
        const was = [ui.state.liveFields, ui.state.livePartly], waits = liveTag('headTurnCompensation'); ui.state.liveFields = [...was[0].filter(x => x !== 'headTurnCompensation'),'headTurnCompensation']; ui.state.livePartly = ['headTurnCompensation']; ui.refreshWorkflow(); const partly = liveTag('headTurnCompensation');
        ui.state.livePartly = []; ui.refreshWorkflow(); const whole = liveTag('headTurnCompensation'); [ui.state.liveFields, ui.state.livePartly] = was; ui.refreshWorkflow();
        check('Live: the mark of Fast head-turn compensation is Next launch without its layer, Partly live while its soft edge waits, and Live otherwise',[waits,partly,whole].join() === 'Next launch,Partly live,Live',[waits,partly,whole].join()); }
      const beeps = ui.profile.engineBeeps, turbo = ui.profile.quadTurbo, sharpening = ui.profile.quadSharpening, appliedAt = ui.state.originals.lastActionAt;
      edit('engineBeeps',!beeps); await ui.applyLive();
      check('Live: a live setting edited while DCS runs is applied live at once',ui.liveStatus === 'Applied live: '+title('engineBeeps')+'.' && $('status').textContent === ui.liveStatus && $('statusTitle').textContent === 'DCS is running');
      edit('quadSharpening',sharpening === .5 ? .4 : .5); await ui.applyLive();
      check('Live: an engine part that does not know the DCS version says so after it is switched on in flight',ui.engineRefusals(['engineEmptyItemSkip'],['Leave out empty terrain items is off: it does not support this DCS version. DCS draws them as usual.','Skip hidden water is off: it does not support this DCS version.']).join('|') === 'Leave out empty terrain items is off: it does not support this DCS version.' && !ui.engineRefusals(['engineBeeps'],['Skip hidden water is off: it does not support this DCS version.']).length);
      check('Live: Quad Views sharpening is applied live',ui.liveStatus === 'Applied live: '+title('quadSharpening')+'.');
      // An edit made while a command runs is held, then applied once the app is free (code review 2026-12-11, 06).
      { ui.setBusy(true); edit('quadSharpening',.3); await sleep(500); const held = ui.liveStatus === 'Applying live…'; ui.setBusy(false);
        const applied = await until(() => ui.liveStatus === 'Applied live: '+title('quadSharpening')+'.');
        check('Live: an edit made while the app is busy is applied once it is free',held && applied && ui.profile.quadSharpening === .3); }
      edit('quadTurbo',!turbo); await ui.applyLive();
      check('Live: a setting read at launch waits for the next launch (the sharpening applied before is not listed again)',ui.liveStatus === 'Waits for the next launch: '+title('quadTurbo')+'.' && $('status').textContent === ui.liveStatus);
      check('Live: what waits stays listed for the next launch, beside the count of what is live',$('trayText').textContent === '2 live in DCS. 1 change for the next launch: '+title('quadTurbo'));
      const r = await ui.request('liveApply',ui.draft());
      check('Live: the backend lists what is applied live and what waits, and keeps the applied profile for Launch DCS',r.applied.includes('engineBeeps') && r.waiting.includes('quadTurbo') && !r.waiting.includes('engineBeeps') && r.written.length === 0 && !ui.matchesApplied());
      $('liveToggle').click(); edit('engineBeeps',beeps);
      check('Live: switched off, edits wait for the next launch',ui.state.dcsRunning && !document.body.classList.contains('live-mode') && !$('liveSwitch').hidden && $('status').textContent.startsWith('Change live is off.'));
      $('liveToggle').click();
      await ui.request('dcsStatus',{simulate:false}); ui.state.dcsRunning = false; ui.refreshWorkflow();
      check('Live: tags and switch go when DCS closes',$('liveSwitch').hidden && !document.body.classList.contains('live-mode'));
      edit('quadTurbo',turbo); $('launch').click(); await waitIdle();
      check('Live: Launch DCS afterwards applies the draft again (the live edit set back)',ui.matchesApplied() && ui.state.originals.lastActionAt !== appliedAt);
      await ui.run('restore'); check('Live: Back to stock DCS after a live apply restores every original',!ui.state.launchReady && ui.state.originals.count === 0);
      select(route,features); }
    edit('neuralRendering',true); edit('neuralIntensity',.42); edit('neuralLocalTone',1.23456789123);
    check('Active neural controls enabled',!$('input-neuralLocalTone').disabled);
    check('DLSS, DLSS 5 and Foveated Super Resolution have a tab each; Quad Views keeps size, movement and sharpness',['dlss','dlss5','fsr'].every(t => $('tab-'+t) && $('panel-'+t).closest('#page-picture')) && $('tab-dlss5').textContent === 'DLSS 5' && ['foveaWidth','foveaHeight','foveatedDlssPeripheralScale'].every(f => $('group-fsr').contains($('setting-'+f))) && $('setting-keepOtherDxgi').closest('.group') === $('setting-neuralRuntimePath').closest('.group') && ['quadSaccadeLead','quadGazeStabilize','quadSharpening','quadSharpenTaper','quadPeripheryContrast'].every(f => $('group-quad').contains($('setting-'+f))));
    check('DLSS 5 file sits on the DLSS 5 tab and a missing file is flagged',ui.fields.find(f => f.path === 'neuralRuntimePath').page === 'dlss5' && (ui.profile.neuralRuntimePath || need('dlss5').includes('nvngx_dlssnr.dll')));
    { // DLSS 5 has its key and Match brightness with Quad Views and without.
      const views = ui.profile.quadViews, on = ui.profile.neuralRendering, key = ui.fields.find(f => f.path === 'neuralToggleKey'), match = ui.fields.find(f => f.path === 'neuralBrightnessMatch');
      const show = values => { Object.assign(ui.profile,values); ui.invalidate(); ui.showProfile(); return [key,match].map(f => (f.element.classList.contains('inactive') ? 'off ' : 'on ')+(f.element.classList.contains('inactive') ? [].concat(typeof f.why === 'function' ? f.why(ui.profile) : f.why)[0] : '')).join('|'); };
      const got = [show({neuralRendering:true,quadViews:'QuadViewsFoveated'}),show({quadViews:'None'}),show({neuralRendering:false,quadViews:'QuadViewsFoveated'})]; show({quadViews:views,neuralRendering:on});
      check('The DLSS 5 key and Match brightness work with Quad Views and without, and need DLSS 5',got[0] === 'on |on ' && got[1] === 'on |on ' && got[2].split('|').every(x => x.startsWith('off ') && x.length > 4 && !x.includes('Quad Views')),got.join(' / ')); }
    { // The model inside the DLSS 5 file: only version 310.9 holds two; a file the profile names itself has no known version.
      const saved = ui.state.savedRuntime, own = ui.profile.neuralRuntimePath, row = $('setting-neuralModel'), at = (version,path) => { ui.state.savedRuntime = version && {...saved,version,path:'',originalPath:'',savedAt:0}; edit('neuralRuntimePath',path); return !row.hidden && !$('input-neuralModel').disabled; };
      const shown = [at('310.9.16.0',''),at('310.8.0.0',''),at(null,''),at(null,'C:/own/nvngx_dlssnr.dll')].join(); at('310.9.16.0','');
      edit('neuralModel','Original'); const original = ui.profile.neuralModel === 'Original'; edit('neuralModel','Faster');
      ui.state.savedRuntime = saved; edit('neuralRuntimePath',own);
      check('The DLSS 5 model is offered with version 310.9, not with 310.8 or without a file',shown === 'true,false,false,true' && original && ui.profile.neuralModel === 'Faster',shown); }
    { // DLSS 5 area: the times shown are those of the model that runs. A 310.8 file has Original alone, whatever the profile says.
      const saved = ui.state.savedRuntime, model = ui.profile.neuralModel, area = ui.profile.neuralFocusArea, got = [];
      for (const [version,chosen] of [['310.9.16.0','Original'],['310.9.16.0','Faster'],['310.8.0.0','Faster']]) {
        ui.state.savedRuntime = {...saved,version,path:'',originalPath:'',savedAt:0}; edit('neuralModel',chosen);
        const ms = text => text.match(/([\d.]+) ms/)?.[1] ?? '-', under = [100,90,80,70,50].map(a => { edit('neuralFocusArea',a); return ms($('mean-neuralFocusArea').textContent); }).join();
        $('pick-neuralFocusArea').click(); const listed = [...$('pickMenu').querySelectorAll('small')].map(e => ms(e.textContent)).join(); $('pick-neuralFocusArea').click();
        got.push(under+(under === listed ? '' : ' but listed '+listed));
      }
      ui.state.savedRuntime = saved; edit('neuralModel',model); edit('neuralFocusArea',area);
      check('DLSS 5 area shows the times of the chosen model, under it and in its list',got[0] === '10.8,9.3,7.9,6.4,4.8' && got[1] === '6.3,5.4,4.6,3.6,2.7' && got[2] === got[0],got.join(' / ')); }
    { // Only the model changes, with the same file and area: the time shown changes with it, back and forth.
      const saved = ui.state.savedRuntime, own = ui.profile.neuralRuntimePath, model = ui.profile.neuralModel, area = ui.profile.neuralFocusArea, got = [];
      const time = chosen => { edit('neuralModel',chosen); got.push($('mean-neuralFocusArea').textContent.match(/([\d.]+) ms/)?.[1] ?? '-'); };
      ui.state.savedRuntime = {...saved,version:'310.9.16.0',path:'',originalPath:'',savedAt:0}; edit('neuralRuntimePath',''); edit('neuralFocusArea',80);
      time('Original'); time('Faster'); time('Original'); time('Faster');
      check('Changing only the DLSS 5 model changes the time shown',got.join() === '7.9,4.6,7.9,4.6',got.join());
      edit('neuralRuntimePath','C:/own/nvngx_dlssnr.dll'); got.length = 0; time('Original'); time('Faster');
      check('A DLSS 5 file of unknown version shows the times of Original',got.join() === '7.9,7.9',got.join());
      ui.state.savedRuntime = saved; edit('neuralRuntimePath',own); edit('neuralModel',model); edit('neuralFocusArea',area); }
    let failure = false; try { await ui.run('preview'); } catch(e) { failure = /nvngx_dlssnr/.test(e.message); }
    check('Missing neural DLL reported by Review files',failure && $('statusTitle').textContent === 'Needs attention');
    $('launch').click(); await waitIdle();
    check('Launch DCS with a missing neural DLL stops before writing anything and says why',ui.state.originals.count === 0 && !ui.state.launchReady && $('statusTitle').textContent === 'Needs attention' && /nvngx_dlssnr/.test($('status').textContent));
    $('statusDot').classList.remove('error'); $('toast').hidden = true;
    // Only a file that passes the deployment checks is kept as the app's runtime copy.
    let copyRefused = false; try { await ui.saveRuntime(window.offlineFixture.invalidRuntimePath); } catch(e) { copyRefused = /NVIDIA signature|310\.8|not NVIDIA's DLSS 5 runtime/.test(e.message); }
    check('A runtime file without a valid NVIDIA signature is not saved',copyRefused && !ui.state.savedRuntime && $('savedRuntime').hidden && $('featureNotes-dlss5').textContent.includes('Select file'));
    await ui.run('resetNeural'); check('Advanced reset preserves intensity and pipeline',ui.profile.neuralLocalTone === 1 && ui.profile.neuralIntensity === .42 && ui.profile.neuralRendering);
    if (window.offlineFixture.neuralRuntimePath) {
      for (const route of ['Pimax','SboysSteamVr']) {
        select(route,{quad:true,dlss:true,framegen:true});
        edit('neuralRendering',true); edit('neuralRuntimePath',window.offlineFixture.neuralRuntimePath);
        edit('neuralLocalTone',1.12); edit('neuralColorStrength',.87); edit('quadFocusScale',150); edit('flowPreset','Slow');
        edit('fpsLimit','MatchRefresh'); edit('refreshFromHeadset',false); edit('headsetRefreshHz',90);
        await ui.run('preview'); check(route+' supplied neural DLL verified through web bridge',ui.plan.files.some(f => f.path.endsWith('nvngx_dlssnr.dll')));
        { const need = ui.state.cadence.requiredRenderedFps; check(route+' combined neural pipeline carries the frame limit DCS needs (the refresh rate with Only when needed)',need === 90 && ui.state.cadence.dcsCap === need && ui.plan.files.some(f => f.luaChanges?.some(c => c.path === 'graphics.maxFPS' && c.installedRaw === String(need)))); }
        await ui.run('launch'); check(route+' neural + framegen + foveation deployed from WebView2',ui.state.launchReady && ui.matchesApplied());
        const neuralVerified = await ui.request('launchCheck'); check(route+' neural launch contract checked without DCS',/^Launch contract verified: \S/.test(neuralVerified?.report ?? ''));
        await ui.run('restore'); check(route+' neural deployment restored',!ui.state.launchReady && ui.state.originals.count === 0);
      }
      // Selected once: the app keeps a verified copy, and a profile without a runtime path uses it.
      const kept = await ui.saveRuntime(window.offlineFixture.neuralRuntimePath);
      check('A selected neural DLL is verified and kept as the app copy',/^310[.,][89][.,]/.test(kept.savedRuntime?.version ?? '') && /[\\/]runtimes[\\/]nvngx_dlssnr\.dll$/i.test(kept.savedRuntime.path));
      select('Pimax',{quad:true,dlss:true,framegen:true}); edit('neuralRuntimePath','');
      check('With a saved copy DLSS 5 no longer asks for the file and shows where the copy lives',!ui.profile.neuralRuntimePath && !$('featureNotes-dlss5').textContent.includes('Select file') && !$('featureSummary-dlss5').textContent.includes('missing') && !need('dlss5') && $('savedRuntime').textContent.includes('Saved copy · version '+kept.savedRuntime.version) && $('savedRuntime').textContent.includes(kept.savedRuntime.path) && $('savedRuntime').textContent.includes(window.offlineFixture.neuralRuntimePath) && !!$('forgetRuntime') && !!$('changeRuntime') && $('runtimeSearch').hidden);
      await ui.run('preview'); check('Preview deploys the saved copy for a profile without a runtime path',ui.plan.files.some(f => f.path.endsWith('nvngx_dlssnr.dll')));
      await ui.forgetRuntime(); check('Forget deletes the saved copy and the file is asked for again, with its name to search for',!ui.state.savedRuntime && $('savedRuntime').hidden && !$('runtimeSearch').hidden && $('runtimeSearchText').textContent.includes('unofficial') && $('featureNotes-dlss5').textContent.includes('Select file') && !ui.plan);
    }
    for(const field of ui.fields.filter(f => f.type === 'number')) {
      edit(field.path,field.values[0]); check(field.path+' minimum accepted',!ui.invalid.has(field.path));
      edit(field.path,field.values[1]); check(field.path+' maximum accepted',!ui.invalid.has(field.path));
      edit(field.path,field.values[1]+1); check(field.path+' invalid entry rejected',ui.invalid.has(field.path));
      // Back to a value in range; a whole-number field (0 to 500 ms) takes a whole number.
      const back = field.path === 'neuralPaperWhiteScale' ? 1 : field.path.includes('Motion') ? 1 : Math.max(field.values[0],Math.min(field.values[1],.55));
      edit(field.path,Number.isInteger(field.values[2]) ? Math.round(back) : back);
    }
    // Values with a rule across fields: daylight at least 4 times the full-night level, pupil 0 (automatic) or 2 to 8 mm.
    edit('nightVisionScotopic',.005); edit('nightVisionPhotopic',5); edit('gazeDofPupilMm',0);
    edit('foveaWidth',.55); edit('foveaHeight',.45); edit('quadFocusScale',150); edit('quadSharpening',.7); edit('quadEdgeBlend',.2); edit('neuralWorkingScale',.75); edit('neuralIntensity',.35);
    edit('headsetRefreshHz',90); edit('renderedFpsCap',45); edit('fpsLimit','MatchRefresh');
    edit('foveatedDlss',false); // Foveated Super Resolution is a stereo-only DLSS-page option, independent of the checklist.
    // The DLSS row covers DLSS 5 and, in stereo, Foveated Super Resolution alone; Pimax native comes back once DLSS 5 no longer forces the bundled provider.
    select('Pimax',{...ui.featureState(ui.profile),quad:true,dlss:false}); edit('quadViews','PimaxNative');
    $('featureCheck-dlss5').click(); check('DLSS on moves Pimax native to bundled Quad Views',ui.profile.quadViews === 'QuadViewsFoveated' && ui.profile.neuralRendering);
    $('featureCheck-dlss5').click(); check('Pimax native comes back when DLSS is turned off',ui.profile.quadViews === 'PimaxNative' && !ui.profile.neuralRendering && !ui.profile.foveatedDlss);
    edit('foveatedDlss',true);
    check('With Quad Views Foveated Super Resolution says why it does not turn on',!ui.profile.foveatedDlss && need('fsr').startsWith('Works without Quad Views only.') && !$('featureCheck-dlss5').checked && ui.profile.quadViews === 'PimaxNative' && !$('input-quadViews').querySelector('[value=PimaxNative]').disabled);
    $('featureCheck-quad').click(); $('featureCheck-quad').click(); check('Quad Views turned back on uses the provider last selected',ui.profile.quadViews === 'PimaxNative');
    // Stereo Foveated Super Resolution: shown for stereo, and Cheeky writes ratios of at least 0.2, and the page says so.
    $('featureCheck-quad').click(); edit('foveatedDlss',true);
    check('Without Quad Views Foveated Super Resolution turns on, needs nothing and leaves DLSS 5 off',ui.profile.foveatedDlss && !need('fsr') && $('tab-fsr').classList.contains('on') && !$('featureCheck-dlss5').checked && !$('input-quadViews').querySelector('[value=PimaxNative]').disabled);
    edit('foveatedDlss',false); check('Foveated Super Resolution turns off on its own tab',!ui.profile.foveatedDlss && !ui.profile.neuralRendering && ui.profile.quadViews === 'None');
    edit('foveatedDlss',true); edit('foveaWidth',.15);
    check('Stereo Foveated Super Resolution shows the 0.2 Cheeky writes',$('help-foveaWidth').textContent.includes('0.2 is written') && ui.effectiveFovea(ui.profile).w === .2 && !$('help-foveaHeight').textContent.includes('is written'));
    edit('foveaWidth',.55);
    // Its own presets and periphery: shown only while it is on, and the periphery is not Quad Views' value.
    { const srKeys = ['foveatedDlssCenterPreset','foveatedDlssPeripheryPreset','foveatedDlssPeripheralScale'], was = {c:ui.profile.foveatedDlssCenterPreset,p:ui.profile.foveatedDlssPeripheryPreset,s:ui.profile.foveatedDlssPeripheralScale}, quadPeriphery = ui.profile.peripheralScale;
      check('Foveated Super Resolution shows its focus preset, periphery preset and periphery resolution in its own group',srKeys.every(k => !$('setting-'+k).hidden && $('setting-'+k).closest('#group-fsr')) && !$('setting-peripheralScale'));
      edit('foveatedDlssCenterPreset',11); edit('foveatedDlssPeripheryPreset',13); edit('foveatedDlssPeripheralScale',.6);
      check('Its presets are stored as numbers and its periphery leaves Quad Views\' alone',ui.profile.foveatedDlssCenterPreset === 11 && ui.profile.foveatedDlssPeripheryPreset === 13 && ui.profile.foveatedDlssPeripheralScale === .6 && ui.profile.peripheralScale === quadPeriphery && ui.effectiveFovea(ui.profile).periphery === .6);
      check('The periphery preset has no "same as DCS" choice',[...$('input-foveatedDlssPeripheryPreset').options].map(o => o.value).join() === '5,11,12,13');
      edit('foveatedDlss',false); check('With Foveated Super Resolution off its presets and periphery are hidden',srKeys.every(k => $('setting-'+k).hidden));
      edit('foveatedDlss',true); edit('foveatedDlssCenterPreset',was.c); edit('foveatedDlssPeripheryPreset',was.p); edit('foveatedDlssPeripheralScale',was.s); }
    $('featureCheck-quad').click();
    check('Turning Quad Views on turns Foveated Super Resolution off',ui.profile.quadViews === 'PimaxNative' && !ui.profile.foveatedDlss && !$('featureCheck-dlss5').checked);
    edit('quadViews','QuadViewsFoveated'); edit('neuralRendering',true);
    const wizard = window.setupWizard, beforeWizard = JSON.stringify(ui.profile);
    const pick = (id,value) => { $(id).value = value; $(id).dispatchEvent(new Event('change')); };
    $('guidedSetup').click(); check('Guided setup opens with a three-step stepper',$('setupDialog').open && $('setupSteps').children.length === 3);
    $('setupClose').click(); check('Cancel setup preserves the exact draft',JSON.stringify(ui.profile) === beforeWizard);
    wizard.open(); check('Guided setup chooses with the same feature checkboxes',$('setupFeatures').querySelectorAll('input[type=checkbox]').length === 5);
    pick('setupRoute','SboysSteamVr'); wizard.choose({features:{quad:true,dlss:false,framegen:false,boost:false}}); pick('setupGaze','EyeTracked');
    await wizard.next();
    check('Wizard blocks missing registered driver',wizard.step === 1 && $('setupNext').disabled && wizard.report.checks.some(c => c.id === 'sboys-registration' && c.state === 'Error'));
    check('Wizard lists problems first and folds passed checks',$('setupChecks').querySelectorAll('.readiness-item.Pass').length === 0 && !!$('setupBody').querySelector('.setup-passed'));
    check('Wizard probe does not overwrite the current quality draft',JSON.stringify(ui.profile) === beforeWizard);
    $('setupClose').click(); wizard.open();
    pick('setupRoute','Pimax'); wizard.choose({features:{quad:false,dlss:false,framegen:false,boost:false}});
    check('Focus movement is hidden for a pipeline without Quad Views',$('setupGazeRow').hidden);
    await wizard.next(); const originalPath = $('setupPath-dcs').value; $('setupPath-dcs').value += '.missing'; $('setupPath-dcs').dispatchEvent(new Event('input')); await wizard.check();
    check('Wizard rejects a missing game path and opens the file paths',!wizard.report.canPrepare && $('setupNext').disabled && $('setupBody').querySelector('.setup-files').open);
    check('Wizard uses the Checks words: To fix first, a To fix group, DCS files',$('setupBody').querySelector('h3').textContent === 'To fix first' && $('setupChecks').querySelector('.setup-group.fix')?.textContent === 'To fix' && $('setupBody').querySelector('.setup-files summary').textContent === 'DCS files' && $('setupBody').textContent.includes('DCS settings file'));
    $('setupPath-dcs').value = originalPath; $('setupPath-dcs').dispatchEvent(new Event('input')); await wizard.check();
    check('Wizard verifies the baseline files without claiming headset validation',wizard.report.canPrepare && wizard.report.checks.some(c => c.state === 'Manual'));
    check('Wizard retains precise custom quality and pacing',wizard.candidate.quadFocusScale === ui.profile.quadFocusScale && wizard.candidate.neuralLocalTone === ui.profile.neuralLocalTone && wizard.candidate.neuralWorkingScale === ui.profile.neuralWorkingScale && wizard.candidate.fpsLimit === 'MatchRefresh' && wizard.candidate.headsetRefreshHz === 90);
    await wizard.next(); check('Wizard ends on the same single Launch DCS and writes nothing before it',wizard.step === 2 && !ui.state.launchReady && $('setupNext').textContent.startsWith('Launch DCS') && ui.state.originals.count === 0);
    const wizardCandidate = JSON.stringify(wizard.candidate);
    await wizard.next(); check('Wizard Launch DCS applies the checked profile and closes',!$('setupDialog').open && ui.state.launchReady && ui.matchesApplied() && ui.profile.id === JSON.parse(wizardCandidate).id && ui.state.status.includes('DCS was not started'));
    // A second launch replaces the applied profile: the new draft is written over it, no restore step in between.
    const firstApplied = ui.state.appliedName, firstAt = ui.state.originals.lastActionAt;
    edit('frameGen','Nvidia'); $('launch').click(); await waitIdle();
    check('Launch switches profiles by writing over the applied one',ui.state.launchReady && ui.state.originals.lastActionAt !== firstAt && ui.state.report.includes(' over '+firstApplied) && ui.matchesApplied());
    wizard.open(); pick('setupRoute','Pimax'); wizard.choose({features:{quad:false,dlss:false,framegen:false,boost:false}}); await wizard.next();
    check('Wizard accepts an applied profile as replaceable',wizard.report.canPrepare && wizard.report.checks.some(c => c.id === 'active-backup' && c.state === 'Pass') && $('setupNext').textContent === 'Continue' && $('setupBody').textContent.includes('Launch DCS writes the new one over it'));
    { const beforeKeep = JSON.stringify(ui.profile); await wizard.next(); $('setupUseDraft').click();
      check('Wizard can keep its choice as the draft without launching',!$('setupDialog').open && JSON.stringify(ui.profile) !== beforeKeep && !ui.profile.frameGen.startsWith('Nvidia') && !ui.matchesApplied() && ui.state.launchReady); }
    await ui.run('restore'); check('Wizard deployments restored',!ui.state.launchReady && ui.state.originals.count === 0);
    await ui.run('preview'); edit('frameGen','Nvidia'); check('Editing after the wizard drops the reviewed file list',!ui.plan && $('fileCount').textContent === '');
    // The DCS launcher: refused, and said so, only when this app runs inside a job that forbids breakaway.
    check('The launcher option reports whether the DCS launcher can start the game here',typeof ui.state.launcherBlocked === 'boolean' && typeof ui.state.launcherUnknown === 'boolean' && (!ui.state.launcherBlocked || ($('setting-keepDcsLauncher').textContent.includes('error 5') && (ui.profile.keepDcsLauncher || $('input-keepDcsLauncher').disabled))));
    if (ui.state.launcherBlocked) { ui.profile.keepDcsLauncher = true; ui.invalidate(); await ui.run('refresh'); check('With the launcher kept, Checks says why it cannot start the game',ui.checkItems().some(c => c.id === 'dcs-launcher' && c.group === 'fix')); ui.profile.keepDcsLauncher = false; ui.invalidate(); await ui.run('refresh'); }
    else { ui.profile.keepDcsLauncher = true; ui.invalidate(); await ui.run('refresh'); check('With the launcher kept and no job in the way, nothing blocks it',ui.profile.keepDcsLauncher && !ui.checkItems().some(c => c.id === 'dcs-launcher' && c.group === 'fix')); ui.profile.keepDcsLauncher = false; ui.invalidate(); await ui.run('refresh'); }
    // Packed distant trees rides on Faster distant trees: greyed out, with its reason, while that is off or Engine
    // Optimizations is off; usable again when both are on.
    { const before = JSON.parse(JSON.stringify(ui.profile)), f = ui.fields.find(x => x.path === 'engineBillboardPack');
      const set = async p => { Object.assign(ui.profile,p); ui.invalidate(); await ui.run('refresh'); };
      const why = () => f && f.element.classList.contains('inactive') && f.input.disabled ? [].concat(typeof f.why === 'function' ? f.why(ui.profile) : f.why)[0] : null;
      await set({engineOptimizations:true,engineBillboardSpread:true,engineBillboardPack:true}); const usable = f && why() === null;
      await set({engineBillboardSpread:false}); const needsSpread = why() === 'Turn on Faster distant trees first.';
      await set({engineOptimizations:false,engineBillboardSpread:true}); const needsEngine = String(why()).includes('Turn on Engine Optimizations');
      check('Packed distant trees needs Faster distant trees and Engine Optimizations, and says which',usable && needsSpread && needsEngine);
      await set(before); }
    // VectorXR head rotation: off by default, on the VR add-ons page; it can be turned on, and has its row on Home, with VectorXR found;
    // kept on, its Checks lines are never a blocker (VectorXr.Checks), and Optimizations only hides the switch.
    { const f = ui.fields.find(x => x.path === 'keepVectorXrHeadRotation'), addOnsBefore = ui.state.addOns;
      ui.state.addOns = []; ui.invalidate();
      check('Without VectorXR, head rotation says to install it and has no row on Home',!f.element.hidden && f.input.disabled && !f.condition(ui.profile) && f.condition({...ui.profile,keepVectorXrHeadRotation:true}) && $('group-rotation').querySelector('.group-why').textContent === 'Install VectorXR first.' && $('feature-rotation').hidden);
      ui.state.addOns = [{name:'XR_APILAYER_DIENERTECH_VECTORXR',title:'VectorXR',note:'Off for DCS: DCS Control does its work. Other games keep it.',state:'ok',canTurnOff:false}]; ui.invalidate();
      check('With VectorXR it can be turned on, on Home too',!f.input.disabled && !$('feature-rotation').hidden && !$('featureCheck-rotation').disabled);
      check('Keep VectorXR head rotation starts off, on the VR add-ons page',!ui.profile.keepVectorXrHeadRotation && f.page === 'addons' && Boolean($('panel-addons').querySelector('#setting-keepVectorXrHeadRotation')) && $('help-keepVectorXrHeadRotation').textContent.includes('Pivot'));
      edit('keepVectorXrHeadRotation',true); await ui.run('refresh');
      check('Kept on, VectorXR never blocks the launch',ui.profile.keepVectorXrHeadRotation === true && !ui.checkItems().some(c => c.id.startsWith('vectorxr') && c.group === 'fix'));
      check('Optimizations only hides it',f.hide({...ui.profile,desktop:true}) && !f.hide(ui.profile));
      edit('keepVectorXrHeadRotation',false); await ui.run('refresh'); check('and it turns off again',!ui.profile.keepVectorXrHeadRotation);
      { const offered = ui.state.addOnOffers, keys = ['toolkitOff','oneCpuManager','headRotation','reShadeVrem'].map(id => 'addOnOfferClosed:'+id), closed = keys.map(k => localStorage.getItem(k)), layersOff = ui.profile.layersOffForDcs, boosted = ui.profile.cpuBoost; keys.forEach(k => localStorage.removeItem(k));
        const shown = id => Boolean($('offer-'+id)), offer = (...ids) => { ui.state.addOnOffers = ids; ui.renderAddOnOffers(); }, press = (what,id) => $('offer-'+id).querySelector(`[data-offer-${what}]`).click();
        offer(); const none = $('addOnOffers').hidden; offer('toolkitOff','headRotation');
        check('Home offers what the backend found about the VR add-ons, and nothing else',none && shown('toolkitOff') && shown('headRotation'));
        press('apply','headRotation'); check('Turn on switches head rotation on and its offer goes',ui.profile.keepVectorXrHeadRotation === true && f.input.checked && !shown('headRotation') && shown('toolkitOff'));
        press('apply','toolkitOff'); check('Turn off for DCS names OpenXR Toolkit in the profile and its offer goes',JSON.stringify(ui.profile.layersOffForDcs) === '["XR_APILAYER_MBUCCHIA_toolkit"]' && $('addOnOffers').hidden);
        ui.profile.cpuBoost = true; offer('oneCpuManager'); const lasso = shown('oneCpuManager'); press('apply','oneCpuManager');
        check('With Process Lasso running, Home says to let one manage DCS and can turn CPU Boost off',lasso && ui.profile.cpuBoost === false && !shown('oneCpuManager'));
        { const engine = ui.profile.engineOptimizations; ui.profile.engineOptimizations = true; offer('reShadeVrem'); const told = shown('reShadeVrem') && !$('offer-reShadeVrem').querySelector('[data-offer-apply]');
          ui.profile.engineOptimizations = false; offer('reShadeVrem'); check('With ReShade in DCS, Home says what stays off, while Engine Optimizations is on',told && !shown('reShadeVrem')); ui.profile.engineOptimizations = engine; }
        ui.profile.cpuBoost = boosted; ui.profile.layersOffForDcs = layersOff; edit('keepVectorXrHeadRotation',false); await ui.run('refresh');
        offer('toolkitOff','headRotation'); press('close','headRotation'); offer('toolkitOff','headRotation');
        check('Closed, an offer stays away, and only that one',!shown('headRotation') && shown('toolkitOff'));
        // Foveated frame generation, only after a flight at the graphics card's limit and with an eye-tracked focus that suits it.
        { const saved = JSON.stringify(ui.profile), flown = ui.flight, applied = ui.state.appliedDraft, seen = localStorage.getItem('addOnOfferClosed:foveatedFg'); localStorage.removeItem('addOnOfferClosed:foveatedFg');
          const at = (cap, set = {}, framegen = {}) => { Object.assign(ui.profile,{desktop:false,frameGen:'Nvidia',quadViews:'QuadViewsFoveated',quadViewsLayerDirectory:'',gaze:'EyeTracked',foveaSource:'Profile',foveaWidth:.35,foveaHeight:.35,frameGenFoveated:false},set); ui.flight = {running:false, flight:{cap, framegen}}; offer(); return shown('foveatedFg'); };
          const busyCard = {gpuReports:8, reports:10}, wanted = at(busyCard), not = [at({gpuReports:3, reports:10}), at({gpuReports:3, reports:3}), at(undefined), at(busyCard,{gaze:'Fixed'}), at(busyCard,{frameGen:'FidelityFx'}), at(busyCard,{quadViews:'None'}), at(busyCard,{foveaWidth:.8, foveaHeight:.8}), at(busyCard,{frameGenFoveated:true}), at(busyCard,{},null)];
          ui.state.appliedDraft = {...ui.profile, frameGenFoveated:true}; not.push(at(busyCard)); ui.state.appliedDraft = null;
          at(busyCard); press('apply','foveatedFg');
          check('Home suggests Foveated frame generation only after a flight at the graphics card\'s limit, and turns it on',wanted && not.every(x => !x) && ui.profile.frameGenFoveated === true && !shown('foveatedFg'));
          ui.flight = flown; ui.state.appliedDraft = applied; Object.assign(ui.profile,JSON.parse(saved)); ui.invalidate(); if (seen !== null) localStorage.setItem('addOnOfferClosed:foveatedFg',seen); }
        // The headset's tips: without Quad Views where nothing follows the eyes, with it on a Quest Pro at the graphics card's limit.
        { const saved = JSON.stringify(ui.profile), flown = ui.flight, ids = ['quadFixed','quadTracked'].map(id => 'addOnOfferClosed:'+id), seen = ids.map(k => localStorage.getItem(k)); ids.forEach(k => localStorage.removeItem(k));
          const quest = {desktop:false,runtime:'VirtualDesktop',questPro:false,metaLink:false,steamVrHeadset:false,picoConnect:false,quadViews:'QuadViewsFoveated',quadViewsLayerDirectory:'',gaze:'Fixed',neuralRendering:false,foveatedDlss:false,frameGenFoveated:false,farDepth:false,quadHeadFocus:false};
          const at = (id, set = {}, cap = null) => { Object.assign(ui.profile,quest,set); ui.flight = cap && {running:false, flight:{cap}}; offer(); return shown(id); }, busyCard = {gpuReports:8, reports:10}, pro = {questPro:true,gaze:'EyeTracked',quadViews:'None'};
          const not = [at('quadFixed',{quadViews:'None'}), at('quadFixed',{questPro:true,gaze:'EyeTracked'}), at('quadFixed',{runtime:'Pimax'}), at('quadFixed',{neuralRendering:true}), at('quadFixed',{farDepth:true}), at('quadFixed',{quadHeadFocus:true}), at('quadTracked',pro), at('quadTracked',pro,{gpuReports:3, reports:10}), at('quadTracked',{quadViews:'None'},busyCard)];
          const others = [at('quadFixed',{metaLink:true}), at('quadFixed',{runtime:'SboysSteamVr',steamVrHeadset:true})], fixed = at('quadFixed'); press('apply','quadFixed'); const off = ui.profile.quadViews === 'None' && !shown('quadFixed');
          const tracked = at('quadTracked',pro,busyCard); press('apply','quadTracked');
          check('Home suggests no Quad Views without eye tracking, and Quad Views on a Quest Pro at the graphics card\'s limit',fixed && off && others.every(Boolean) && tracked && ui.profile.quadViews !== 'None' && !shown('quadTracked') && not.every(x => !x));
          ui.flight = flown; Object.assign(ui.profile,JSON.parse(saved)); ui.invalidate(); ids.forEach((k,i) => { if (seen[i] !== null) localStorage.setItem(k,seen[i]); }); }
        keys.forEach((k,i) => closed[i] === null ? localStorage.removeItem(k) : localStorage.setItem(k,closed[i])); offer(...offered); }
      ui.state.addOns = addOnsBefore; ui.invalidate(); }
    // Other VR add-ons (OtherLayers.AddOns): one line per program; Off for DCS only where the backend offers it, kept in
    // layersOffForDcs by layer name, empty again when the last one is turned back on.
    { const was = ui.state.addOns, before = ui.profile.layersOffForDcs;
      ui.state.addOns = []; ui.invalidate();
      check('VR add-ons: none found says so, with no mark in the rail',$('addOnList').textContent.includes('None found') && !$('navState-programs').classList.contains('warn'));
      ui.state.addOns = [{name:'XR_APILAYER_FREDEMMOTT_OpenKneeboard',title:'OpenKneeboard',note:'Works alongside these settings.',state:'ok',canTurnOff:true},
        {name:'XR_APILAYER_MBUCCHIA_toolkit',title:'OpenXR Toolkit',note:'Does not work with Quad Views.',state:'warn',canTurnOff:true},
        {name:'XR_APILAYER_DIENERTECH_VECTORXR',title:'VectorXR',note:'Off for DCS: DCS Control does its work. Other games keep it.',state:'ok',canTurnOff:false}];
      ui.profile.layersOffForDcs = []; ui.invalidate();
      const rows = [...$('addOnList').querySelectorAll('.addon-row')], box = name => $('addOnList').querySelector(`input[data-off="${name}"]`);
      check('Other VR add-ons: a line each, a switch only where it can be turned off',rows.length === 3 && rows[1].classList.contains('warn') && Boolean(box('XR_APILAYER_MBUCCHIA_toolkit')) && !box('XR_APILAYER_DIENERTECH_VECTORXR') && !box('XR_APILAYER_MBUCCHIA_toolkit').checked);
      check('The rail marks VR add-ons when one needs a look',!$('navState-programs').hidden && $('navState-programs').classList.contains('warn'));
      const toolkit = box('XR_APILAYER_MBUCCHIA_toolkit'); toolkit.checked = true; toolkit.dispatchEvent(new Event('change',{bubbles:true}));
      check('Off for DCS goes into the profile by layer name',JSON.stringify(ui.profile.layersOffForDcs) === '["XR_APILAYER_MBUCCHIA_toolkit"]');
      let again = box('XR_APILAYER_MBUCCHIA_toolkit'); check('and the switch shows it, with no mark left in the rail',Boolean(again?.checked) && !$('navState-programs').classList.contains('warn'));
      // Through the app and back: the draft keeps the choice (the backend's list replaces the injected one).
      await ui.run('refresh'); check('The choice survives a round trip through the app',JSON.stringify(ui.profile.layersOffForDcs) === '["XR_APILAYER_MBUCCHIA_toolkit"]');
      ui.state.addOns = [{name:'XR_APILAYER_MBUCCHIA_toolkit',title:'OpenXR Toolkit',note:'Off for DCS. Other games keep it.',state:'info',canTurnOff:true}]; ui.invalidate();
      again = box('XR_APILAYER_MBUCCHIA_toolkit'); again.checked = false; again.dispatchEvent(new Event('change',{bubbles:true}));
      check('Back on: the list is empty again, as a new profile has it',Array.isArray(ui.profile.layersOffForDcs) && ui.profile.layersOffForDcs.length === 0);
      check('A new profile has the empty list',Array.isArray(before));
      ui.profile.layersOffForDcs = before; ui.state.addOns = was; ui.invalidate(); await ui.run('refresh'); }
    // Foveated frame generation: greyed out with its reason where it cannot run; left on there, the switch stays usable
    // and Checks says that it does not run.
    { const before = JSON.parse(JSON.stringify(ui.profile)), f = ui.fields.find(x => x.path === 'frameGenFoveated');
      const set = async p => { Object.assign(ui.profile,p); ui.invalidate(); await ui.run('refresh'); };
      const why = () => f.element.classList.contains('inactive') && f.input.disabled ? [].concat(typeof f.why === 'function' ? f.why(ui.profile) : f.why)[0] : null;
      const needs = () => ui.checkItems().find(c => c.id === 'foveated-fg-needs');
      await set({desktop:false,frameGen:'Nvidia',runtime:'Pimax',quadViews:'QuadViewsFoveated',quadViewsLayerDirectory:null,frameGenFoveated:false});
      const can = why() === null && !needs();
      // Focus layer: no choice any more (foveated frame generation always sends Opaque focus), with it on or off.
      const noLayerOff = !$('setting-frameGenFocusLayer'); await set({frameGenFoveated:true});
      const noLayerOn = !$('setting-frameGenFocusLayer') && !ui.fields.some(f => f.path === 'frameGenFocusLayer'); await set({frameGenFoveated:false});
      check('Foveated frame generation has no Focus layer choice (Opaque focus is built in)',noLayerOff && noLayerOn);
      await set({frameGen:'FidelityFx'}); const other = why() === 'NVIDIA frame generation only.' && !needs();
      await set({frameGen:'Nvidia',quadViews:'PimaxNative'}); const native = String(why()).includes('bundled Quad Views');
      await set({frameGenFoveated:true}); const idle = needs();
      const said = why() === null && idle?.group === 'check' && idle.title === 'Foveated frame generation' && idle.action?.reveal === 'frameGenFoveated' && idle.text.includes('does not run');
      await set({frameGen:'Off'}); const off = String(why()).includes('rame generation') && !needs();
      await set(before);
      check('Foveated frame generation says why it is greyed out, and Checks says when it is on but does not run',can && other && native && said && off && !needs()); }
    let offlineDownloadRejected = false; try { await ui.run('prepareSboys'); } catch(e) { offlineDownloadRejected = /Network downloads are disabled/.test(e.message); } check('Unbundled driver download is blocked in offline fixtures',offlineDownloadRejected);
    // Final screenshots show a complete configurable route, without an applied game modification.
    edit('quadViews','QuadViewsFoveated'); edit('foveatedDlss',true);
    check('With Quad Views Foveated Super Resolution never turns on, and the focus adapter follows DLSS 5',!ui.profile.foveatedDlss && ui.profile.quadFocusAdapter === Boolean(ui.profile.neuralRendering) && !$('featureSummary-dlss5').textContent.includes('Foveated'));
    await ui.run('refresh'); $('toast').hidden = true;
    // Presets: named copies kept by the app; every edit goes into the active one. The button next to Home's title switches and saves
    // a new one; the Presets page manages them.
    { ui.navigate('home'); const until = async test => { for (let i = 0; i < 1500 && !test(); i++) await sleep(20); return test(); };
      const act = settle, saved = async () => { await sleep(250); return until(() => $('presetSaved').textContent === 'Saved'); };
      const names = () => ui.state.presets.items.join('|'), before = ui.profile.quadSharpening, card = name => $('presetCards').querySelector(`[data-name="${name}"]`), press = (name,what) => card(name).querySelector(`[data-act=${what}]`).click();
      const typeIn = (name,value) => act(() => { const form = card(name).querySelector('form'); form.querySelector('input').value = value; form.requestSubmit(); });
      check('Presets start empty: the top bar says No preset, and the Presets page explains what a preset is',$('presetName').textContent === 'No preset' && $('presetButton').closest('.top') && $('presetList').textContent.includes('No presets yet') && $('presetCards').textContent.includes('named copy of all settings') && $('navState-presets').hidden);
      $('presetSaveNew').click(); const formOpen = !$('presetPageForm').hidden; await act(() => { $('presetPageInput').value = 'Day: flying?'; $('presetPageForm').requestSubmit(); });
      check('Save as a new preset (Home) keeps the settings under a clean name and makes it the active one',formOpen && ui.state.presets.active === 'Day flying' && names() === 'Day flying' && $('presetName').textContent === 'Day flying' && $('presetPageForm').hidden);
      edit('quadSharpening',.21); const savedDay = await saved();
      ui.navigate('presets'); $('presetPageNew').click(); const pageForm = !$('presetPageForm').hidden; await act(() => { $('presetPageInput').value = 'Night'; $('presetPageForm').requestSubmit(); });
      edit('quadSharpening',.44); const savedNight = await saved();
      check('The Presets page lists each preset with what it runs and when it changed, the active one marked',pageForm && $('presetCards').querySelectorAll('.preset-card').length === 2 && card('Night').classList.contains('active') && card('Night').querySelector('.tag.good')?.textContent === 'In use' && !card('Night').querySelector('[data-act=use]') && card('Day flying').querySelector('.preset-card-summary').textContent === ui.profile.name
        && card('Day flying').textContent.includes('Changed ') && $('presetCurrentTitle').textContent === 'Night' && $('presetCount').textContent.startsWith('2 presets'));
      await act(() => press('Day flying','use')); const day = ui.profile.quadSharpening, dayActive = ui.state.presets.active;
      ui.navigate('home'); await act(() => $('presetList').querySelector('[data-preset="Night"]').click());
      check('Every edit is saved into the active preset, and Use brings back each preset with its own values',savedDay && savedNight && day === .21 && dayActive === 'Day flying' && ui.profile.quadSharpening === .44 && ui.state.presets.active === 'Night' && $('input-quadSharpening').value === '0.44');
      // A save that fails stops a preset switch (code review 2026-12-11, 03): Night and Day flying stay as they were, the
      // edit stays on screen, marked Not saved, and a message says why. The next edit saves again.
      { ui.draftTest.failNext = true; edit('quadSharpening',.55); await act(() => $('presetList').querySelector('[data-preset="Day flying"]').click());
        const stopped = ui.state.presets.active === 'Night' && ui.profile.quadSharpening === .55 && $('presetSaved').textContent === 'Not saved' && $('toastText').textContent.startsWith('Your last change could not be saved');
        edit('quadSharpening',.44); const resaved = await saved();
        check('A failed save stops a preset switch and says so; the edit stays and the next one is saved',stopped && resaved && ui.state.presets.active === 'Night' && ui.profile.quadSharpening === .44); }
      // Close right after an edit (code review 2026-12-11, 02): the edit is saved before the window is asked to close (the
      // verification host has no window, so the close itself does nothing here).
      { ui.draftTest.quick = false; ui.draftTest.sent = []; edit('quadSharpening',.46); document.querySelector('[data-window="close"]').click();
        const order = await until(() => ui.draftTest.sent.length >= 2) && ui.draftTest.sent.join(',') === 'saveDraft,window', savedFirst = await until(() => $('presetSaved').textContent === 'Saved');
        ui.draftTest.quick = true; ui.draftTest.sent = null; edit('quadSharpening',.44); const back = await saved();
        check('Closing right after an edit saves it first, then closes',order && savedFirst && back); }
      ui.navigate('presets'); press('Night','rename'); const prefilled = card('Night').querySelector('form input').value === 'Night'; await typeIn('Night','day flying');
      check('A name already in use is refused on the preset\'s own card, and nothing changes',prefilled && card('Night').querySelector('.preset-error').textContent.includes('already exists') && names() === 'Day flying|Night' && card('Night').querySelector('form'));
      await typeIn('Night','Night ops');
      check('Rename keeps the preset active under its new name',ui.state.presets.active === 'Night ops' && names() === 'Day flying|Night ops' && $('presetName').textContent === 'Night ops' && !$('presetCards').querySelector('form'));
      press('Day flying','duplicate'); const suggested = card('Day flying').querySelector('form input').value === 'Day flying copy'; await typeIn('Day flying','Heavy mission');
      check('Duplicate makes a copy under a new name and leaves the active preset alone',suggested && names() === 'Day flying|Heavy mission|Night ops' && ui.state.presets.active === 'Night ops' && ui.profile.quadSharpening === .44);
      press('Night ops','delete'); const asked = card('Night ops').querySelector('[data-act=delete]').textContent.includes('Click again') && names().includes('Night ops'); await act(() => press('Night ops','delete'));
      check('Delete asks once in place; the settings on screen stay and no preset is active',asked && names() === 'Day flying|Heavy mission' && ui.state.presets.active === null && $('presetCurrentTitle').textContent === 'No preset' && ui.profile.quadSharpening === .44);
      { const applied = ui.matchesApplied(); if (applied) await settle(() => press('Day flying','use')); else { press('Day flying','use'); await until(() => $('askDialog').open); }
        const asks = applied || $('askDialog').open && $('askDialog').textContent.includes('will be replaced') && ui.profile.quadSharpening === .44 && ui.state.presets.active === null; if ($('askDialog').open) { $('askCancel').click(); await settle(); }
        check('Using a preset while the settings on screen are in none asks first, and Cancel keeps them',asks && (applied || ui.profile.quadSharpening === .44 && ui.state.presets.active === null)); }
      document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape'})); edit('quadSharpening',before); await saved(); }
    // A DCS that looks stuck: Home says so and offers to end it, with a second click (GitHub #21).
    { ui.navigate('home'); const poll = async data => { const r = await ui.request('dcsStatus',data); ui.state.dcsRunning = r.dcsRunning; ui.state.dcsStuck = r.dcsStuck || null; ui.state.dcsStuckIds = r.dcsStuck ? r.dcsStuckIds || [] : null; ui.renderDashboard(); return r; };
      const fine = await poll({simulate:true}), noOffer = !$('dashStatus').querySelector('[data-end-dcs]');
      const stuck = await poll({simulate:true, stuck:'NoWindow'}), button = () => $('dashStatus').querySelector('[data-end-dcs]');
      const offered = fine.dcsStuck === null && noOffer && stuck.dcsStuck === 'NoWindow' && button()?.textContent === 'End DCS' && $('pageTitle').textContent === 'DCS has no window';
      check('The offer names the DCS it is about (process id and start time, as a string: ticks pass 53 bits)',fine.dcsStuckIds == null && Array.isArray(stuck.dcsStuckIds) && stuck.dcsStuckIds.length === 1 && stuck.dcsStuckIds[0].pid === 4242 && stuck.dcsStuckIds[0].startTicks === '639012345678901234');
      // Review 07: DCS restarted between the offer and the second click: nothing is ended and the page says so. The
      // restarted DCS has the same process id and a start time one tick later: both are the same JavaScript number
      // (…248), so this holds only while the page sends the ticks back exactly as it got them.
      button().click(); await ui.request('dcsStatus',{restart:true}); await command(() => button().click());
      const after = await ui.request('dcsStatus',{});
      check('End DCS confirmed after DCS restarted ends nothing and says so',$('status').textContent === 'DCS restarted meanwhile; nothing was ended.' && after.dcsRunning && after.dcsStuckIds?.[0]?.pid === 4242 && after.dcsStuckIds[0].startTicks === '639012345678901235');
      await poll({stuck:'NoWindow'});
      button().click(); const asked = button()?.textContent === 'End DCS? Click again' && ui.state.dcsRunning;
      await command(() => button().click());
      check('A DCS with no window is offered to be ended; the second click ends it and the app is free again',offered && asked && !ui.state.dcsRunning && !button() && !(await ui.request('dcsStatus',{})).dcsRunning); }
    // DCS closed and started again between two polls: the flight before ends, with its list, and a new one starts.
    { const applied = ui.state.appliedDraft, before = ui.flightLog; ui.state.appliedDraft = ui.draft().profile; ui.flightLog = null;
      await ui.request('dcsStatus',{simulate:true}); await ui.pollDcs(); const log = ui.flightLog, first = log?.open && ui.state.dcsRunning;
      if (log) log.entries.push({id:'restart',key:'engineBeeps',at:Date.now(),from:{},to:{}});
      await ui.pollDcs(); const same = ui.flightLog === log;
      await ui.request('dcsStatus',{restart:true}); await ui.pollDcs();
      check('A DCS closed and started again between two polls starts a new flight with an empty list',first && same && log.open === false && ui.flightLog !== log && ui.flightLog.open && !ui.flightLog.entries.length && ui.state.dcsRunning);
      await ui.request('dcsStatus',{simulate:false}); await ui.pollDcs(); ui.state.appliedDraft = applied; ui.flightLog = before; }
    // A DCS started without Launch DCS (GitHub #78): Home, its rows and the DLSS 5 card say it, and it goes with the notice.
    { ui.navigate('home'); const before = ui.draft().profile;
      const poll = async data => { const r = await ui.request('dcsStatus',data); ui.state.dcsRunning = r.dcsRunning; ui.state.launchNotice = r.launchNotice ?? null; ui.showLaunchNotice(); return r.launchNotice; };
      const box = $('launchNotice'), none = box.hidden, note = key => $('featureNotes-'+rowOf(key)).textContent;
      ui.adoptDraft({profile:{...before,desktop:false,quadViews:'QuadViewsFoveated',quadFocusAdapter:true,neuralRendering:true,frameGen:'Off',pupilShift:false,depthBoost:false}}); await ui.run('refresh',ui.draft());
      const during = await poll({simulate:true,otherStart:true});
      const said = !box.hidden && box.textContent === 'DCS was started without Launch DCS. Quad Views and DLSS 5 from this profile are not active in this flight.Close DCS and start it with Launch DCS.'
        && note('quad').includes('Not active in this flight.') && note('dlss').includes('Not active in this flight.') && !note('framegen').includes('Not active')
        && /Quad Views \+ DLSS 5/.test(ui.runsWith(ui.profile)) && !/Quad Views|DLSS 5/.test(ui.runsWith(ui.profile,ui.state.launchNotice));
      ui.navigate('support'); await ui.refreshDlssFocus(); const card = $('dlssFocus').textContent.startsWith('DCS was started without Launch DCS.'); ui.navigate('home');
      const stays = (await ui.request('dcsStatus',{}))?.launchNotice?.keys.join() === 'quad,dlss';
      await poll({simulate:false,otherStart:true}); const after = box.textContent.includes('were not active in the last flight.Next time, start DCS with Launch DCS.') && note('dlss').includes('Not active in the last flight.');
      await poll({otherStart:true,otherQuad:true}); const other = note('quad').includes('Other Quad Views ran in the last flight.') && note('dlss').includes('Not active in the last flight.');
      await poll({otherStart:false}); const gone = box.hidden && !box.textContent && !note('quad').includes('Not active'); ui.navigate('support'); await ui.refreshDlssFocus(); const cardGone = !$('dlssFocus').textContent.includes('without Launch DCS'); ui.navigate('home');
      check('A DCS started without Launch DCS: Home, the rows and the DLSS 5 card name what is not active, while it runs and after it, then nothing',none && Boolean(during) && said && card && stays && after && other && gone && cardGone);
      ui.adoptDraft({profile:before}); await ui.run('refresh',ui.draft()); }
    // Before a flight: one line when programs that can be closed hold 1.5 GB or more of video memory, naming them; no
    // buttons, and nothing while DCS runs (VRAM audit 2026-12-07, item B; the host's census is the audit's idle PC).
    { ui.navigate('home'); const line = () => $('dashStatus').querySelector('.dash-vram');
      const none = !line(); await ui.request('dcsStatus',{vram:'demo'}); await ui.run('refresh'); ui.renderDashboard();
      const shown = line()?.textContent === 'Video memory: msedge 0.9, Discord 0.5, Spotify 0.2 GB can be closed (3.0 GB held outside DCS).'
        && !line().querySelector('button,a') && !/dwm|pi_server/.test(line().textContent) && document.documentElement.scrollWidth <= innerWidth;
      await ui.request('dcsStatus',{simulate:true}); await ui.run('refresh'); ui.state.dcsRunning = true; ui.renderDashboard(); const running = !line();
      await ui.request('dcsStatus',{simulate:false, vram:null}); ui.state.dcsRunning = false; await ui.run('refresh'); ui.renderDashboard();
      check('Before a flight Home names the programs holding video memory in one line, not dwm or the headset software, and says nothing while DCS runs or below 1.5 GB',none && shown && running && !line()); }
    // The same on every other page, in the top bar: a pilot is rarely on Home when DCS hangs (GitHub #21). The
    // page's own poll reads it here, as it does every 4 seconds.
    { ui.navigate('support'); const end = $('statusEndDcs'), dot = $('statusDot'), bar = () => $('statusTitle').textContent+'|'+$('status').textContent;
      const poll = async data => { await ui.request('dcsStatus',data); await ui.pollDcs(); };
      const shown = el => { const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0 && r.right <= $('launch').getBoundingClientRect().left; };
      await poll({simulate:true});
      check('A healthy running DCS reads in the top bar as before, with no End DCS',page !== 'home' && bar() === 'DCS is running|Changes apply at the next launch.' && end.hidden && !shown(end)
        && dot.className === 'status-dot' && !dot.parentElement.classList.contains('stuck') && $('launch').disabled);
      await poll({stuck:'NotResponding'});
      check('A DCS that stopped answering is named in the top bar, with End DCS next to it',bar() === 'DCS is not responding|It may still be loading a mission.' && shown(end) && end.textContent === 'End DCS');
      await poll({stuck:'Crashed'});
      check('A DCS that crashed and still shows its crash window is named in the top bar, with End DCS next to it',bar() === 'DCS has crashed|Its crash window is still open.' && shown(end) && end.textContent === 'End DCS' && dot.classList.contains('stuck'));
      { ui.navigate('home'); ui.renderDashboard(); const head = $('pageTitle').textContent, line = $('dashStatus').querySelector('.dash-main .sub')?.textContent; ui.navigate('support');
        check('On Home a crashed DCS is the headline, with its line next to End DCS (round 8 review 3)',head === 'DCS has crashed' && line === 'Its crash window is still open.'); }
      await poll({stuck:'NoWindow'});
      check('On a page other than Home the top bar says DCS has no window, with its dot marked and End DCS on the line',page !== 'home' && bar() === 'DCS has no window|It still runs in the background.'
        && shown(end) && end.textContent === 'End DCS' && dot.classList.contains('stuck') && !dot.classList.contains('error') && $('launch').disabled && document.documentElement.scrollWidth <= innerWidth);
      await ui.run('refresh');
      check('It is still said after a command (the state carries it)',ui.state.dcsStuck === 'NoWindow' && bar().startsWith('DCS has no window|') && shown(end));
      end.click(); const asked = end.textContent === 'End DCS? Click again' && ui.state.dcsRunning;
      document.body.click(); const takenBack = end.textContent === 'End DCS' && ui.state.dcsRunning;
      // One question for both places: asked in the top bar, Home's button shows it too.
      end.click(); ui.navigate('home'); const shared = $('dashStatus').querySelector('[data-end-dcs]')?.textContent === 'End DCS? Click again'; ui.navigate('support');
      check('End DCS in the top bar asks once, a click elsewhere takes the question back, and Home shows the same question',asked && takenBack && shared && end.textContent === 'End DCS? Click again');
      // Diff review 2026-12-12, F6: the confirming click while another command runs sends nothing, so the offer and
      // the DCS it names stay; the click after the command ends it. Home's button is the one a pilot can reach then
      // (the top bar hides its own while a command runs; Home draws a fresh one whenever its status is rendered).
      { ui.navigate('home'); ui.setBusy(true); ui.renderDashboard(); const home = () => $('dashStatus').querySelector('[data-end-dcs]'); home().click(); await sleep(60);
        const held = ui.state.dcsStuck === 'NoWindow' && ui.state.dcsStuckIds?.length === 1 && ui.state.dcsRunning && home()?.textContent === 'End DCS? Click again';
        ui.setBusy(false); ui.navigate('support');
        check('End DCS confirmed while another command runs keeps the offer and its question',held && shown(end) && end.textContent === 'End DCS? Click again' && bar().startsWith('DCS has no window|') && (await ui.request('dcsStatus',{})).dcsRunning); }
      ui.flight = {running:true};
      await command(() => end.click());
      check('End DCS reads the last flight again',await until(() => ui.flight && !ui.flight.running,400));
      check('The second click in the top bar ends DCS and the top bar is free again',!ui.state.dcsRunning && end.hidden && !dot.classList.contains('stuck') && !bar().startsWith('DCS ') && !(await ui.request('dcsStatus',{})).dcsRunning);
      await poll({simulate:true, stuck:'NoWindow'}); const again = bar().startsWith('DCS has no window|') && shown(end);
      await poll({stuck:null}); const healthy = bar() === 'DCS is running|Changes apply at the next launch.' && end.hidden && dot.className === 'status-dot';
      await poll({stuck:'NoWindow'}); await poll({simulate:false}); await ui.request('dcsStatus',{stuck:null});
      check('The top bar goes back as soon as DCS answers again or is gone',again && healthy && end.hidden && !dot.classList.contains('stuck') && !bar().startsWith('DCS ') && !ui.state.dcsRunning && !ui.state.dcsStuck);
      await settle(); }
    // The Engine, Pupil and Audio pages re-read their status every 5 s only while the window is shown: hidden (minimised),
    // the timer stops; shown again, the page reads its status at once and the timer starts again.
    { const setHidden = hidden => { Object.defineProperty(document,'hidden',{configurable:true,get:() => hidden}); document.dispatchEvent(new Event('visibilitychange')); };
      const until = async test => { for (let i = 0; i < 1500 && !test(); i++) await sleep(20); return test(); };
      const pages = ['engine','audio',...(ui.profile.desktop ? [] : ['pupil'])], failed = [];
      try {
        for (const id of pages) {
          setHidden(false); ui.navigate(id); const armed = await until(() => ui.statusTimers.includes(id));
          setHidden(true); const stopped = ui.statusTimers.length === 0; await sleep(150); const still = ui.statusTimers.length === 0;
          setHidden(false); const resumed = await until(() => ui.statusTimers.includes(id));
          if (!(armed && stopped && still && resumed)) failed.push(`${id} (armed ${armed}, stopped ${stopped}, still ${still}, resumed ${resumed})`);
        }
        // The page change reads the flight too: its answer first, then none until the window comes back.
        ui.navigate('home'); await waitIdle(); await sleep(1000); ui.flight = null; setHidden(true); await sleep(300);
        if (ui.flight) throw new Error('The last flight was read while the window was hidden');
        setHidden(false);
        check('Back from the taskbar, Home reads the last flight again',await until(() => ui.flight));
      } finally { delete document.hidden; }
      ui.navigate('home'); await waitIdle();
      check(`The Engine, Pupil and Audio pages stop their 5 s status timer while the window is hidden and resume when it is shown${failed.length ? ': '+failed.join('; ') : ''}`,!failed.length && pages.includes('engine')); }
    // 3D headphone audio (Audio page): off by default with the generic ears, a group with no consent
    // gate, greyed settings that say why, Small/Medium/Large, SOFA import through the converter's test double (a name
    // taken asks for another, a refused file changes nothing), Remove, its key, the guide and the status from the log.
    { const f = path => ui.fields.find(x => x.path === path), why = path => $('why-'+path).hidden ? null : $('why-'+path).textContent.replace(/ (Turn on|Go there)$/,'');
      const wasDesktop = Boolean(ui.profile.desktop), route = ui.profile.runtime;
      ui.navigate('audio');
      check('Sound is in the rail, with no consent gate',$('nav-sound') && page === 'audio' && $('pageTitle').textContent === 'Sound' && !$('group-audio').querySelector('dialog, [role=alertdialog]') && !$('input-binauralAudio').disabled);
      // (The head size itself was set to its range's ends by the number checks above; DcsVr.Tests checks the 57 cm default.)
      check('Off by default, with the generic ears selected out of the box',!ui.profile.binauralAudio && ui.profile.binauralHrtf === 'default'
        && $('input-binauralHrtf').selectedOptions[0].textContent.startsWith('Generic (KU100)'));
      check(`Off, its settings are greyed out and say why (${why('headCircumferenceCm')})`,f('headCircumferenceCm').input.disabled && why('headCircumferenceCm') === 'Turn on 3D headphone audio first.' && $('hrtfImport').disabled);
      // (The fold says the reason once, on its first row: Cockpit type repeats Close sounds per ear's.)
      check('Cockpit space is greyed out while 3D audio is off',f('cockpitSpace').input.disabled && f('cockpitSpaceFamily').input.disabled && f('cockpitSpaceCanopy').input.disabled && why('binauralNearField') === 'Turn on 3D headphone audio first.');
      edit('binauralAudio',true);
      // Cockpit space (docs/COCKPIT_SPACE.md section 7): Off / Subtle / Normal / Strong, Subtle by default, no
      // consent gate; Cockpit type and the canopy in Advanced, greyed with a reason while the space is off.
      { const seg = $('seg-cockpitSpace'), buttons = seg ? [...seg.querySelectorAll('button')] : [];
        check('Cockpit space: four choices, Subtle by default, its description',buttons.map(b => b.textContent).join('/') === 'Off/Subtle/Normal/Strong' && ui.profile.cockpitSpace === 1
          && seg.querySelector('[aria-checked="true"]').textContent === 'Subtle' && $('help-cockpitSpace').textContent === 'Reflections from canopy and panels.' && !buttons.some(b => b.disabled)
          && $('mean-cockpitSpaceFamily').textContent.includes('Fits your aircraft.') && ui.profile.cockpitSpaceFamily === 'auto' && ui.profile.cockpitSpaceCanopy === true && !f('cockpitSpaceFamily').input.disabled);
        buttons[0].click();
        check('Cockpit space Off greys Cockpit type and the canopy, with the reason',ui.profile.cockpitSpace === 0 && f('cockpitSpaceFamily').input.disabled && f('cockpitSpaceCanopy').input.disabled && why('cockpitSpaceFamily') === 'Turn on Cockpit space first.' && !f('binauralNearField').input.disabled);
        buttons[3].click(); edit('cockpitSpaceFamily','helicopter');
        check('Strong and a chosen cockpit type are kept in the profile',ui.profile.cockpitSpace === 3 && ui.profile.cockpitSpaceFamily === 'helicopter');
        buttons[1].click(); edit('cockpitSpaceFamily','auto'); }
      check('On, its settings open; the head size has Small, Medium and Large',!f('headCircumferenceCm').input.disabled && !f('binauralMaxObjects').input.disabled && !$('hrtfImport').disabled && $('hrtfRemove').hidden
        && $('headPresets').querySelectorAll('[data-head]').length === 3);
      $('headPresets').querySelector('[data-head="60"]').click();
      check('Large sets the head size to 60 cm',ui.profile.headCircumferenceCm === 60 && f('headCircumferenceCm').input.value === '60' && $('headPresets').querySelector('[data-head="60"]').getAttribute('aria-pressed') === 'true');
      edit('headCircumferenceCm',57);
      check('A typed 57 cm marks Medium',$('headPresets').querySelector('[data-head="57"]').getAttribute('aria-pressed') === 'true' && $('headPresets').querySelector('[data-head="60"]').getAttribute('aria-pressed') === 'false');
      const late = f('binauralLateHeadTracking');
      check('Follow the head is greyed out with a reason when this build has no pupil shift layer, usable when it has',ui.profile.desktop ? late.input.disabled && why('binauralLateHeadTracking').startsWith('In VR only')
        : ui.state.headPoseLayer ? !late.input.disabled : late.input.disabled && why('binauralLateHeadTracking').startsWith('Not available in this version of DCS Control.'));
      if (!wasDesktop) { $('routeMenu').querySelector('[data-route="Desktop"]').click(); await waitIdle(); }
      check('Optimizations only keeps the Audio page (3D audio works on a monitor) and greys Follow the head with its reason',!$('nav-sound').hidden && Boolean(ui.profile.desktop) && late.input.disabled && why('binauralLateHeadTracking').startsWith('In VR only'));
      if (!wasDesktop) { $('routeMenu').querySelector(`[data-route="${route}"]`).click(); await waitIdle(); ui.navigate('audio'); }
      ui.hrtfFixture = window.offlineFixture.sofaPath; await ui.importHrtf(); await waitIdle();
      check('Import SOFA converts the file, selects it and shows the report with the converter\'s warning',ui.profile.binauralHrtf === 'My ears' && ui.state.hrtfSets.some(s => s.name === 'My ears' && s.directions === 145)
        && $('input-binauralHrtf').value === 'My ears' && !$('hrtfReport').hidden && $('hrtfReport').textContent.includes('Imported "My ears"') && $('hrtfReport').textContent.includes('145 measured directions')
        && $('hrtfReport').textContent.includes('Fixture warning') && !$('hrtfRemove').hidden);
      await ui.importHrtf(); await waitIdle();
      check('Importing under a name already taken asks for another one, with a free name proposed',!$('hrtfNameForm').hidden && $('hrtfNameInput').value === 'My ears 2' && $('hrtfNameLabel').textContent.includes('My ears') && ui.profile.binauralHrtf === 'My ears');
      // A name the library refuses asks again with the rule, and keeps the file picked.
      $('hrtfNameInput').value = 'default'; await command(() => $('hrtfNameForm').requestSubmit());
      check('A name that cannot be used asks again with the reason, keeping the file',!$('hrtfNameForm').hidden && $('hrtfNameLabel').textContent.startsWith('Use a name of') && ui.state.hrtfSets.length === 1);
      $('hrtfNameInput').value = 'Second set'; await command(() => $('hrtfNameForm').requestSubmit());
      check('The new name imports it',$('hrtfNameForm').hidden && ui.profile.binauralHrtf === 'Second set' && ui.state.hrtfSets.length === 2);
      ui.hrtfFixture = window.offlineFixture.sofaRejected; await ui.importHrtf(); await waitIdle();
      check('A file the converter refuses is not imported, says why and changes nothing',ui.profile.binauralHrtf === 'Second set' && ui.state.hrtfSets.length === 2 && !$('hrtfReport').hidden
        && $('hrtfReport').textContent.includes('not a SimpleFreeFieldHRIR file') && $('hrtfReport').classList.contains('warn'));
      await ui.removeHrtf(); await waitIdle();
      check('Remove deletes the set and goes back to the generic ears',ui.profile.binauralHrtf === 'default' && ui.state.hrtfSets.length === 1 && $('hrtfRemove').hidden);
      ui.navigate('osd');
      check('Its in-flight key sits with the others, Alt+Shift+F6 by default',f('audioToggleKey').page === 'keys' && f('audioToggleKey').input.textContent.includes('Alt+Shift+F6') && !f('audioToggleKey').input.disabled);
      ui.navigate('guide');
      check('All features lists it with its key',[...$('featureGuide').querySelectorAll('tbody tr')].some(r => r.textContent.includes('3D headphone audio') && r.textContent.includes('Alt+Shift+F6')));
      ui.navigate('audio'); await ui.refreshAudio();
      check('The status card reads the module\'s log (no module in this fixture: not installed)',ui.audioStatus && $('audioStatus').querySelector('.engine-state b').textContent.length > 0 && $('audioToggleNow').disabled);
      check('Checks list no audio problem for the generic ears',!ui.state.issues.some(i => i.code.startsWith('audio-') && i.severity === 'Error')); }
    // The page area never scrolls sideways (the document itself cannot: the area clips it, so it is measured here).
    { const wide = []; for (const id of ['overview','presets','guide','foveation','dlss','framegen','pupil','visual','audio','osd','boost','engine','setup','addons','diagnostics','support','recovery']) { ui.navigate(id); await sleep(40); const area = $('scrollArea'), limit = area.getBoundingClientRect().right;
        if (area.scrollWidth > area.clientWidth) wide.push(id+' +'+(area.scrollWidth - area.clientWidth)+' '+[...area.querySelectorAll('*')].filter(e => e.getBoundingClientRect().right > limit + 1).slice(0,2).map(e => e.tagName+'#'+e.id).join(',')); }
      check('No page scrolls sideways'+(wide.length ? ' ('+wide.join('; ')+')' : ''),!wide.length); }
    // The pictures that follow show what a pilot sees: no message of a test, no developer settings.
    $('toast').hidden = true; delete ui.profile.developerOptions; ui.invalidate();
    ui.navigate('home'); check('No fixture change remains',ui.state.originals.count === 0 && !ui.state.launchReady);
    window.chrome.webview.postMessage({smokeResult:{passed:true,count:checks.length,checks,mode:'Hidden HWND; real WebView2 + real .NET bridge; isolated deployment fixtures; no DCS launch'}});
  } catch(error) { window.chrome.webview.postMessage({smokeResult:{passed:false,count:checks.length,checks,error:error.stack}}); }
};
