'use strict';
/* One settings row: how it is built, read, checked and searched. */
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
  const {group, lead, bug, pictures, where, also} = UI.introduction, dialog = $('compareDialog'); dialog.classList.add('introduction');
  $('compareTitle').textContent = UI.groups[group].name; $('introLead').textContent = lead; $('introBug').textContent = bug ?? ''; $('introWhere').textContent = where;
  const second = also && UI.groups[also.group]; $('introAlso').hidden = !second;
  if (second) { $('introAlsoName').textContent = second.name; $('introAlsoLine').textContent = `${second.line} ${also.where}`; }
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
/** What a choice does with the settings as they are: its line in the catalogue, or the one for Pimax's own Quad Views or
 *  for the faster DLSS 5 model while that runs. */
function choiceLine(f, choice) {
  const own = UI.settings[f.path], key = choice[0];
  return profile && (profile.quadViews === 'PimaxNative' && own?.withPimaxNative?.[key] || own?.withFasterModel && usesFasterModel(profile) && own.withFasterModel[key]) || choice[2];
}
/** What the chosen value does, under the setting: "Fix: Deeper blacks. Recommended." */
function renderMeaning(f) {
  const line = f.type === 'select' && $('mean-'+f.path); if (!line) return;
  const c = f.choices.find(x => String(x[0]) === f.input.value), does = c && choiceLine(f, c), text = c ? [does, c[3] ? c[3]+'.' : ''].filter(Boolean).join(' ') : '';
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
    hotkey: () => `<div class="hotkey-row"><div class="hotkey-line"><data id="${id}" class="hotkey-value" role="group" aria-labelledby="label-${path} ${id}" aria-describedby="${described} keynote-${path}"></data><button type="button" id="combo-${path}" class="button secondary hotkey-combo" aria-label="Bind &amp; Sound: ${title}" title="Assign keys, joystick buttons or both, and a sound">Bind &amp; Sound</button><button type="button" id="default-${path}" class="button quiet hotkey-default" hidden>Default</button></div><span id="keynote-${path}" class="hotkey-note" role="status"></span></div>`
  }[type]();
  element.innerHTML = text + `<div class="setting-control">${control}</div>`;
  $((place.level === 'main' ? 'rows-' : place.level+'-')+place.group).append(element);
  const input = $(id), range = $('range-'+path), error = $('error-'+path);
  const f = {path,prop:map?.prop ?? path,title,description:lead,detail,type,values,choices,condition,unit,element,input,range,error,hide,map,why,whyElement:$('why-'+path),group:place.group,level:place.level,page:tabOf(place.group)}; fields.push(f);
  // The key is only shown here: what would focus it goes to the button that assigns it.
  if (type === 'hotkey') { input.disabled = false; input.focus = options => $('combo-'+path).focus(options); wireDefaultKey(f); }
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
