'use strict';
/* The frame around the settings: sections and tabs, menus, Home, In flight, Last flight, the list of changes with Undo,
 * the preset comparison and the search. What is shown and how it is called comes from catalog.js; the settings' rows,
 * the profile and the commands are in the scripts after it; app.js calls initializeLayout(). */
const ICONS = {
  home:'M3.5 16.5a8.5 8.5 0 1 1 17 0 M12 16.5l4.2-5.8 M6.3 11.4l1.1.7 M12 8.2v1.3 M17.7 11.4l-1.1.7 M13.3 16.5a1.3 1.3 0 1 1-2.6 0 1.3 1.3 0 0 1 2.6 0Z M5 20h14',
  performance:'M12 8.8a3.2 3.2 0 1 0 0 6.4 3.2 3.2 0 0 0 0-6.4Z M12 3v2.6 M12 18.4V21 M3 12h2.6 M18.4 12H21 M5.6 5.6l1.9 1.9 M16.5 16.5l1.9 1.9 M5.6 18.4l1.9-1.9 M16.5 7.5l1.9-1.9',
  boost:'M6 6h12v12H6Z M9 3v3M15 3v3M9 18v3M15 18v3M3 9h3M3 15h3M18 9h3M18 15h3 M12.8 8.5 10.2 12.3h3.6l-2.6 3.7',
  picture:'M3 8V5a2 2 0 0 1 2-2h3 M16 3h3a2 2 0 0 1 2 2v3 M21 16v3a2 2 0 0 1-2 2h-3 M8 21H5a2 2 0 0 1-2-2v-3 M6 12c1.6-2.7 3.6-4 6-4s4.4 1.3 6 4c-1.6 2.7-3.6 4-6 4s-4.4-1.3-6-4Z M14 12a2 2 0 1 1-4 0 2 2 0 0 1 4 0Z',
  dlss:'M10 3c.6 3.8 2.2 5.4 6 6-3.8.6-5.4 2.2-6 6-.6-3.8-2.2-5.4-6-6 3.8-.6 5.4-2.2 6-6Z M18 14c.3 1.8 1.1 2.6 3 3-1.9.4-2.7 1.2-3 3-.3-1.8-1.1-2.6-3-3 1.9-.4 2.7-1.2 3-3Z',
  framegen:'M3 10h11v10H3Z M6.5 10V6.5h11v10H14 M10 6.5V3h11v10h-3.5',
  vision:'M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18Z M12 3v18 M12 7h5 M12 11h7 M12 15h6',
  depth:'M2.5 12c2.2-3.7 5.4-5.5 9.5-5.5s7.3 1.8 9.5 5.5c-2.2 3.7-5.4 5.5-9.5 5.5S4.7 15.7 2.5 12Z M14.5 12a2.5 2.5 0 1 1-5 0 2.5 2.5 0 0 1 5 0Z M17 3.5l2.5 2.5L17 8.5 M19.5 6h-5',
  sound:'M4.5 14.5v-2a7.5 7.5 0 0 1 15 0v2 M4.5 14h3v6h-3Z M16.5 14h3v6h-3Z',
  controls:'M3 5h18v11H3Z M8 20h8 M12 16v4 M6 8.5h6 M6 11.5h9',
  live:'M21 12c0-.8-1-1.5-2.2-1.5H14L9.5 3.5h-2l2 7H5.2L3.5 8.3H2L3.2 12 2 15.7h1.5l1.7-2.2h4.3l-2 7h2L14 13.5h4.8C20 13.5 21 12.8 21 12Z',
  flight:'M4 19.5h16 M6 16V9.5 M11 16V5 M16 16v-4',
  presets:'M6 3.5h12a1 1 0 0 1 1 1V21l-7-4.2L5 21V4.5a1 1 0 0 1 1-1Z',
  programs:'M9 3.5h6v4h4.5v5.5h-3a2 2 0 1 0 0 4h3V20H5v-13h4Z',
  setup:'M3 9a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2v6a2 2 0 0 1-2 2h-4.2l-1.8-2.4h-2L9.2 17H5a2 2 0 0 1-2-2Z M9.5 12a1.5 1.5 0 1 1-3 0 1.5 1.5 0 0 1 3 0Z M17.5 12a1.5 1.5 0 1 1-3 0 1.5 1.5 0 0 1 3 0Z',
  help:'M12 3.5a8.5 8.5 0 1 0 0 17 8.5 8.5 0 0 0 0-17Z M9.6 9.4a2.5 2.5 0 1 1 3.4 2.3c-.6.3-1 .8-1 1.5v.6 M12 16.4v.2',
  warn:'M12 4 2.8 19.5h18.4Z M12 10v4.5 M12 17v.3', check:'M5 12.5l4.5 4.5L19 7.5', down:'M5 9l7 7 7-7'
};
const GROUP_ICONS = {engine:'performance', boost:'boost', quad:'picture', stability:'picture', framegen:'framegen', edges:'picture', rotation:'programs', dlss:'dlss', dlss5:'dlss', color:'vision', far:'depth', depthboost:'depth', audio:'sound'};
const icon = (id, extra = '') => `<svg class="ic${extra}" viewBox="0 0 24 24" aria-hidden="true"><path d="${ICONS[id]}"/></svg>`;

// ---- Sections and tabs ---------------------------------------------------------------------------------------------
/** The tab last open in each section, so coming back opens it again. */
const lastTab = {};
const sectionOf = id => UI.sections.find(s => s.id === id || s.tabs.includes(id)) ?? null;
/** The names earlier versions gave their pages, with the block they are now. */
const PLACES = {overview:['home'], foveation:['quad'], visual:['color'], osd:['keys'], perception:['far'], diagnostics:['help','checksBlock'], checks:['help','checksBlock'], support:['help','packageCard'],
  recovery:['help','stockBlock'], stock:['help','stockBlock'], guide:['help','guideBlock'], updates:['help','updatesCard']};
