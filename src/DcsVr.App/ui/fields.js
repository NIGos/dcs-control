'use strict';
/* The catalogue of the settings, with the key recorder, and the Pimax focus, DLSS 5 and engine parts. */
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
/** AltGr is held, held being the e.code of the keys down: Windows sends Right Alt with a Left Ctrl of its own, and the browser
 *  says Ctrl and Alt with a key that types nothing, only AltGraph with one that does. */
const altGrHeld = (e, held) => (e.getModifierState('AltGraph') || (e.ctrlKey && e.altKey && held.has('AltRight'))) && !held.has('ControlRight') && !held.has('AltLeft');
/** The modifiers of a recorded key. AltGr counts as Alt, as for every part that reads the keys (dcsvr_keys.h). */
function heldModifiers(e, held) {
  const graph = e.getModifierState('AltGraph'), ctrl = (e.ctrlKey || graph) && !altGrHeld(e, held);
  return (ctrl ? 1 : 0) | (e.altKey || graph ? 2 : 0) | (e.shiftKey ? 4 : 0);
}
/** AltGr works both keys at once: the same key, one with Alt and one with Ctrl and Alt (NeuralHotkeys.AltGrWorksBoth). */
const altGrWorksBoth = (a, b) => Boolean(a?.[0] && b && a[0] === b[0] && (a[1] ^ b[1]) === 1 && (a[1] & 2));
// </uses-rules>
/** Punctuation as the pilot's keyboard prints it (state.keyNames, NeuralHotkeys.LayoutNames). */
const keyName = vk => state?.keyNames?.[vk] ?? (vk >= 0x70 && vk <= 0x87 ? 'F'+(vk-0x6F) : (vk >= 48 && vk <= 57) || (vk >= 65 && vk <= 90) ? String.fromCharCode(vk) : vk >= 96 && vk <= 105 ? 'Num '+(vk-96) : KEY_NAMES[vk] || 'Key '+vk);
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
  neuralToggleKey:{others:['diagnosticOverlayKey','engineToggleKey','pupilShiftToggleKey','depthBoostToggleKey','farDepthToggleKey','colorModeKey'],used:p => neuralLoads(p),name:'DLSS 5',fallback:'Ctrl+Shift+F12'},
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
/** The recorded key, and a note when DCS binds it by default (it still works; DCS reacts too) or AltGr works another key with it. */
function showHotkey(f, message, kind) {
  if (!f.input.classList.contains('capturing')) f.input.innerHTML = `<kbd>${escape(hotkeyText(f.input.value || null, HOTKEYS[f.path].fallback))}</kbd>`;
  const joy = parseJoy(f.input.value), k = parseKey(f.input.value), note = $('keynote-'+f.path), fallback = parseKey(HOTKEYS[f.path].fallback), reset = $('default-'+f.path);
  // Default shows only while the key differs from its default (an earlier version's spelling of the same key does not).
  if (reset) { reset.hidden = (!k && !joy) || (k && keyCode(k) === keyCode(fallback)) || f.input.classList.contains('capturing'); reset.disabled = f.input.disabled; reset.title = 'Back to '+keyLabel(fallback); }
  if (!message && isDcsDefault(k)) { message = `DCS also uses ${keyLabel(k)} by default.`; kind = 'warn'; }
  const both = !message && HOTKEYS[f.path].others.find(o => HOTKEYS[o].used(profile) && altGrWorksBoth(k, parseKey(profile[o] ?? HOTKEYS[o].fallback)));
  if (both) { message = `${keyLabel([k[0],k[1] & 6]).replace('Alt','AltGr')} works the ${HOTKEYS[both].name} key too.`; kind = 'warn'; }
  // Shift with Ctrl or Alt works whatever window is in front, a simpler key or a joystick button only while DCS is (dcsvr_keys.h).
  if (!message && joy) message = `Device ${hex4(joy[0])}:${hex4(joy[1])}. Works while DCS is in front.`;
  if (!message && k?.[0] && k[1] <= 4) message = 'Works while DCS is in front.';
  note.textContent = message || ''; note.className = 'hotkey-note' + (kind ? ' '+kind : '');
}
/** Click, then press the combination: Esc cancels, Backspace clears (Off). Keys used by Windows, keys without a
 *  modifier (other than F-keys and the like) and the other in-flight key are refused; a DCS default is accepted with a note. */
