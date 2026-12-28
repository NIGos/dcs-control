// Bind & Sound: what each in-flight key is assigned to. A key alone, with or without Ctrl, Alt and Shift, is a value of the
// profile. Anything else, or a sound with it, is a combination of buttons, hat directions and keys (DcsVr.Core.Bindings):
// the profile then holds the function's bridge key (F16 to F24, with the combination's own Ctrl, Alt and Shift), and the
// combination is this PC's, in a file of its own. While DCS runs, a reader recognises it and presses the bridge key. What is
// changed here waits for Launch DCS, as every setting does (state.appliedCombinations: those of the last one).
const BRIDGE_KEYS = {diagnosticOverlayKey:127, frameGenModeKey:128, engineToggleKey:129, colorModeKey:130, neuralToggleKey:131, farDepthToggleKey:132, depthBoostToggleKey:133, pupilShiftToggleKey:134, audioToggleKey:135};
const COMBO_MODIFIERS = {17:'Ctrl', 18:'Alt', 16:'Shift'}, COMBO_MAX = 4;
/** [{key: the setting's path, code: its bridge key, inputs}] as saved on this PC. */
let combinations = [];
/** What a combination can sound like: the tones that come with the app, this PC's own WAV files, and the moments of each key.
 *  kept: the sounds of the keys without a combination now, for their next one. */
let comboSounds = {tones:[], files:[], slots:{}, kept:{}};
const isBridge = value => { const k = parseKey(value); return Boolean(k && k[0] >= 127 && k[0] <= 135); };
/** The combination a key value stands for, or null: an ordinary key, or none is set on this PC. */
const combinationFor = (value, list = combinations) => isBridge(value) ? list.find(c => sameKey(c.code, value)) ?? null : null;
const sameCombination = (a, b) => JSON.stringify(canonical([a?.inputs, a?.sounds ?? {}])) === JSON.stringify(canonical([b?.inputs, b?.sounds ?? {}]));
/** The keys whose combination is not the same in both lists. */
const changedCombinations = (a, b) => a && b ? Object.keys(BRIDGE_KEYS).filter(p => { const x = a.find(c => c.key === p), y = b.find(c => c.key === p); return (x || y) && !sameCombination(x, y); }) : [];
/** The keys in use whose combination is not yet the one DCS is launched with. */
const pendingCombinations = () => !profile || !state?.appliedDraft || !state.appliedCombinations ? []
  : changedCombinations(state.appliedCombinations, combinations).filter(p => combinationFor(profile[p])?.key === p);
/** The combinations with those of `keys` (all of them without it) as at the last launch. */
function appliedCombinations(keys = null) {
  const applied = state?.appliedCombinations; if (!applied) return clone(combinations);
  const back = c => (!keys || keys.includes(c.key)) && applied.some(a => a.key === c.key);
  return clone([...combinations.filter(c => !back(c)), ...applied.filter(c => !keys || keys.includes(c.key))]);
}
/** What a key was assigned to at the last launch. */
const appliedKeyText = (base, path) => hotkeyText(base[path], HOTKEYS[path].fallback, state?.appliedCombinations ?? combinations);
const inputControl = i => i.button != null ? 'Button '+(i.button+1) : `Hat ${i.hat+1} ${String(i.direction).toLowerCase()}`;
const inputName = i => i.joy ? 'Joystick button '+parseJoy(i.joy)[2] : i.key != null ? COMBO_MODIFIERS[i.key] ?? keyName(i.key) : `${i.deviceName}: ${inputControl(i).toLowerCase()}`;
/** "Button 37 + 31 + 96": the word is said once for a row of buttons of one device. */
function shortCombination(inputs) {
  return inputs.map((i, n) => { const last = inputs[n-1];
    return i.key != null ? inputName(i) : i.button != null && last?.button != null && last.deviceGuid === i.deviceGuid ? String(i.button+1) : inputControl(i); }).join(' + ');
}
function combinationText(value, list) { const c = combinationFor(value, list); return c ? shortCombination(c.inputs) : ''; }
/** The devices of a combination under its field; for a bridge key alone, that nothing here presses it. */
function combinationNote(path, value) {
  const c = combinationFor(value);
  if (c) return [...new Set(c.inputs.map(i => i.deviceName).filter(Boolean))].join(', ');
  return parseKey(value)?.[0] === BRIDGE_KEYS[path] ? 'No combination on this PC for this key.' : '';
}
function takeCombinations(reply) {
  combinations = reply.bindings; comboSounds = {tones:reply.tones ?? [], files:reply.soundFiles ?? [], slots:reply.slots ?? {}, kept:reply.keptSounds ?? {}};
  fields.filter(f => f.type === 'hotkey').forEach(f => showHotkey(f));
}
/** Undo, Put back: these are the combinations again, here at once and then in their file. */
function setCombinations(list) {
  if (!changedCombinations(combinations, list).length) return;
  combinations = clone(list);
  request('bindings',{step:'replace', bindings:list.map(({key, inputs, sounds}) => ({key, inputs, sounds}))}).then(reply => { comboSounds.kept = reply.keptSounds ?? {}; }).catch(e => { showError(e); loadCombinations(); });
}
async function loadCombinations() { try { takeCombinations(await request('bindings',{step:'list'})); if (shownProfile) shownProfile.combinations = clone(combinations); if (profile) updateControls(); } catch(e) { showError(e); } }