const groupHidden = (id, p) => Boolean(p?.desktop && UI.groups[id].vr);
const tabHidden = (tab, p) => UI.tabGroups(tab).every(g => groupHidden(g, p));
const sectionHidden = (s, p) => s.tabs.length > 0 && s.tabs.every(t => tabHidden(t, p));
/** A feature's switch is on: its setting is neither off nor empty. */
function groupOn(id, p) {
  if (!p || groupHidden(id, p)) return false;
  if (id === 'night') return p.colorMode === 'Enhanced' && Boolean(p.nightVision || p.glare);
  const path = UI.groups[id].feature; if (!path) return false;
  if (path === 'foveatedDlss') return foveatedSr(p);
  if (id === 'lights') return usesEvenLights(p);
  const v = p[path]; return Boolean(v) && v !== 'Off' && v !== 'None';
}
function navigate(place, block) {
  if (PLACES[place]) [place, block] = [PLACES[place][0], block ?? PLACES[place][1]];
  const section = sectionOf(place); if (!section) return;
  if (sectionHidden(section, profile) || (section.tabs.includes(place) && tabHidden(place, profile))) { if (page !== 'home') navigate('home'); return; }
  const open = section.tabs.filter(t => !tabHidden(t, profile));
  const tab = !section.tabs.length ? null : section.tabs.includes(place) ? place : open.includes(lastTab[section.id]) ? lastTab[section.id] : open[0];
  const before = page; page = tab ?? section.id; if (tab) lastTab[section.id] = tab;
  if (before === 'live' && page !== 'live') returnRows();
  UI.sections.forEach(s => { const on = s === section, b = $('nav-'+s.id); $('page-'+s.id).hidden = !on; b.classList.toggle('selected',on); if (on) b.setAttribute('aria-current','page'); else b.removeAttribute('aria-current'); });
  section.tabs.forEach(t => { const on = t === tab, b = $('tab-'+t); $('panel-'+t).hidden = !on; if (b) { b.setAttribute('aria-selected',String(on)); b.tabIndex = on ? 0 : -1; } });
  $('pageTitle').textContent = section.name;
  $('pages').dataset.page = page;
  // The status of Pupil shift and Depth boost is one block on both tabs, as the plan of CPU Boost and the flight helpers.
  if (['far','depthboost','pupil'].includes(tab)) $('panel-'+tab).querySelector('.tab-body').append($('pupilBlock'));
  if (['boost','helpers'].includes(tab)) $('panel-'+tab).querySelector('.tab-body').append($('boostBlock'));
  if (page !== before) $('scrollArea').scrollTop = 0;
  if (profile) {
    if (tab === 'quad') rereadPimax(false);
    if (['boost','helpers'].includes(tab)) refreshBoostPlan(0);
    if (tab === 'engine') refreshEngine();
    if (PUPIL_TABS.includes(tab)) refreshPupil();
    if (tab === 'audio') refreshAudio();
    if (tab === 'dlss5') refreshDlssFocus();
    if (page === 'home' || page === 'flight') loadFlight();
    if (page === 'flight') refreshRan();
    if (page === 'presets') loadPresetContents();
    updateControls();
  }
  renderPage();
  if (block) showBlock(block);
}
const PUPIL_TABS = ['depthboost','pupil'];
function showBlock(id) {
  const target = $(id); if (!target) return;
  for (let box = target.closest('details'); box; box = box.parentElement.closest('details')) box.open = true;
  target.scrollIntoView({block:'start'});
}
function buildNavigation() {
  UI.sections.forEach((s, i) => {
    if (s.apart) $('navigation').append(document.createElement('hr'));
    const b = document.createElement('button'); b.type = 'button'; b.id = 'nav-'+s.id; b.className = 'nav'; const key = i < 9 ? i + 1 : i === 9 ? 0 : null;
    b.innerHTML = `${icon(s.id)}<span>${s.name}</span><span class="n" id="navState-${s.id}" hidden></span>`;
    b.title = key === null ? s.name : `${s.name} (Ctrl ${key})`; if (key !== null) b.setAttribute('aria-keyshortcuts','Control+'+key);
    b.addEventListener('click',() => { if (page === 'live' && s.id === 'live') return; navigate(s.id); }); $('navigation').append(b);
  });
  document.querySelectorAll('.tabs[role=tablist]').forEach(list => {
    list.addEventListener('click',e => { const b = e.target.closest('[role=tab]'); if (b?.dataset.tab) navigate(b.dataset.tab); });
    list.addEventListener('keydown',e => {
      const tabs = [...list.querySelectorAll('[role=tab]')].filter(b => !b.hidden), at = tabs.indexOf(e.target.closest('[role=tab]')); if (at < 0) return;
      const next = {ArrowLeft:at-1,ArrowRight:at+1,Home:0,End:tabs.length-1}[e.key]; if (next === undefined) return;
      e.preventDefault(); const b = tabs[(next+tabs.length)%tabs.length]; b.click(); b.focus();
    });
  });
}
/** How many features each section has on, what needs a look, and the tabs that exist on this headset. */
function renderNavigation() {
  UI.sections.forEach(s => {
    const b = $('nav-'+s.id), tag = $('navState-'+s.id); b.hidden = sectionHidden(s, profile);
    const on = s.tabs.flatMap(UI.tabGroups).filter(g => groupOn(g, profile)).length; let text = on ? on+' on' : '', label = s.name + (on ? `, ${on} on` : ''), kind = '';
    if (s.id === 'flight' && flightTrouble().length) { kind = 'warn'; label = 'Last flight, something turned off'; }
    if (s.id === 'live' && state?.dcsRunning) { kind = 'fly'; label = 'In flight, DCS is running'; }
    if (s.id === 'help') { const fix = checkItems().filter(c => c.group === 'fix').length; if (fix) { text = fix+' to fix'; kind = 'fix'; label = `Help, ${text}`; } }
    if (s.id === 'programs' && (state?.addOns ?? []).some(a => a.state === 'warn' && !layerOffForDcs(profile, a.name))) { kind = 'warn'; label = 'VR add-ons, one needs a look'; }
    const key = kind+'|'+text; if (tag.dataset.key !== key) { tag.dataset.key = key; tag.className = 'n'+(kind ? ' '+kind : ''); tag.innerHTML = kind === 'warn' ? icon('warn') : escape(text); }
    tag.hidden = !text && !kind; b.setAttribute('aria-label',label);
    s.tabs.forEach(t => { const tab = $('tab-'+t); if (tab) { tab.hidden = tabHidden(t, profile); tab.classList.toggle('on', groupOn(t, profile)); } });
  });
  Object.keys(UI.groups).forEach(g => { $('group-'+g).hidden = groupHidden(g, profile); });
}
/** Beside the settings: gain, cost, picture, needs, key and what the last flight's log says. */
function renderInfo() {
  const tab = page, box = $('info-'+tab); if (!box || !profile) return;
  const g = UI.groups[tab], ran = tab === 'lights' ? g.main.some(featureRan) && ['One was off last flight','bad'] : featureRan(g.feature), key = g.key ? hotkeyText(profile[g.key], HOTKEYS[g.key].fallback) : '';
  const rows = [['You get',g.get],['It costs',g.cost],['Picture',g.picture],['Needs',g.needs],['Key in flight',key && escape(key)+` <button type="button" class="link-button" data-reveal="${g.key}">Change</button>`,true],['Last flight',ran && `<span class="${ran[1]}">${escape(ran[0])}</span>`,true]].filter(([,v]) => v);
  const html = rows.length > 1 ? `<dl>${rows.map(([k,v,raw]) => `<dt>${k}</dt><dd>${raw ? v : escape(v)}</dd>`).join('')}</dl>` : '';
  if (box.dataset.html !== html) { box.dataset.html = html; box.innerHTML = html; } box.hidden = !html;
}
/** Features made of parts: one that stopped is a part of them. */
const PARTLY_OFF = ['engineOptimizations','dlssImprovements'];
/** What a feature did in the last flight, only from what its log says (FlightFeatures): [text, tone] or null. */
function featureRan(path) {
  const r = path && !flight?.running && flight?.ran?.[path]; if (!r) return null;
  if (r.state === 'ran') return ['Ran last flight','good'];
  if (r.state === 'failed') return ['Did not start last flight','bad'];
  return [PARTLY_OFF.includes(path) ? 'A part was off last flight' : 'Was off last flight','bad'];
}
/** Features that stopped or failed in the last flight: [{path, group, title, text}], until the pilot said it is fine. */
function flightTrouble() {
  if (flight?.running || !flight?.ran) return [];
  let seen = null; try { seen = localStorage.getItem('flightTroubleSeen'); } catch { }
  if (seen && seen === flight.flight?.start) return [];
  return Object.entries(flight.ran).filter(([,r]) => r.state !== 'ran').map(([path, r]) => ({path, group:UI.groupOf[path].group, title:r.state === 'failed' ? `${nameOf(path)} did not start` : PARTLY_OFF.includes(path) ? `Part of ${nameOf(path)} was off` : `${nameOf(path)} was off`, text:r.detail || ''}));
}

