'use strict';
/* The tour, updates and What's new, the Help cards and the notices. */
// ---- First-start tour -----------------------------------------------------------------------------------------------
const TOUR = [
  {title:'DCS Control', text:'It writes your settings into DCS, starts it and puts everything back when you want.'},
  {target:'#routeButton', title:'Headset', text:'Choose your headset, or Optimizations only for a monitor or any other headset.'},
  {target:'#featureList', title:'Features', text:'Switch a feature on or off. Its name opens its settings.'},
  {target:'#presetButton', title:'Settings', text:'Presets keep several setups. The number shows what changed since the last launch.'},
  {target:'#searchOpen', title:'Search', text:'Ctrl+K finds every setting, also by words like stutter or dark.'},
  {target:'#launch', title:'Launch DCS', text:'Start DCS here, so your settings are in the flight.'},
  {target:'#nav-help', title:'Help', text:'Checks, problem reports, updates and the way back to stock DCS.'}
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
  const target = f.element.hidden ? (f.page === 'quad' ? $('pimaxFovea') : $('group-'+f.group)) : f.element;
  for (let box = target.closest('details'); box; box = box.parentElement.closest('details')) box.open = true;
  // A folded list opens, so the found setting shows its programs.
  if (f.listSummary && f.input.hidden && !f.element.hidden) openList(f, true);
  target.scrollIntoView({block:'center'}); target.classList.remove('highlight'); void target.offsetWidth; target.classList.add('highlight');
  // A segmented choice takes focus on its selected option (the select under it is hidden).
  const focusTarget = f.segments ? f.segments.buttons.find(b => b.getAttribute('aria-checked') === 'true' && !b.disabled) || f.segments.buttons.find(b => !b.disabled) : f.picker ?? f.input;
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
  const sentence = `DCS goes back to stock and DCS Control restarts as ${r?.short || 'the version before'} with ${r?.fresh ? 'its default settings' : 'the settings you had then'}. Settings changed since stay with this version. Presets made since come back when you update again, unless a preset with the same name exists by then.`;
  text.textContent = rollbackError || (going && u.message) || rollbackDone || (!r ? '' : !r.available ? r.reason : rollbackArmed ? sentence : 'The previous version can be put back.');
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
    const r = await request('whatsNew',{startup, feature:UI.introduction?.id});
    if (!r.show) return false;
    if (r.introduce && !(profile?.desktop && UI.groups[UI.introduction.group].vr)) { openIntroduction(); return true; }
    $('whatsNewTitle').textContent = `What's new in DCS Control ${r.short}`;
    $('whatsNewNotes').replaceChildren(notesFragment(r.notes || 'This copy has no release notes. They are on the Releases page on GitHub.'));
    if (!$('whatsNewDialog').open) $('whatsNewDialog').showModal();
    return true;
  } catch (error) { if (!startup) showError(error); return false; }
}
/** The support note on Home, at most once a month (the app decides when), closed with one click. */
let supportPrompt = false;
async function showSupport() {
  try { if ((await request('support',{startup:true})).show) { supportPrompt = true; renderHomeSide(); } } catch {}
}
function renderSupportPrompt() { $('supportBanner').hidden = !supportPrompt; }
function closeSupportPrompt(off) { supportPrompt = false; renderSupportPrompt(); if (off) request('supportOff').catch(showError); }
// ---- Help's cards: what's new, the video and a tip ------------------------------------------------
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
    if (!['new','added','changed','fixed'].includes(section)) continue;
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
function renderHomeSide() {
  const hidden = hiddenCards(), close = (id, label) => `<button type="button" class="icon-button home-card-close" data-hide-card="${id}" aria-label="${label}" title="${label}">×</button>`;
  const card = (id, kicker, title, body, extra = '') => `<section class="home-card ${id}" id="homeCard-${id}" aria-label="${escape(title || kicker)}"${extra}>${close(id, id === 'support' ? 'Close' : 'Hide this card')}<small class="home-kicker">${escape(kicker)}</small>${title ? `<h3>${escape(title)}</h3>` : ''}${body}</section>`;
  const link = (key, text) => linkSet(key) ? `<button type="button" class="link-button" data-link="${key}">${text} ›</button>` : '';
  const cards = [];
  if (homeNews?.bullets.length && !hidden.has('news')) cards.push(card('news',`New in ${homeNews.short}`,"What's new",`<ul>${homeNews.bullets.map(b => `<li>${escape(b)}</li>`).join('')}</ul><div class="home-card-links"><button type="button" class="link-button" data-whats-new>Read more ›</button>${link('releases','All release notes')}</div>`));
  const v = homeLinks.video;
  if (v && linkSet('video') && !hidden.has('video')) cards.push(card('video','Video','',`<button type="button" class="home-video" data-link="video" title="Opens YouTube in your browser"><span class="home-thumb">${v.thumbnail ? `<img src="${escape(v.thumbnail)}" alt="">` : ''}${v.length ? `<i>${escape(v.length)}</i>` : ''}</span><b>${escape(v.title)}</b><small>YouTube · opens in your browser</small></button>`));
  const tips = (homeLinks.tips ?? []).map(t => tipText(t, profile)).filter(Boolean), tip = tips[homeTip % Math.max(1, tips.length)];
  if (tip && !hidden.has('tip')) cards.push(`<div class="home-tip" id="homeCard-tip"><b>Tip</b><span>${escape(tip)}</span>${close('tip','Hide tips')}</div>`);
  if (hidden.size) cards.push('<button type="button" class="link-button home-unhide" data-unhide-cards>Show hidden cards</button>');
  $('homeSide').innerHTML = cards.join('');
  renderSupportPrompt();
}
document.addEventListener('click', e => {
  const t = e.target;
  const hide = t.closest('[data-hide-card]'); if (hide) { const set = hiddenCards(); set.add(hide.dataset.hideCard); setHiddenCards(set); return; }
  if (t.closest('[data-unhide-cards]')) { setHiddenCards(new Set()); return; }
  if (t.closest('[data-whats-new]')) { showWhatsNew(false); return; }
  // The manual: the page's ? opens the section about it, the button on Help the cover.
  if (t.closest('#pageManual,[data-manual]')) { request('manual',{section:t.closest('#pageManual') ? UI.manual[page] ?? null : null}).catch(showError); return; }
  const link = t.closest('[data-link]'); if (link) { request('supportLink',{key:link.dataset.link}).catch(showError); return; }
});
/** The rail's Support: a small menu of the links that are set. */
function renderSupportMenu() {
  $('supportMenu').querySelectorAll('[data-link]').forEach(b => b.hidden = !linkSet(b.dataset.link));
  $('supportMenu').querySelector('hr').hidden = !['patreon','kofi'].some(linkSet) || !['youtube','github'].some(linkSet);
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
}