(function() {
  const el = id => document.getElementById(id), dialog = el('comboDialog');
  // mode: null, 'record' (all held together), 'last' (what goes down last) or 'show' (nothing is taken). session: a reply for a dialog closed since is dropped.
  let shown = null, sounds = {}, field = null, inputs = [], devices = [], mode = null, session = 0, timer = null, saving = false, recalled = false;
  const recording = () => mode === 'record' || mode === 'last';
  const same = (a, b) => a.joy || b.joy ? a.joy === b.joy : a.key != null || b.key != null ? a.key === b.key : a.deviceGuid === b.deviceGuid && a.button === b.button && a.hat === b.hat && a.direction === b.direction;
  const status = (text, kind = '') => { el('comboStatus').textContent = text; el('comboStatus').className = 'combo-status '+kind; };
  const KEYS = [17,18,16, ...Array.from({length:26},(_,i) => 65+i), ...Array.from({length:10},(_,i) => 48+i), ...Array.from({length:15},(_,i) => 112+i), ...Array.from({length:10},(_,i) => 96+i),
    ...[106,107,109,110,111, 32,13,9,8,27,45,46,36,35,33,34,37,38,39,40,19,145,186,187,188,189,190,191,192,219,220,221,222,226]];

  const OWN_BEEP = {engineToggleKey:'Key beeps under Engine Optimizations sound as well.', colorModeKey:'Key beeps under Engine Optimizations sound as well.',
    farDepthToggleKey:'Far depth\'s own beep sounds as well.', depthBoostToggleKey:'Depth boost\'s own beep sounds as well.', pupilShiftToggleKey:'Pupil shift\'s own beep sounds as well.'};
  /** One line for each moment of the key: its sound, the pilot's own file, and Test. */
  function renderSounds() {
    const slots = comboSounds.slots[field.path] ?? []; el('comboSoundPart').hidden = !slots.length;
    const own = [...new Set([...comboSounds.files.map(f => 'file:'+f), ...Object.values(sounds).filter(s => s.startsWith('file:'))])];
    const option = (value, text, chosen) => `<option value="${escape(value)}"${value === chosen ? ' selected' : ''}>${escape(text)}</option>`;
    el('comboSounds').innerHTML = slots.map(s => { const chosen = sounds[s.id] ?? '';
      return `<div class="combo-sound"><span>${escape(s.name)}</span><select data-sound="${s.id}" aria-label="Sound: ${escape(s.name)}">${option('','No sound',chosen)}${comboSounds.tones.map(t => option(t.id,t.name,chosen)).join('')}${own.length ? `<optgroup label="Your sounds">${own.map(f => option(f,f.slice(5).replace(/\.wav$/i,''),chosen)).join('')}</optgroup>` : ''}</select><button type="button" class="button secondary" data-sound-browse="${s.id}">Browse</button><button type="button" class="button quiet" data-sound-test="${s.id}"${chosen ? '' : ' disabled'}>Test</button></div>`; }).join('');
    el('comboSoundNote').textContent = ['Sounds only when DCS confirms the change, so it always tells the real state.', OWN_BEEP[field.path]].filter(Boolean).join(' ');
  }
  async function browseSound(slot) {
    const mine = session;
    try {
      const r = await request('bindings',{step:'importSound', ...(window.soundFixture ? {fixture:window.soundFixture} : {})}); if (r.cancelled || mine !== session) return;
      comboSounds.files = r.files; sounds[slot] = r.sound; status('Sound added.'); renderSounds(); testSound(slot);
    } catch(e) { if (mine === session) status(e.message,'error'); }
  }
  async function testSound(slot) { if (!sounds[slot]) return; try { await request('bindings',{step:'playSound', sound:sounds[slot]}); } catch(e) { status(e.message,'error'); } }
  function render() {
    const connected = i => i.joy || i.key != null || devices.some(d => d.guid === i.deviceGuid || d.name === i.deviceName);
    el('comboInputs').innerHTML = inputs.length ? inputs.map((i,n) => `<li><span>${escape(inputName(i))}${connected(i) ? '' : ' <small>(not connected)</small>'}</span><button type="button" class="icon-button" data-combo-remove="${n}" aria-label="Remove ${escape(inputName(i))}">×</button></li>`).join('')
      : '<li class="empty">Nothing yet</li>';
    const full = inputs.length >= COMBO_MAX;
    const on = el('comboOn').checked;
    el('comboOnText').textContent = on ? 'On' : 'Off'; el('comboOn').disabled = saving || recording(); el('comboBody').inert = !on;
    el('comboLead').textContent = on ? 'Up to four buttons, hat directions or keys held together, from any device. It works when the last one goes down, in any order.' : 'Not assigned: no key or button switches it in flight. What is set below is kept for when you turn it on.';
    el('comboRecord').textContent = mode === 'record' ? 'Stop' : 'Record all together'; el('comboLast').textContent = mode === 'last' ? 'Stop' : 'Record last only'; el('comboShow').textContent = mode === 'show' ? 'Stop' : 'Show what I press';
    el('comboRecord').disabled = saving || mode === 'last'; el('comboLast').disabled = saving || mode === 'record'; el('comboShow').disabled = saving || recording();
    el('comboClear').disabled = saving || recording() || !inputs.length; el('comboAddListed').disabled = saving || recording() || full || !el('comboInput').value;
    el('comboSave').disabled = saving || recording() || on && !inputs.length;
    el('comboRemove').hidden = !on || !combinationFor(field?.input.value); el('comboRemove').disabled = saving || recording();
    el('comboShown').textContent = mode !== 'show' ? 'Nothing is added: the lists above follow what you press.' : shown?.length ? shown.map(inputName).join(' + ') : 'Press any button, hat or key. Esc ends it.'; el('comboShown').classList.toggle('active',mode === 'show');
  }
  function renderDevices() {
    const chosen = el('comboDevice').value;
    el('comboDevice').innerHTML = '<option value="keyboard">Keyboard</option>'+devices.map(d => `<option value="${escape(d.guid)}">${escape(d.name)}</option>`).join('');
    if (devices.some(d => d.guid === chosen) || chosen === 'keyboard') el('comboDevice').value = chosen; else if (devices.length) el('comboDevice').value = devices[0].guid;
    renderInputs();
  }
  /** The buttons of the chosen device, then the four directions of each hat; or the keys. */
  function renderInputs() {
    const device = devices.find(d => d.guid === el('comboDevice').value), chosen = el('comboInput').value;
    const options = !device ? KEYS.map(k => ['k'+k, inputName({key:k})])
      : [...Array.from({length:device.buttons},(_,b) => ['b'+b,'Button '+(b+1)]), ...Array.from({length:device.hats},(_,h) => ['Up','Right','Down','Left'].map(d => [`h${h}:${d}`,`Hat ${h+1} ${d.toLowerCase()}`])).flat()];
    el('comboInput').innerHTML = options.length ? options.map(([v,t]) => `<option value="${v}">${escape(t)}</option>`).join('') : '<option value="">No buttons</option>';
    if (options.some(([v]) => v === chosen)) el('comboInput').value = chosen;
  }
  function listedInput() {
    const value = el('comboInput').value, device = devices.find(d => d.guid === el('comboDevice').value); if (!value) return null;
    if (value[0] === 'k') return {key:Number(value.slice(1))};
    const base = {deviceGuid:device.guid, deviceName:device.name};
    if (value[0] === 'b') return {...base, button:Number(value.slice(1))};
    const [hat,direction] = value.slice(1).split(':'); return {...base, hat:Number(hat), direction};
  }
  /** What was pressed is shown in the lists too, so that the next button of that device is one choice away. */
  function choose(i) {
    if (i.key == null && !devices.some(d => d.guid === i.deviceGuid)) return;
    el('comboDevice').value = i.key != null ? 'keyboard' : i.deviceGuid; renderInputs();
    const value = i.key != null ? 'k'+i.key : i.button != null ? 'b'+i.button : `h${i.hat}:${i.direction}`;
    if ([...el('comboInput').options].some(o => o.value === value)) el('comboInput').value = value;
  }
  function add(i) {
    if (inputs.some(x => same(x, i))) { status(inputName(i)+' is already in the combination.','error'); return; }
    if (inputs.some(x => x.joy)) { status('Take the joystick button out first, and press it again here.','error'); return; }
    if (inputs.length >= COMBO_MAX) { status('A combination has at most four.','error'); return; }
    inputs.push(i); done('Added '+inputName(i)+'.');
  }
  function take(view) {
    if (JSON.stringify(view.devices) !== JSON.stringify(devices)) { devices = view.devices; renderDevices(); if (devices.length && el('comboStatus').textContent === 'No joystick found.') status(''); render(); }
    if (view.problem && !mode) status('The joysticks cannot be read: '+view.problem,'error');
    if (!mode) return;
    if (view.state === 'recording') { if (view.inputs.length) status(view.inputs.map(inputName).join(' + ')+' …','active'); return; }
    if (view.state === 'showing') {
      if (JSON.stringify(view.inputs) === JSON.stringify(shown)) return;
      shown = view.inputs; if (shown.length) choose(shown.at(-1)); render(); return;
    }
    const was = mode; mode = null;
    if (view.state === 'done') { inputs = view.inputs; choose(inputs.at(-1)); done('Recorded.'); }
    else if (was === 'show') status(''); else status(view.state === 'cancelled' ? 'Cancelled.' : 'Nothing was pressed.');
    render();
  }
  async function ask(step, more = {}) {
    const mine = session; const view = await request('bindings',{step, ...more});
    if (mine === session && dialog.open) take(view);
  }
  function poll() {
    clearTimeout(timer); if (!dialog.open) return; const mine = session;
    timer = setTimeout(async () => { try { await ask('poll'); } catch { } if (mine === session) poll(); }, mode ? 60 : 1000);
  }
  async function start(next) {
    if (mode === next) { mode = null; status(''); render(); try { await ask('stop'); } catch(e) { status(e.message,'error'); } return; }
    try {
      mode = null; await ask(next); if (!dialog.open) return; mode = next; shown = null;
      status(next === 'record' ? 'Hold everything together, then let go. Esc cancels.' : next === 'last' ? 'Hold the modifier, press the button, then let go. Only the last one is kept. Esc cancels.' : '',next === 'show' ? '' : 'active');
    } catch(e) { status(e.message,'error'); }
    render(); poll();
  }
  /** The sounds belong to the function, not to its buttons: another combination, or a while without one, keeps them. */
  const savedSounds = () => combinations.find(c => c.key === field.path)?.sounds ?? comboSounds.kept[field.path] ?? {};
  /** A key alone has no sound, and none is shown for it. Once something else is chosen in its place, the earlier ones are back. */
  function recall() { if (recalled) return; recalled = true; if (!Object.keys(sounds).length) { sounds = {...savedSounds()}; renderSounds(); } }
  async function open(f) {
    session++; field = f; mode = null; shown = null; saving = false; devices = [];
    // Off keeps what was set in the file of the combinations, a key alone too; without any, the key it has out of the box.
    const value = f.input.value || HOTKEYS[f.path].fallback, on = keyBound(value), kept = combinationFor(value) ?? (on ? null : combinations.find(c => c.key === f.path));
    inputs = kept ? clone(kept.inputs) : keyInputs(on ? value : HOTKEYS[f.path].fallback); sounds = {...(kept?.sounds ?? {})}; recalled = Boolean(kept); renderSounds();
    // Nothing yet: opened to be assigned.
    el('comboOn').checked = on || !inputs.length;
    el('comboTitle').textContent = f.title; status('Looking for joysticks…'); renderDevices(); render(); dialog.showModal(); el('comboRecord').focus();
    try { await ask('open'); if (dialog.open && el('comboStatus').textContent.startsWith('Looking')) status(devices.length ? '' : 'No joystick found.'); }
    catch(e) { status(e.message,'error'); }
    poll();
  }
  function close() { dialog.close(); }
  dialog.addEventListener('close',() => { session++; clearTimeout(timer); mode = null; request('bindings',{step:'close'}).catch(() => {}); });
  /** The profile's key, as if it had been recorded in its field. */
  function setKey(value) { if (sameKey(field.input.value, value) || field.input.value === value) { showHotkey(field); updateControls(); return; } field.input.value = value; field.input.dispatchEvent(new Event('change',{bubbles:true})); showHotkey(field); }
  async function send(next, value, keep = false) {
    saving = true; render();
    try {
      if (next !== undefined) takeCombinations(await request('bindings',{step:'save', key:field.path, inputs:next, sounds:keep ? null : sounds}));
      setKey(value ?? combinations.find(c => c.key === field.path).code); close();
      rememberEdit(); updateControls(); say(matchesApplied() ? 'Saved.' : 'Saved. Launch DCS applies the changes.');
    }
    catch(e) { status(e.message,'error'); } finally { saving = false; if (dialog.open) render(); }
  }
  /** [key, modifiers] of a key alone, else null: the parts in DCS read it themselves. */
  function plainKey() {
    const keys = inputs.filter(i => i.key != null && !COMBO_MODIFIERS[i.key]); if (keys.length !== 1 || inputs.some(i => i.key == null)) return null;
    return [keys[0].key, [[17,1],[18,2],[16,4]].filter(([key]) => inputs.some(i => i.key === key)).reduce((sum, [,bit]) => sum+bit, 0)];
  }
  /** A value of the profile as what is held for it. */
  function keyInputs(value) {
    if (parseJoy(value)) return [{joy:value}];
    const k = parseKey(value); return !k?.[0] ? [] : [...[[1,17],[2,18],[4,16]].filter(([bit]) => k[1] & bit).map(([,key]) => ({key})), {key:k[0]}];
  }
  /** Which other in-flight key has the keys chosen, as a sentence, or null. */
  function taken() {
    const joy = inputs.find(i => i.joy), plain = plainKey(), value = joy ? joy.joy : plain ? keyCode(plain) : null;
    // Only the keys in use count: a preset may leave a combination of this PC aside.
    const by = value && keyTaken(field.path, value) || Object.keys(BRIDGE_KEYS).find(p => p !== field.path && HOTKEYS[p].used(profile) && (c => c && c.inputs.length === inputs.length && c.inputs.every(i => inputs.some(x => same(x, i))))(combinationFor(profile[p])));
    return by ? takenText(joy ? inputName(joy) : plain ? keyLabel(plain) : shortCombination(inputs), by) : null;
  }
  /** Said at once, not only at Save. */
  const done = text => { recall(); const by = taken(); status(by ?? text, by ? 'error' : ''); };
  /** Why the keys chosen cannot be assigned, or null. */
  function problem() {
    const plain = plainKey(), joy = inputs.find(i => i.joy);
    if (joy && (inputs.length > 1 || Object.keys(sounds).length)) return 'Take the joystick button out and press it again here, to use it with a sound.';
    if (plain) {
      const wrong = keyProblem(plain); if (wrong) return wrong;
      if (engineReserved(plain)) return `${keyLabel(plain)} is reserved by Engine Optimizations.`;
      if (combinationFor(keyCode(plain))) return `${keyLabel(plain)} is what a combination of this PC presses. Choose another key.`;
    }
    return taken();
  }
  el('comboSave').addEventListener('click',() => {
    const joy = inputs.find(i => i.joy), plain = plainKey();
    if (!el('comboOn').checked) { send(inputs.length && !joy && !problem() ? inputs : undefined, 'Off'); return; }
    const wrong = problem(); if (wrong) { status(wrong,'error'); return; }
    const silent = !Object.keys(sounds).length;
    // The earlier sounds were taken out here: they do not come back.
    const forget = recalled && silent && Object.keys(savedSounds()).length ? combinations.find(c => c.key === field.path)?.inputs ?? null : undefined;
    if (joy) send(forget, joy.joy); else if (plain && silent) send(forget, keyCode(plain)); else send(inputs);
  });
  el('comboOn').addEventListener('change',() => { if (mode) start(mode); status(''); render(); });
  el('comboRemove').addEventListener('click',() => send(null, HOTKEYS[field.path].fallback, true));
  el('comboCancel').addEventListener('click',close);
  el('comboRecord').addEventListener('click',() => start('record')); el('comboLast').addEventListener('click',() => start('last')); el('comboShow').addEventListener('click',() => start('show'));
  el('comboSounds').addEventListener('change',e => { const slot = e.target.dataset.sound; if (!slot) return; if (e.target.value) sounds[slot] = e.target.value; else delete sounds[slot]; renderSounds(); el('comboSounds').querySelector(`[data-sound="${slot}"]`).focus(); });
  el('comboSounds').addEventListener('click',e => { const b = e.target.closest('button'); if (!b || recording() || saving) return; if (b.dataset.soundBrowse) browseSound(b.dataset.soundBrowse); else if (b.dataset.soundTest) testSound(b.dataset.soundTest); });
  el('comboClear').addEventListener('click',() => { inputs = []; status(''); render(); });
  el('comboDevice').addEventListener('change',() => { renderInputs(); render(); });
  el('comboAddListed').addEventListener('click',() => { const i = listedInput(); if (i) add(i); render(); });
  el('comboInputs').addEventListener('click',e => { const b = e.target.closest('[data-combo-remove]'); if (!b || recording() || saving) return; inputs.splice(Number(b.dataset.comboRemove),1); status(''); render(); });
  // While recording, the keys belong to the combination: none presses a button of the dialog, and Esc only cancels the
  // recording (the reader sees it by itself).
  for (const type of ['keydown','keyup','keypress']) window.addEventListener(type,e => { if (mode) { e.preventDefault(); e.stopImmediatePropagation(); } },true);
  dialog.addEventListener('cancel',e => { if (mode || saving) e.preventDefault(); });
  document.addEventListener('click',e => { const b = e.target.closest('.hotkey-combo'); if (!b || b.disabled || busy) return; const f = fields.find(x => 'combo-'+x.path === b.id); if (f) open(f); });
  window.comboEditor = {open, get mode() { return mode; }, get inputs() { return inputs; }, get sounds() { return sounds; }, browseSound, get devices() { return devices; }};
})();