// ---- Menus ---------------------------------------------------------------------------------------------------------
let openMenuNow = null;
/** Opens a menu under (or above) its button. Arrows, Home, End, letters, Enter; Esc and Tab close it and give the focus back. */
function openMenu(button, menu, onClose = null) {
  if (openMenuNow?.menu === menu) { closeMenu(); return; }
  closeMenu();
  menu.hidden = false; button.setAttribute('aria-expanded','true'); openMenuNow = {button, menu, onClose};
  menu.style.maxHeight = ''; menu.style.width = '';
  const b = button.getBoundingClientRect(), below = innerHeight - b.bottom - 14, above = b.top - 14, need = menu.offsetHeight, under = below >= Math.min(need, 260) || below >= above;
  if (menu.classList.contains('pick-menu')) menu.style.width = Math.max(b.width, 300)+'px';
  menu.style.maxHeight = Math.max(120, under ? below : above)+'px';
  const right = menu.dataset.align === 'right';
  menu.style.left = Math.max(8, Math.min(right ? b.right - menu.offsetWidth : b.left, innerWidth - menu.offsetWidth - 8))+'px';
  menu.style.top = (under ? b.bottom + 6 : Math.max(8, b.top - 6 - menu.offsetHeight))+'px';
  const items = menuItems(menu); (items.find(i => i.getAttribute('aria-checked') === 'true' || i.getAttribute('aria-selected') === 'true') ?? items[0])?.focus();
}
const menuItems = menu => [...menu.querySelectorAll('[role^=menuitem],[role=option]')].filter(i => !i.disabled && !i.closest('[hidden]'));
function closeMenu(refocus = false) {
  if (!openMenuNow) return; const {button, menu, onClose} = openMenuNow; openMenuNow = null;
  menu.hidden = true; button.setAttribute('aria-expanded','false'); if (refocus) button.focus(); onClose?.();
}
let typed = '', typedAt = 0;
function menuKey(e) {
  if (!openMenuNow) return; const {menu} = openMenuNow, items = menuItems(menu), at = items.indexOf(document.activeElement);
  if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); closeMenu(true); return; }
  if (e.key === 'Tab') { closeMenu(true); return; }
  const next = {ArrowDown:at+1,ArrowUp:at < 0 ? items.length-1 : at-1,Home:0,End:items.length-1}[e.key];
  if (next !== undefined && items.length) { e.preventDefault(); items[(next+items.length)%items.length].focus(); return; }
  if (e.key.length === 1 && e.key !== ' ' && !e.ctrlKey && !e.altKey && !e.metaKey) {
    const now = Date.now(); typed = now - typedAt > 700 ? e.key.toLowerCase() : typed + e.key.toLowerCase(); typedAt = now;
    const from = typed.length === 1 ? at + 1 : Math.max(0, at), order = [...items.slice(from), ...items.slice(0, from)];
    order.find(i => i.textContent.trim().toLowerCase().startsWith(typed))?.focus();
  }
}
/** A select with many choices: a button that opens them as a list, each with what it does. The select stays the field's input. */
function picker(f) {
  const select = f.input, path = f.path, label = $('label-'+path);
  select.classList.add('seg-native'); select.tabIndex = -1; select.setAttribute('aria-hidden','true'); label.removeAttribute('for');
  const b = document.createElement('button'); b.type = 'button'; b.className = 'pick'; b.id = 'pick-'+path; b.setAttribute('aria-haspopup','listbox'); b.setAttribute('aria-expanded','false');
  b.setAttribute('aria-labelledby',`label-${path} pick-${path}`); b.setAttribute('aria-describedby',select.getAttribute('aria-describedby') || ''); b.innerHTML = `<span></span>${icon('down')}`;
  select.after(b); f.picker = b;
  b.addEventListener('click',() => {
    const menu = $('pickMenu'), lines = new Map(f.choices.map(c => [String(c[0]), c]));
    menu.setAttribute('aria-labelledby','label-'+path);
    menu.innerHTML = [...select.options].filter(o => !o.hidden || o.selected).map(o => { const c = lines.get(o.value), on = o.value === select.value;
      const line = c && choiceLine(f, c); return `<button type="button" role="option" class="mi" data-value="${escape(o.value)}" aria-selected="${on}"${o.disabled ? ' disabled' : ''}>${on ? icon('check') : '<i></i>'}<span><b>${escape(o.textContent)}</b>${line ? `<small>${escape(line)}</small>` : ''}</span>${c?.[3] ? `<em>${escape(c[3])}</em>` : ''}</button>`; }).join('');
    menu.onclick = e => { const item = e.target.closest('[data-value]'); if (!item) return; const value = item.dataset.value; closeMenu(true); if (select.value !== value) { select.value = value; select.dispatchEvent(new Event('change',{bubbles:true})); } };
    openMenu(b, menu);
  });
  b.addEventListener('keydown',e => { if ((e.key === 'ArrowDown' || e.key === 'ArrowUp') && openMenuNow?.button !== b) { e.preventDefault(); e.stopPropagation(); b.click(); } });
  return f;
}

// ---- Messages, questions, Undo --------------------------------------------------------------------------------------
let toastUndo = null;
/** A short note at the bottom; undo: what its Undo button does. */
function say(text, undo = null) {
  toastUndo = undo; $('toastText').textContent = text; $('toastUndo').hidden = !undo; $('toast').classList.remove('error'); $('toast').hidden = false;
  clearTimeout(toastTimer); toastTimer = setTimeout(() => { $('toast').hidden = true; }, undo ? 9000 : 5000);
}
/** One question before something that cannot be taken back in the app: true when the pilot agrees. */
function ask(title, html, ok, cancel = 'Cancel') {
  return new Promise(resolve => {
    const d = $('askDialog'); $('askTitle').textContent = title; $('askText').innerHTML = html; $('askOk').textContent = ok; $('askCancel').textContent = cancel;
    d.returnValue = ''; d.addEventListener('close',() => resolve(d.returnValue === 'ok'),{once:true}); d.showModal(); $('askOk').focus();
  });
}
/** The settings before each edit, the last one last. Dragging a slider is one edit. */
let undoSteps = [], shownProfile = null;
function rememberEdit() {
  const now = {profile:clone(profile), dcs, options, combinations:clone(combinations)}, before = shownProfile; shownProfile = now; if (!before) return;
  const props = changedProps(before.profile, now.profile); if (before.dcs !== dcs) props.push('dcs'); if (before.options !== options) props.push('options');
  changedCombinations(before.combinations, now.combinations).forEach(p => { if (!props.includes(p)) props.push(p); });
  if (!props.length) return;
  const last = undoSteps.at(-1), key = props.join();
  if (last && last.key === key && Date.now() - last.at < 1500) { last.at = Date.now(); return; }
  undoSteps.push({before, key, props, at:Date.now()}); if (undoSteps.length > 100) undoSteps.shift();
}
/** Settings that came from elsewhere (a preset, a file, a launch): earlier edits belong to what was there before. */
function forgetEdits() {
  const now = {profile:clone(profile), dcs, options, combinations:clone(combinations)};
  if (shownProfile && (changedProps(shownProfile.profile, now.profile).length || shownProfile.dcs !== dcs || shownProfile.options !== options)) undoSteps = [];
  shownProfile = now;
}
function takeSettings(next, note, undo = null) {
  if (next.combinations && next.profile) setCombinations(next.combinations);
  profile = clone(next.profile ?? next); if ('dcs' in next && next.profile) { dcs = next.dcs; options = next.options; }
  invalid.clear(); rememberProvider(profile); fields.forEach(f => { if (f.path === 'dcs') setFieldValue(f, dcs); else if (f.path === 'options') setFieldValue(f, options); });
  showProfile(); change(); boostChanged(); if (note) say(note, undo);
}
function undoLast() {
  if (busy) return; const step = undoSteps.pop(); if (!step) return;
  shownProfile = null; takeSettings(step.before);
  say('Undone: '+(listNames(step.props) || 'the last change')+'.');
}
const listNames = props => [...new Set(props.map(p => describeProp(p)?.name).filter(Boolean))].join(', ');
/** Puts single settings back to what they are in `base`. */
function putBack(props, base) {
  if (busy || !base) return; const before = {profile:clone(profile), dcs, options, combinations:clone(combinations)}, next = clone(profile);
  props.forEach(p => { if (p === 'dcs' || p === 'options') return; if (base[p] === undefined) delete next[p]; else next[p] = clone(base[p]); });
  takeSettings({profile:next, dcs, options, combinations:appliedCombinations(props)}, `${listNames(props)} put back.`, () => { undoSteps.pop(); shownProfile = null; takeSettings(before); });
}
/** The properties that together say which headset: one line, and put back together. */
const ROUTE_PROPS = ['desktop','runtime','questPro','steamVrHeadset','picoConnect','metaLink'];
/** What a property of the profile is called: {key, name, group, text(profile)}; null for values that only follow others. */
function describeProp(prop) {
  if (['id','name','schemaVersion','quadFocusAdapter','savedAt','updatedAt'].includes(prop)) return null;
  if (ROUTE_PROPS.includes(prop)) return {key:'route', name:'Headset', group:null, props:ROUTE_PROPS, text:p => routeName(p)};
  if (prop === 'layersOffForDcs') return {key:prop, name:'VR add-ons off for DCS', group:'addons', props:[prop], text:p => String((p.layersOffForDcs ?? []).length)};
  if (/^flightDisplay/.test(prop)) return {key:'flightDisplayMode', name:nameOf('flightDisplayMode'), group:'helpers', props:['flightDisplayWidth','flightDisplayHeight','flightDisplayRefresh'], text:displayModeLabel};
  const list = fields.filter(f => f.prop === prop), f = list.find(x => !hiddenOnPage(x)) ?? list[0];
  if (f) return {key:prop, name:nameOf(f.path), path:f.path, group:f.group, props:[prop], text:p => valueText(f, p)};
  if (prop === 'developerOptions') return {key:prop, name:'Developer options', group:null, props:[prop], text:p => p.developerOptions ? 'On' : 'Off'};
  return {key:prop, name:prop, group:null, props:[prop], text:p => p[prop] === undefined || p[prop] === null ? '—' : p[prop] === true ? 'On' : p[prop] === false ? 'Off' : String(p[prop])};
}
/** The differences between two profiles, named: [{key, name, group, path, props, from, to}] in page order. */
function changesBetween(a, b) {
  if (!a || !b) return []; const out = new Map();
  for (const prop of changedProps(a, b)) { const d = describeProp(prop); if (d && !out.has(d.key)) out.set(d.key, {...d, from:d.text(a), to:d.text(b)}); }
  return inPageOrder([...out.values()]);
}
function inPageOrder(list) {
  const order = Object.keys(UI.groups);
  return list.sort((x, y) => order.indexOf(x.group) - order.indexOf(y.group) || (UI.groupOf[x.path]?.order ?? 0) - (UI.groupOf[y.path]?.order ?? 0));
}
/** What the draft changes of `base`, with the combinations: they are no part of a profile, and always wait for the next launch. */
function changesSince(base) {
  const list = changesBetween(base, profile), waiting = pendingCombinations();
  for (const c of list) if (c.props[0] in BRIDGE_KEYS) c.from = appliedKeyText(base, c.props[0]);
  for (const p of waiting) {
    const there = list.find(c => c.props[0] === p); if (there) { there.combination = true; continue; }
    const from = appliedKeyText(base, p), d = describeProp(p), to = d.text(profile);
    list.push({...d, from, to:to === from ? 'Other sounds' : to, combination:true});
  }
  return inPageOrder(list);
}
const placeName = group => group ? (UI.groups[group].name) : '';