function captureHotkey(f) {
  const button = f.input, info = HOTKEYS[f.path];
  let joyTimer = null, joyHeld = null;
  const held = new Set(); // the keys down since capture began, by e.code: they tell AltGr from Ctrl+Alt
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
  function onUp(e) { e.preventDefault(); e.stopPropagation(); held.delete(e.code); prompt(heldModifiers(e,held)); }
  function onKey(e) {
    e.preventDefault(); e.stopPropagation();
    held.add(e.code);
    const mods = heldModifiers(e,held), vk = e.keyCode;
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
    // AltGr also works a key saved with Ctrl+Alt, so it cannot be recorded beside one.
    const alike = altGrHeld(e,held) ? [next,[vk,mods | 1]] : [next];
    for (const one of next[0] ? alike : []) {
      const taken = info.others.find(o => HOTKEYS[o].used(profile) && (k => k && keyCode(k) === keyCode(one))(parseKey(profile[o] ?? HOTKEYS[o].fallback)));
      if (taken) { showHotkey(f,`${keyLabel(one)} is already the ${HOTKEYS[taken].name} key.`,'error'); prompt(0); return; }
    }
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
    held.clear(); window.addEventListener('keydown',onKey,true); window.addEventListener('keyup',onUp,true);
    if (info.joystick) { joyHeld = null; pollJoysticks(); }
  });
  button.addEventListener('blur',() => { if (button.classList.contains('capturing')) stop(); });
}
// <uses-rules>
/** quad: the bundled Quad Views (VrProfile.UsesBundledQuadViews); a blank layer folder is no folder. */
/** The DLSS 5 file holds two models: version 310.9 does, 310.8 has one. A file the profile names itself has no version here. */
const savedModels = () => /^310[.,]9[.,]/.test(state?.savedRuntime?.version ?? '');
const neuralModels = p => Boolean(p.neuralRuntimePath) || savedModels();
/** The faster model is known to run: chosen, in a saved file of version 310.9. A file the profile names itself may be 310.8. */
const usesFasterModel = p => !p.neuralRuntimePath && savedModels() && p.neuralModel !== 'Original';
/** DLSS 5 is on, or its file is here and DCS uses DLSS: DCS then starts with it loaded, off, and the key turns it on (NeuralStandby). */
const neuralLoads = p => Boolean(p.neuralRendering || !p.desktop && p.quadViews !== 'PimaxNative' && !(p.foveatedDlss && p.quadViews === 'None') && typeof state === 'object' && (p.neuralRuntimePath || state?.savedRuntime) && dcsRunsDlss());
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
  field('headsetPicture', 'select', null, quad, '', p => p.quadViews !== 'QuadViewsFoveated');
  $('setting-headsetPicture').append($('pictureEstimate'));
  field('headsetPictureScale', 'number', FOCUS_RANGES.picture, quad, '%', p => p.quadViews !== 'QuadViewsFoveated' || p.headsetPicture !== 'Custom', {prop:'headsetPictureScale',get:p => whole(p.headsetPictureScale*100),set:(p,v) => p.headsetPictureScale = v/100});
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
  $('setting-neuralRuntimePath').append($('runtimeSearch'), $('savedRuntime'));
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
  field('frameGenHudFix', 'toggle', null, p => hudFixCan(p));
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
  field('colorGradingOff', 'toggle', null, vrOnly);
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
    setLayerOffForDcs(name, e.target.checked); change();
  });
  // VectorXR (an OpenXR layer of another program) is turned off for DCS; this keeps its head rotation (Pivot) on.
  // Without VectorXR it can only be turned off.
  field('keepVectorXrHeadRotation', 'toggle', null, p => p.keepVectorXrHeadRotation || vectorXrFound(), '', p => p.desktop);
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
  because(at('frameGenHudFix'),p => p.desktop ? NEEDS_VR : fgOff(p) ? on('frameGen') : ['NVIDIA frame generation only.','frameGen']);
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
  because(at('keepVectorXrHeadRotation'),'Install VectorXR first.');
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
/** The picture's size and its video memory, from the app's own estimate (HeadsetPicture.Estimate); shown in Quad Views and
 *  under Frame rate with these settings. */
const pictureSize = e => `${e.width} × ${e.height}`, pictureMemory = e => `About ${e.gigabytes.toFixed(1)} GB of video memory${e.frameGeneration ? ' with frame generation' : ''}`;
function renderPicture() {
  const e = state?.headsetPicture, box = $('pictureEstimate');
  box.hidden = !quad(profile);
  box.innerHTML = e ? `<p class="fine"><b>${pictureSize(e)} per eye.</b> ${pictureMemory(e)}${e.gigabytes === e.gigabytesAt100 ? '' : `, ${e.gigabytesAt100.toFixed(1)} GB at 100%`}. Estimated.</p>`
    : '<p class="fine">Fly once in VR to see the size and the video memory here.</p>';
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
  // No file yet: its name to search for, with what this card needs.
  const search = !s && !own ? state?.gpu?.runtimeSearch : null;
  $('runtimeSearch').hidden = !search; $('runtimeSearchText').textContent = search || '';
  box.hidden = !s && !retained; if (box.hidden) { box.innerHTML = ''; return; }
  const kept = retained ? `<p class="fine">The forgotten copy stays at ${escape(retained)} because the applied profile uses it. It is deleted once that profile is no longer applied.</p>` : '';
  if (!s) { box.innerHTML = kept; return; }
  box.innerHTML = `<div class="saved-runtime-head"><div><b>Saved copy · version ${escape(s.version || 'unknown')} · from ${escape(s.originalPath)}</b><small>Kept at ${escape(s.path)} · ${s.modified ? 'NVIDIA\'s file changed by a compatibility patch, not signed by NVIDIA' : 'NVIDIA signature verified'} · saved ${new Date(s.savedAt).toLocaleString('en-GB')}${s.originalExists ? '' : ' · the original file is gone, the copy is still used'}</small>${s.note ? `<small class="saved-runtime-note">${escape(s.note)}</small>` : ''}</div><div class="saved-runtime-actions"><button type="button" class="button secondary" id="changeRuntime"${busy ? ' disabled' : ''}>Change…</button><button type="button" class="button quiet" id="forgetRuntime"${busy ? ' disabled' : ''}>Forget</button></div></div>`
    + (own ? '<p class="fine">This profile uses the file entered above. Clear the field to use the saved copy.</p>' : '') + kept;
}
document.addEventListener('click', e => {
  if (busy) return;
  if (e.target.closest('#copyRuntimeName')) copyText('nvngx_dlssnr.dll', $('copyRuntimeName')).catch(() => {});
  else if (e.target.closest('#changeRuntime')) $('browse-neuralRuntimePath').click();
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