/** The keys of the page light up while they are held (or for a moment after a tap), so that a combination can be checked
 *  without DCS. The app reads the devices only while this runs: with the page on show, and once DCS runs only while this
 *  window is in front. A key whose feature is off stays dark: it does nothing in flight either. */
(function() {
  const SHOWN = 300, lit = new Map();
  let timer = null, sent = null, reading = false;
  const box = () => document.getElementById('input-engineToggleKey');
  const watching = () => Boolean(profile && box()?.offsetParent && !document.hidden && (document.hasFocus() || !state?.dcsRunning)
    && !document.getElementById('comboDialog').open);
  const usable = () => fields.filter(f => f.type === 'hotkey' && !f.input.disabled);
  function watched() {
    return usable().map(f => {
      const combination = combinationFor(f.input.value); if (combination) return {key:f.path, combination:true, inputs:combination.inputs};
      const k = parseKey(f.input.value); if (!k || !k[0]) return null;
      return {key:f.path, combination:false, inputs:[[1,17],[2,18],[4,16]].filter(([bit]) => k[1] & bit).map(([,key]) => ({key})).concat({key:k[0]})};
    }).filter(Boolean);
  }
  /** The keys set to a single joystick button in their own field, which the modules read by vendor and product. */
  async function joysticks() {
    const list = usable().map(f => [f.path, parseJoy(f.input.value)]).filter(([,j]) => j); if (!list.length) return [];
    const devices = await request('joystickButtons') || [];
    return list.filter(([,[vendor,product,button]]) => devices.some(d => d.vendor === vendor && d.product === product && (d.buttons >>> (button-1)) & 1)).map(([path]) => path);
  }
  function show(pressed) {
    const now = Date.now(); pressed.forEach(p => lit.set(p, now));
    fields.filter(f => f.type === 'hotkey').forEach(f => { const on = now - (lit.get(f.path) ?? 0) < SHOWN; if (f.input.classList.contains('pressed') !== on) f.input.classList.toggle('pressed',on); });
  }
  function stop() { lit.clear(); show([]); sent = null; if (reading) { reading = false; if (!document.getElementById('comboDialog').open) request('bindings',{step:'close'}).catch(() => {}); } }
  async function look() {
    if (!watching()) { stop(); return false; }
    const keys = watched(), text = JSON.stringify(keys); reading = true;
    const [reply, buttons] = await Promise.all([request('bindings', text === sent ? {step:'pressed'} : {step:'watch', keys}), joysticks()]);
    sent = text; if (watching()) show([...reply.pressed, ...buttons]);
    return true;
  }
  function next(wait) { clearTimeout(timer); timer = setTimeout(async () => { let on = false; try { on = await look(); } catch { sent = null; lit.clear(); show([]); } next(on ? 70 : 500); }, wait); }
  next(500);
  window.keyLights = {look, watching};
})();