// ---- The settings of the last launch and what changed since ----------------------------------------------------------
/** What DCS started with: the take-off settings in flight, else the applied ones. */
const launchBase = () => (state?.dcsRunning && flightLog?.open ? flightLog.takeoff : state?.appliedDraft) ?? null;
/** Changes the next launch brings: in flight without those DCS already has. What was sent to DCS counts by the app's answer
 *  (liveWaits), what was edited since by its tag. */
function waitingChanges() {
  const start = state?.appliedDraft; if (!start || !profile) return [];
  if (!state.dcsRunning) return changesSince(start);
  const live = liveSet(), held = changesSince(start).filter(c => c.combination || c.props.some(p => liveWaits.has(p)));
  return [...held, ...changesBetween(liveBase || start, profile).filter(c => !held.some(h => h.key === c.key) && !(liveMode() && c.props.every(p => live.has(p))))];
}
function renderChanges() {
  if (!profile || !state) return;
  const waiting = waitingChanges(), flying = Boolean(state.dcsRunning), base = launchBase();
  const total = flying && base ? changesSince(base).length : waiting.length;
  $('changedCount').textContent = total ? total+' changed' : ''; $('changedCount').hidden = !total;
  const live = total - waiting.length, tray = $('tray');
  tray.hidden = !total || page === 'live'; tray.classList.toggle('lv', flying && !waiting.length);
  const names = list => list.map(c => c.name).join(', ');
  $('trayText').textContent = !total ? '' : flying && !waiting.length ? `${live} ${live === 1 ? 'change' : 'changes'} live in DCS`
    : (flying && live ? `${live} live in DCS. ` : '')+`${waiting.length} ${waiting.length === 1 ? 'change' : 'changes'} for the next launch: ${names(waiting)}`;
  $('trayText').title = $('trayText').textContent; $('trayUndo').disabled = busy || !undoSteps.length;
  // Under each setting: what it was at the last launch.
  const waitingCombinations = pendingCombinations();
  fields.forEach(f => {
    const line = $('was-'+f.path); if (!line) return; const isPath = f.path === 'dcs' || f.path === 'options';
    const combination = f.path in BRIDGE_KEYS && base && waitingCombinations.includes(f.path);
    const changed = combination || base && !isPath && !invalid.has(f.path) && changedProps(base, profile).includes(f.prop) || base && f.path === 'flightDisplayMode' && displayModeKey(base) !== displayModeKey(profile);
    const text = changed ? `${flying ? 'At launch' : 'Last launch'}: ${f.path in BRIDGE_KEYS ? appliedKeyText(base, f.path) : valueText(f, base)}` : '', key = text; line.hidden = !changed;
    if (line.dataset.key !== key) { line.dataset.key = key; line.innerHTML = changed ? `${escape(text)} · <button type="button" class="link-button" data-putback="${f.path}" aria-label="Put back ${escape(f.title)}">Put back</button>` : ''; }
  });
  if ($('changesDialog').open) renderChangesDialog();
}
const changeRow = (c, act) => `<li><span class="cn"><b>${escape(c.name)}</b>${c.group ? `<small>${escape(placeName(c.group))}</small>` : ''}</span><span class="ft"><s>${escape(c.from)}</s> <i aria-hidden="true">→</i><span class="sr"> to </span> <b>${escape(c.to)}</b></span>${act ? `<button type="button" class="link-button" data-${act}="${escape(c.props.join())}" aria-label="Put back ${escape(c.name)}">Put back</button>` : ''}</li>`;
function renderChangesDialog() {
  const base = launchBase(), list = changesSince(base), waiting = new Set(waitingChanges().map(c => c.key)), flying = state?.dcsRunning;
  const live = list.filter(c => !waiting.has(c.key)), next = list.filter(c => waiting.has(c.key));
  $('changesList').innerHTML = !list.length ? '<p class="fine">No changes since the last launch.</p>'
    : (flying && live.length ? `<h3>Live in DCS</h3><ul class="chg">${live.map(c => changeRow(c,'back')).join('')}</ul>` : '')
    + (next.length ? `${flying && live.length ? '<h3>At the next launch</h3>' : ''}<ul class="chg">${next.map(c => changeRow(c,'back')).join('')}</ul>` : '');
  $('changesUndoAll').disabled = !list.length || busy;
}

// ---- In flight -----------------------------------------------------------------------------------------------------
/** This flight's live changes: {open, start, takeoff, entries:[{id, at, prop, from, to}]}. It survives a restart of the app. */
let flightLog = null, logSkip = new Set(), logId = 0;
function loadFlightLog() { try { flightLog = JSON.parse(localStorage.getItem('flightLog') || 'null'); } catch { flightLog = null; } }
function saveFlightLog() { try { if (flightLog) localStorage.setItem('flightLog', JSON.stringify(flightLog)); else localStorage.removeItem('flightLog'); } catch { } }
/** DCS started or closed: the take-off settings are the ones applied then; the list stays until the next flight. */
function followFlight() {
  if (!state) return;
  if (state.dcsRunning) { if (!flightLog?.open && state.appliedDraft) { flightLog = {open:true, start:Date.now(), takeoff:clone(state.appliedDraft), entries:[]}; saveFlightLog(); } }
  else if (flightLog?.open) { flightLog.open = false; saveFlightLog(); }
}
/** A live change DCS has taken: kept with the value before it, so each one has its way back. */
function logLive(before, after, applied) {
  if (!flightLog?.open || !before) return;
  const done = new Set();
  for (const prop of changedProps(before, after).filter(p => applied.includes(p))) {
    const d = describeProp(prop); if (!d || done.has(d.key)) continue; done.add(d.key);
    if (logSkip.has(prop)) { logSkip.delete(prop); continue; }
    const last = flightLog.entries.at(-1), value = p => Object.fromEntries(d.props.map(k => [k, p[k]]));
    if (last && last.key === d.key && Date.now() - last.at < 8000) { last.to = value(after); last.at = Date.now(); if (JSON.stringify(last.to) === JSON.stringify(last.from)) flightLog.entries.pop(); }
    else flightLog.entries.push({id:++logId+'-'+Date.now(), key:d.key, at:Date.now(), from:value(before), to:value(after)});
  }
  saveFlightLog();
}
function undoLive(id) {
  const at = flightLog?.entries.findIndex(e => e.id === id) ?? -1; if (at < 0 || busy) return; const entry = flightLog.entries[at];
  // Later changes of the same setting go with it: the setting is what it was before this one.
  flightLog.entries = flightLog.entries.filter((e, i) => i < at || e.key !== entry.key); saveFlightLog();
  if (state?.dcsRunning) Object.keys(entry.from).forEach(k => { if (JSON.stringify(profile[k]) !== JSON.stringify(entry.from[k])) logSkip.add(k); });
  putBack(Object.keys(entry.from), {...profile, ...entry.from}); renderLivePage(); renderFlightChanges();
}
function backToTakeoff() {
  if (!flightLog?.takeoff || busy) return; const before = {profile:clone(profile), dcs, options, combinations:clone(combinations)}, entries = flightLog.entries;
  changedProps(flightLog.takeoff, profile).forEach(p => logSkip.add(p)); flightLog.entries = []; saveFlightLog();
  takeSettings({profile:flightLog.takeoff, dcs, options, combinations:appliedCombinations()}, 'Back to the take-off settings.', () => { logSkip = new Set(changedProps(flightLog.takeoff, before.profile)); flightLog.entries = entries; saveFlightLog(); takeSettings(before); });
  renderLivePage(); renderFlightChanges();
}
const LIVE_TABS = {
  color:['Color and night', () => ['colorMode', ...(profile.colorMode === 'Off' ? [] : [`color${profile.colorMode}ExposureEv`,`color${profile.colorMode}NightEv`,`color${profile.colorMode}Saturation`]),'nightVision','glare','evenLightsCity','evenLightsStars','evenLightsSun']],
  depth:['Depth', () => ['farDepth','farDepthPreset','depthBoost',profile.depthBoostMode === 'Enhanced' ? 'depthBoostMax' : 'depthBoostRealisticMax','gVision','gazeDof']],
  sharp:['Sharpness', () => ['quadSharpening','peripheryStability','peripheryStabilityStrength','dlssImprovements']],
  smooth:['Smoothness', () => ['frameGenFactor','frameGenAdaptiveCadence','frameGen','headTurnCompensation']]
};
let liveTab = 'color';
/** A tab's settings on this route, and the tabs that have one: on a monitor the VR pages are hidden, and so are their rows here. */
const liveSettings = id => LIVE_TABS[id][1]().filter(path => !groupHidden(fieldOf(path).group, profile));
const liveTabs = () => Object.keys(LIVE_TABS).filter(id => liveSettings(id).length);
/** The rows shown on the In flight page are the settings' own: they come from their tab and go back when the page is left. */
const movedRows = new Map();
function borrowRows(paths) {
  returnRows(); $('liveRows').replaceChildren();
  paths.forEach(path => { const e = $('setting-'+path); const mark = document.createComment(path); e.before(mark); movedRows.set(e, mark); $('liveRows').append(e); });
  showReasons();
}
function returnRows() { if (!movedRows.size) return; movedRows.forEach((mark, e) => mark.replaceWith(e)); movedRows.clear(); showReasons(); }
const LIVE_KEYS = ['diagnosticOverlayKey','colorModeKey','frameGenModeKey','engineToggleKey'];
function renderLivePage() {
  if (page !== 'live' || !profile || !state) return;
  const flying = Boolean(state.dcsRunning), ready = flying && state.launchReady;
  $('liveOff').hidden = ready; $('liveOn').hidden = !ready;
  if (!ready) { returnRows(); $('liveOffText').textContent = flying ? 'This DCS runs without settings from DCS Control. Start it with Launch DCS to change settings in flight.' : profile.desktop ? 'While DCS runs, DLSS improvements change here at once.' : 'While DCS runs, color, depth and sharpness change here at once.'; $('liveLaunch').hidden = flying; return; }
  const tabs = liveTabs(); if (!tabs.includes(liveTab)) liveTab = tabs[0];
  const paths = liveSettings(liveTab), now = [...movedRows.keys()].map(e => e.id.slice(8));
  if (paths.join() !== now.join()) { const focus = document.activeElement?.id; borrowRows(paths); if (focus && document.activeElement?.id !== focus) $(focus)?.focus({preventScroll:true}); }
  Object.keys(LIVE_TABS).forEach(id => { const b = $('liveTab-'+id), on = id === liveTab; b.hidden = !tabs.includes(id); b.setAttribute('aria-selected',String(on)); b.tabIndex = on ? 0 : -1; });
  $('liveRows').setAttribute('aria-labelledby','liveTab-'+liveTab);
  $('livePageToggle').checked = liveOn;
  const time = at => new Date(at).toLocaleTimeString('en-GB',{hour:'2-digit',minute:'2-digit'}), log = [...(flightLog?.entries ?? [])].reverse();
  $('liveLog').innerHTML = log.map(e => liveEntry(e, time(e.at))).join('') + `<li class="st0"><small>Take-off</small>${escape(state.presets?.active ? 'Preset '+state.presets.active : 'Settings at launch')}</li>`;
  $('takeoffBack').disabled = busy || !flightLog?.takeoff || !changedProps(flightLog.takeoff, profile).length && !pendingCombinations().length;
  const waiting = waitingChanges(); $('liveWaiting').hidden = !waiting.length; $('liveWaitingList').innerHTML = waiting.map(c => changeRow(c,'back')).join('');
  $('liveKeysTitle').textContent = profile.desktop ? 'Keys in DCS' : 'Keys in the headset';
  $('liveKeys').innerHTML = LIVE_KEYS.filter(k => HOTKEYS[k].used(profile)).map(k => `<li><span>${escape(HOTKEYS[k].name[0].toUpperCase()+HOTKEYS[k].name.slice(1))}</span><b>${escape(hotkeyText(profile[k], HOTKEYS[k].fallback))}</b></li>`).join('');
}
const entryText = (e, side) => describeProp(Object.keys(e.from)[0]).text({...profile, ...side});
const liveEntry = (e, when, actions = `<button type="button" class="link-button" data-live-undo="${escape(e.id)}">Undo</button>`) => { const d = describeProp(Object.keys(e.from)[0]);
  return `<li>${when ? `<small>${when}</small>` : ''}<div><b>${escape(d.name)}</b>${actions}</div><span class="ft"><s>${escape(entryText(e, e.from))}</s> <i aria-hidden="true">→</i><span class="sr"> to </span> <b>${escape(entryText(e, e.to))}</b></span></li>`; };

// ---- Last flight: the changes made in it -----------------------------------------------------------------------------
function renderFlightChanges() {
  const list = !state?.dcsRunning && flightLog && !flightLog.open ? flightLog.entries : [];
  $('flightChanges').hidden = !list.length;
  $('flightChangesList').innerHTML = list.map(e => liveEntry(e, '', `<button type="button" class="link-button" data-live-keep="${escape(e.id)}">Keep</button><button type="button" class="link-button" data-live-undo="${escape(e.id)}">Put back</button>`)).join('');
}
function renderTrouble() {
  const list = flightTrouble();
  const html = list.map(t => `<div class="warn">${icon('warn')}<p><b>${escape(t.title)}</b><small>${escape(t.text ? t.text[0].toUpperCase()+t.text.slice(1) : 'The log of the flight has the reason.')}</small></p>`);
  $('homeTrouble').innerHTML = html.map(h => h+'<button type="button" class="button secondary" data-open-page="flight">See the flight</button></div>').join('');
  $('flightTrouble').innerHTML = html.map((h, i) => h+`<button type="button" class="button quiet" data-trouble-seen>Dismiss</button><button type="button" class="button secondary" data-open-page="${escape(list[i].group)}">Open settings</button></div>`).join('');
}

// ---- Home ------------------------------------------------------------------------------------------------------------
const HOME = [[['Speed and smoothness',['engine','boost','quad','framegen']],['Sound',['audio']]],[['Picture and depth',['dlss','color','far','depthboost','stability','rotation','dlss5']]]];
const HOME_KEYS = {engine:'engine', boost:'boost', quad:'quad', framegen:'framegen', dlss5:'dlss'};
let lastColor = 'Fix';
function buildHome() {
  $('featureList').innerHTML = HOME.map(column => `<div>${column.map(([title, ids]) => `<section class="home-group"><h2>${title}</h2>${ids.map(id => { const g = UI.groups[id];
    return `<div class="feature" id="feature-${id}">${icon(GROUP_ICONS[id])}<div><button type="button" class="home-name" data-open-group="${id}" aria-label="${g.name}: open settings"><b id="featureTitle-${id}">${g.name}</b><small id="featureSummary-${id}"></small></button><small class="ran" id="featureRan-${id}" hidden></small><div class="feature-notes" id="featureNotes-${id}"></div></div><input type="checkbox" class="switch" role="switch" id="featureCheck-${id}" data-group="${id}" aria-labelledby="featureTitle-${id}" aria-describedby="featureSummary-${id} featureRan-${id}"></div>`; }).join('')}</section>`).join('')}</div>`).join('');
  $('featureList').addEventListener('change',e => {
    const id = e.target.dataset?.group; if (!id || busy) return; const on = e.target.checked, path = UI.groups[id].feature;
    if (id === 'dlss5') { profile.neuralRendering = on; resolveFeatures(profile); }
    else if (HOME_KEYS[id]) setFeature(profile, HOME_KEYS[id], on);
    else if (id === 'color') profile.colorMode = on ? lastColor : 'Off';
    else profile[path] = on;
    showProfile([path]); change(); if (id === 'boost') boostChanged();
  });
}
/** What a switched-on feature is set to; the group's own line while it is off. */
function homeSummary(id, p) {
  if (!groupOn(id, p)) return UI.groups[id].line;
  if (HOME_KEYS[id]) return featureSummary(HOME_KEYS[id], p);
  if (id === 'color') return valueText(fieldOf('colorMode'), p)+(Number(p.panelGamut) ? ' · Panel color correction' : '');
  if (id === 'far') return 'Strength: '+valueText(fieldOf('farDepthPreset'), p);
  if (id === 'depthboost') return `${valueText(fieldOf('depthBoostMode'), p)} · up to ×${num(depthMax(p))}`;
  if (id === 'stability') return 'Strength: '+num(p.peripheryStabilityStrength);
  return UI.groups[id].line;
}
function renderHomeRows() {
  if (profile.colorMode !== 'Off') lastColor = profile.colorMode;
  const notes = featureNotes(profile);
  HOME.flat().flatMap(([,ids]) => ids).forEach(id => {
    const on = groupOn(id, profile), box = $('featureCheck-'+id), f = fieldOf(UI.groups[id].feature), need = on ? groupNeed(id, profile) : null, ran = on ? featureRan(UI.groups[id].feature) : null;
    const row = $('feature-'+id); row.hidden = groupHidden(id, profile) || (id === 'rotation' && !on && !vectorXrFound()); row.classList.toggle('on', on);
    box.checked = on; box.disabled = busy || (!on && Boolean(f?.condition && !f.condition(profile)));
    const summary = homeSummary(id, profile); $('featureSummary-'+id).textContent = summary; $('featureSummary-'+id).title = summary;
    const line = $('featureRan-'+id); line.hidden = !ran; line.textContent = ran?.[0] ?? ''; line.className = 'ran '+(ran?.[1] ?? '');
    const list = HOME_KEYS[id] ? notes[HOME_KEYS[id]] : []; if (need && !list.some(n => n[0] === 'needs')) list.push(['needs', need[0], need[1], 'Open']);
    const html = on || id === 'dlss5' ? list.map(noteHtml).join('') : ''; const holder = $('featureNotes-'+id); if (holder.innerHTML !== html) holder.innerHTML = html;
  });
  document.querySelectorAll('.home-group').forEach(g => { g.hidden = [...g.querySelectorAll('.feature')].every(r => r.hidden); });
}
/** Home: what Launch DCS does now, what is left to check, and the last flight in one line. */
function renderDashboard() {
  if (!profile || !state) return;
  renderLaunchNotice(); renderAddOnOffers(); renderHomeRows();
  const mode = launchState(), items = checkItems(), fix = items.filter(c => c.group === 'fix').length, check = items.filter(c => c.group === 'check').length, first = !state.appliedProfile && !state.originals?.count, stuck = mode === 'running' && stuckDcs();
  // While DCS runs, what is in DCS is what was applied: named only when the switches (the draft) say something else.
  const inDcs = mode === 'running' && state.appliedDraft && runsWith(state.appliedDraft) !== runsWith(profile) ? 'In DCS now: ' + runsWith(state.appliedDraft, state.launchNotice).split(' · ').slice(1).join(' · ') + '.' : '';
  const headline = stuck ? STUCK_WORDS[stuck][0] : {ready:'Ready to fly', running:'DCS is running', changes:state.appliedDraft ? 'Ready to launch' : 'Ready for the first launch', invalid:'Some values are out of range'}[mode];
  const applied = state.updateNotInstalled && matchesApplied() ? 'DCS Control was updated. Launch DCS installs the new files; until then DCS runs the old ones.' : state.appliedDraft ? 'Launch DCS applies your changes.' : 'Launch DCS first saves DCS’s original files, then applies these settings.';
  const sentence = {ready:state.foveaChanged || (runsWith(profile).endsWith('DCS as it is') ? 'No feature is on.' : 'DCS has your settings.'), running:stuck ? STUCK_WORDS[stuck][1] : [inDcs, liveMode() ? 'Settings marked Live change at once.' : ''].filter(Boolean).join(' '), changes:applied, invalid:'Correct the marked values before you launch.'}[mode];
  const p = state.dcsRunning && state.appliedDraft ? state.appliedDraft : profile, out = stuck ? null : homeOutput(p, state);
  const blocked = fix && (mode === 'ready' || mode === 'changes') ? items.find(c => c.group === 'fix') : null;
  if (page === 'home') $('pageTitle').textContent = blocked ? 'Not ready' : headline;
  $('dashStatus').className = 'dash-status '+mode; const vram = mode !== 'running' && state.vramLine ? `<p class="dash-vram">${escape(state.vramLine)}</p>` : '';
  const html = `<div class="dash-main"><p class="sub">${escape(blocked ? blocked.text ?? blocked.detail ?? sentence : sentence)}${out ? ` <span id="homeOutput">In the headset: up to ${out.fps} FPS at ${out.hz} Hz.</span>` : ''}</p>${vram}</div><div class="dash-side">`
    + (stuck ? `<button type="button" class="button secondary" data-end-dcs>${endDcsLabel()}</button>` : '')
    + (fix ? `<button type="button" class="link-button fix" data-open-page="checks">${fix} to fix</button>` : '') + (check ? `<button type="button" class="link-button check" data-open-page="checks">${check} to check</button>` : '')
    + (mode === 'running' && !stuck ? '<button type="button" class="link-button" data-open-page="live">In flight</button>' : '')
    + (first ? '<button type="button" id="guidedSetup" class="button secondary">Guided setup</button>' : '') + '</div>';
  if ($('dashStatus').dataset.html !== html) { $('dashStatus').dataset.html = html; $('dashStatus').innerHTML = html; }
}

// ---- Presets ---------------------------------------------------------------------------------------------------------
/** What every preset holds: {items:[{name, profile}], opened}; asked when the page opens and after each preset command. */
let presetContents = null, contentsSequence = 0, compareNames = null;
async function loadPresetContents() {
  const mine = ++contentsSequence;
  try { await flushDraft(); const r = await request('presetContents'); if (mine === contentsSequence) { presetContents = r; renderPresetExtras(); } } catch { }
  return presetContents;
}
const contentOf = name => name === state?.presets?.active ? profile : presetContents?.items.find(i => i.name === name)?.profile ?? null;
function renderPresetExtras() {
  const active = state?.presets?.active, opened = active && presetContents?.opened, changed = opened ? changesBetween(opened, profile) : [];
  $('presetSince').hidden = !changed.length;
  $('presetSinceText').textContent = changed.length ? `Changed since opened: ${changed.map(c => c.name).join(', ')}` : '';
  // Side by side: every setting in which the presets differ.
  const names = (state?.presets?.items ?? []).filter(contentOf); $('presetCompare').hidden = names.length < 2;
  if (names.length < 2) { $('presetTable').innerHTML = ''; return; }
  if (!compareNames || compareNames.some(n => !names.includes(n)) || compareNames.length < 2) compareNames = [...names].sort((a, b) => (b === active) - (a === active)).slice(0, 3);
  $('presetPick').hidden = names.length < 3;
  $('presetPick').innerHTML = names.length < 3 ? '' : names.map(n => `<label><input type="checkbox" data-compare="${escape(n)}"${compareNames.includes(n) ? ' checked' : ''}> ${escape(n)}</label>`).join('');
  const chosen = compareNames.map(contentOf), rows = new Map();
  for (let i = 1; i < chosen.length; i++) changesBetween(chosen[0], chosen[i]).forEach(c => rows.set(c.key, c));
  const order = Object.keys(UI.groups), list = [...rows.values()].sort((a, b) => order.indexOf(a.group) - order.indexOf(b.group)); let place = null;
  $('presetTable').innerHTML = !list.length ? '<p class="fine">These presets hold the same settings.</p>'
    : `<table class="cmp"><thead><tr><th scope="col">Setting</th>${compareNames.map(n => `<th scope="col">${escape(n)}${n === active ? '<small>In use</small>' : ''}</th>`).join('')}</tr></thead><tbody>${list.map(c => {
      const values = chosen.map(p => c.text(p)), head = placeName(c.group) || 'General', title = head === place ? '' : `<tr><td class="ar" colspan="${chosen.length+1}">${escape(head)}</td></tr>`; place = head;
      return title+`<tr><th scope="row">${escape(c.name)}</th>${values.map(v => `<td${v !== values[0] ? ' class="df"' : ''}>${escape(v)}</td>`).join('')}</tr>`; }).join('')}</tbody></table>`;
}
/** What choosing a preset would change, then the choice. */
async function previewPreset(name) {
  await loadPresetContents(); const next = contentOf(name); if (!next) { presetState(null, null, {where:name, text:'The file of this preset cannot be read.'}); return; }
  const list = changesBetween(profile, next), lost = !state.presets.active && !matchesApplied();
  if (await ask(`Use ${name}`, (list.length ? `<ul class="chg">${list.map(c => changeRow(c)).join('')}</ul>` : '<p>The same settings as now.</p>')+(lost ? '<p class="why">The current settings are in no preset and will be replaced.</p>' : ''), 'Use')) await presetCommand('presetLoad',{name},name);
}

// ---- Search ----------------------------------------------------------------------------------------------------------
const plainWords = text => String(text ?? '').toLowerCase().normalize('NFD').replace(/[\u0300-\u036f]/g,'').replace(/[×]/g,'x').replace(/[^a-z0-9.+ ]+/g,' ').replace(/\s+/g,' ').trim();
function searchItems() {
  const items = [];
  fields.filter(f => !hiddenOnPage(f)).forEach(f => { const o = UI.settings[f.path] ?? {}, s = sectionOf(f.page);
    items.push({path:f.path, name:f.title, line:f.description || o.gain || UI.groups[f.group].line, words:[o.words, o.was, f.path, (f.choices ?? []).map(c => c[1]).join(' ')].join(' '), more:[f.description, f.detail, o.cost].join(' '), where:`${s.name} › ${UI.groups[f.group].name}`, value:valueText(f, profile), open:() => revealSetting(f)}); });
  Object.values(UI.groups).filter(g => !groupHidden(g.id, profile)).forEach(g => { if (g.main.some(p => nameOf(p) === g.name)) return; items.push({path:g.id, name:g.name, line:g.line, words:'', more:[g.get, g.cost, g.needs].join(' '), where:sectionOf(tabOf(g.id)).name, open:() => { navigate(tabOf(g.id), 'group-'+g.id); }}); });
  Object.entries(UI.actions).forEach(([id, a]) => { const run = ACTIONS[id]; if (!run || (a.at && UI.groups[a.at] && tabHidden(a.at, profile))) return; items.push({path:id, name:a.name, line:a.line ?? '', words:a.words ?? '', more:'', where:a.at ? sectionOf(a.at).name : '', action:true, open:run}); });
  return items;
}
/** Every word typed must fit; names count most, then the words pilots use for it, then the texts. */
function searchFor(query) {
  const words = plainWords(query).split(' ').filter(Boolean), items = searchItems(); if (!words.length) return items.filter(i => !i.action).slice(0, 0);
  const whole = words.join(' '), squeezed = whole.replace(/ /g,'');
  return items.map((item, at) => {
    const name = plainWords(item.name), other = plainWords(item.words), more = plainWords(item.more+' '+item.where); let score = name === whole ? 200 : name.startsWith(whole) ? 120 : name.replace(/ /g,'').includes(squeezed) || other.replace(/ /g,'').includes(squeezed) ? 40 : 0;
    for (const w of words) {
      const hit = text => (' '+text).includes(' '+w), part = w.length > 2 && name.includes(w);
      const s = hit(name) ? 40 : hit(other) ? 24 : part ? 20 : w.length > 2 && hit(more) ? 8 : 0; if (!s && !score) return null; score += s;
    }
    return {item, score, at};
  }).filter(Boolean).sort((a, b) => b.score - a.score || a.at - b.at).slice(0, 40).map(r => r.item);
}
function openSearch() { closeMenu(); $('searchDialog').showModal(); $('searchInput').value = ''; renderSearch(); $('searchInput').focus(); }
function renderSearch() {
  const query = $('searchInput').value; searchResults = searchFor(query);
  $('searchResults').innerHTML = searchResults.length ? searchResults.map((r, i) => `<button type="button" class="search-result" data-index="${i}"><span><b>${escape(r.name)}</b><small>${escape([r.where, r.line].filter(Boolean).join(' · '))}</small></span>${r.value ? `<span class="v">${escape(r.value)}</span>` : ''}</button>`).join('')
    : `<p class="none">${query.trim() ? 'Nothing found.' : 'Settings, features and actions. Try “stutter”, “dark” or “trails”.'}</p>`;
}
function openResult(r) { if (!r) return; $('searchDialog').close(); r.open(); }
/** The handlers of the catalogue's actions. */
const ACTIONS = {
  route:() => $('routeButton').click(), preset:() => $('presetButton').click(), launch:() => $('launch').click(), apply:() => $('apply').click(), launch2d:() => $('launch2d').click(), review:() => run('preview').catch(() => {}),
  live:() => navigate('live'), enddcs:() => { if (stuckDcs()) endDcsAsked(); else say('DCS is not hanging. Close it as usual.'); }, undoall:() => resetToApplied(), guided:() => window.setupWizard.open(), flight:() => navigate('flight'),
  presetnew:() => { navigate('presets'); $('presetPageNew').click(); }, presetfile:() => { navigate('presets'); $('importProfile').focus(); }, guide:() => navigate('guide'),
  enginestatus:() => navigate('engine','engineBlock'), shadercache:() => navigate('engine','engineBlock'), suite:() => navigate('engine','suiteBlock'), boostplan:() => navigate('boost','boostBlock'),
  pimaxread:() => { navigate('quad','setting-foveaSource'); rereadPimax(true); }, coverage:() => navigate('quad','coverageBlock'), cadence:() => navigate('framegen','cadenceBlock'),
  neuralreset:() => navigate('dlss5','resetNeural'), dlssfocus:() => navigate('dlss5','dlssFocusCard'), depthstatus:() => navigate('pupil','pupilBlock'), sofa:() => navigate('audio','setting-binauralHrtf'), audiostatus:() => navigate('audio','audioBlock'),
  detect:() => { navigate('dcs'); $('detectSetup').click(); }, sboys:() => navigate('dcs', $('sboysCard').hidden ? undefined : 'sboysCard'), addons:() => navigate('addons'), checks:() => { navigate('checks'); $('checkReadiness').click(); },
  detected:() => { navigate('help'); $('detectedCard').open = true; showBlock('detectedCard'); }, package:() => navigate('help','packageCard'), textreport:() => navigate('help','packageCard'), ran:() => navigate('flight','ranCard'), panelmsg:() => { $('messagesBlock').open = true; navigate('help','messagesBlock'); },
  updates:() => navigate('help','updatesCard'), whatsnew:() => showWhatsNew(false), rollback:() => navigate('help','rollbackButton'), notices:() => navigate('help','updatesCard'), tour:() => openTour(), developer:() => navigate('help','developerToggle'), support:() => $('railSupport').click(), stock:() => navigate('stock'), desktop:() => $('routeButton').click()
};

// ---- Help: every feature in one table --------------------------------------------------------------------------------
function renderGuide() {
  const box = $('featureGuide'); if (!box || !profile || page !== 'help') return;
  const rows = Object.values(UI.groups).filter(g => g.feature && !groupHidden(g.id, profile)).map(g => { const key = g.key ? hotkeyText(profile[g.key], HOTKEYS[g.key].fallback) : '';
    return `<tr><th scope="row"><button type="button" class="link-button" data-open-group="${g.id}">${escape(g.name)}</button>${groupOn(g.id, profile) ? '<small class="good">On</small>' : ''}</th><td>${escape(g.get)}</td><td>${escape(g.cost)}</td><td>${escape(g.needs ?? '')}</td><td>${escape(key)}</td></tr>`; }).join('');
  const html = `<table><thead><tr><th scope="col">Feature</th><th scope="col">You get</th><th scope="col">It costs</th><th scope="col">Needs</th><th scope="col">Key</th></tr></thead><tbody>${rows}</tbody></table>`;
  if (box.dataset.html !== html) { box.dataset.html = html; box.innerHTML = html; }
}

function initializeLayout() {
  loadFlightLog();
  // The menus of the top bar.
  [['presetButton','presetMenu'],['routeButton','routeMenu'],['launchMore','launchMenu'],['railSupport','supportMenu']].forEach(([b, m]) => {
    $(b).addEventListener('click',() => openMenu($(b), $(m)));
    $(b).addEventListener('keydown',e => { if (e.key === 'ArrowDown' && openMenuNow?.button !== $(b)) { e.preventDefault(); e.stopPropagation(); $(b).click(); } });
    $(m).addEventListener('click',e => { if (e.target.closest('[role^=menuitem]')) closeMenu(true); });
  });
  document.addEventListener('keydown',menuKey,true);
  document.addEventListener('pointerdown',e => { if (openMenuNow && !openMenuNow.menu.contains(e.target) && !openMenuNow.button.contains(e.target)) closeMenu(); },true);
  window.addEventListener('resize',() => closeMenu()); $('scrollArea').addEventListener('scroll',() => closeMenu());
  $('presetSaveNew').addEventListener('click',() => ACTIONS.presetnew()); $('presetManage').addEventListener('click',() => navigate('presets')); $('presetCompareOpen').addEventListener('click',() => navigate('presets','presetCompare'));
  $('presetUndoAll').addEventListener('click',() => resetToApplied()); $('routeDetect').addEventListener('click',() => ACTIONS.detect());
  $('endDcs').addEventListener('click',() => endDcsAsked()); $('openRecovery').addEventListener('click',() => navigate('stock'));
  // Changes and Undo.
  $('trayUndo').addEventListener('click',undoLast); $('trayReview').addEventListener('click',() => { renderChangesDialog(); $('changesDialog').showModal(); });
  $('changesClose').addEventListener('click',() => $('changesDialog').close()); $('changesUndoAll').addEventListener('click',() => { $('changesDialog').close(); if (state?.dcsRunning) backToTakeoff(); else resetToApplied(); });
  $('changesFiles').addEventListener('click',() => { $('changesDialog').close(); run('preview').catch(() => {}); });
  $('toastUndo').addEventListener('click',() => { const undo = toastUndo; toastUndo = null; $('toast').hidden = true; undo?.(); });
  $('askOk').addEventListener('click',() => $('askDialog').close('ok')); $('askCancel').addEventListener('click',() => $('askDialog').close(''));
  document.addEventListener('click',e => {
    const t = e.target.closest('button'); if (!t) return;
    if (t.dataset.putback && !busy) { const f = fieldOf(t.dataset.putback), base = launchBase(); putBack(f.path === 'flightDisplayMode' ? ['flightDisplayWidth','flightDisplayHeight','flightDisplayRefresh'] : [f.prop], base); }
    if (t.dataset.back && !busy) putBack(t.dataset.back.split(','), launchBase());
    if (t.dataset.openGroup && !busy) navigate(tabOf(t.dataset.openGroup), UI.sections.some(s => s.tabs.includes(t.dataset.openGroup)) ? undefined : 'group-'+t.dataset.openGroup);
    if (t.dataset.liveUndo) undoLive(t.dataset.liveUndo);
    if (t.dataset.liveKeep) { flightLog.entries = flightLog.entries.filter(x => x.id !== t.dataset.liveKeep); saveFlightLog(); renderFlightChanges(); }
    if ('keepFocus' in t.dataset && !busy) { keepLargeFocus(); return; }
    if ('troubleSeen' in t.dataset) { try { localStorage.setItem('flightTroubleSeen', flight?.flight?.start ?? ''); } catch { } renderTrouble(); renderNavigation(); }
  });
  document.addEventListener('keydown',e => {
    if (!e.ctrlKey || e.altKey || e.shiftKey || e.key.toLowerCase() !== 'z' || document.querySelector('dialog[open]:modal')) return;
    // Text being typed has its own Undo.
    const a = document.activeElement; if (a && (a.tagName === 'TEXTAREA' || a.tagName === 'INPUT' && /text|search/.test(a.type)) && !a.readOnly) return;
    e.preventDefault(); undoLast();
  });
  // In flight.
  $('liveTabs').innerHTML = Object.entries(LIVE_TABS).map(([id,[name]]) => `<button type="button" role="tab" id="liveTab-${id}" data-live-tab="${id}" aria-controls="liveRows">${name}</button>`).join('');
  $('liveTabs').addEventListener('click',e => { const b = e.target.closest('[data-live-tab]'); if (!b) return; liveTab = b.dataset.liveTab; renderLivePage(); updateControls(); });
  $('liveTabs').addEventListener('keydown',e => { const ids = liveTabs(), at = ids.indexOf(liveTab), next = {ArrowLeft:at-1,ArrowRight:at+1,Home:0,End:ids.length-1}[e.key]; if (next === undefined) return; e.preventDefault(); const b = $('liveTab-'+ids[(next+ids.length)%ids.length]); b.click(); b.focus(); });
  $('livePageToggle').addEventListener('change',e => { $('liveToggle').checked = e.target.checked; $('liveToggle').dispatchEvent(new Event('change',{bubbles:true})); });
  $('liveFind').addEventListener('click',openSearch); $('takeoffBack').addEventListener('click',backToTakeoff); $('liveKeysChange').addEventListener('click',() => navigate('keys')); $('liveLaunch').addEventListener('click',() => $('launch').click());
  // Presets.
  $('presetPutBack').addEventListener('click',() => { const opened = presetContents?.opened; if (!opened || busy) return; const before = {profile:clone(profile), dcs, options}; takeSettings(opened, `${state.presets.active} put back as opened.`, () => takeSettings(before)); renderPresetExtras(); });
  $('presetPick').addEventListener('change',e => { const name = e.target.dataset.compare; if (!name) return; const next = e.target.checked ? [...compareNames, name] : compareNames.filter(n => n !== name); if (next.length < 2) { e.target.checked = true; return; } compareNames = next; renderPresetExtras(); });
  // Search.
  $('searchOpen').addEventListener('click',openSearch); $('searchClose').addEventListener('click',() => $('searchDialog').close()); $('searchInput').addEventListener('input',renderSearch);
  $('searchResults').addEventListener('click',e => { const b = e.target.closest('[data-index]'); if (b) openResult(searchResults[Number(b.dataset.index)]); });
  $('searchDialog').addEventListener('keydown',e => {
    if (e.key === 'Enter' && document.activeElement === $('searchInput')) { e.preventDefault(); openResult(searchResults[0]); return; }
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return; e.preventDefault();
    const list = [$('searchInput'), ...$('searchResults').querySelectorAll('button')], at = list.indexOf(document.activeElement); list[Math.max(0, Math.min(list.length-1, at + (e.key === 'ArrowDown' ? 1 : -1)))].focus();
  });
  // Developer options: turned off, their settings go to the values every pilot has (VrProfile.ForPilots).
  $('developerToggle').addEventListener('change',e => { if (busy) return; profile.developerOptions = e.target.checked; if (!e.target.checked) Object.assign(profile, PILOT_VALUES, profile.boostPrefetch === 'Observe' ? {boostPrefetch:'Off'} : {}); showProfile(); change(); });
}
