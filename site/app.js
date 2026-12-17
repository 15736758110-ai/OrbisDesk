'use strict';
// OrbisDesk compatibility site. Reads compat.json (tools/build-compat-site.py). Report text is shown with
// textContent only. Verdict rules: docs/COMPATIBILITY_REPORTS.md, "Your version".
(function () {
  var REPO = 'https://github.com/jl-casella/OrbisDesk';
  var STR = {
    en: {
      title: 'OrbisDesk compatibility', art: 'Game art belongs to its publishers and creators; it is loaded from Steam and SteamGridDB.', yourVersion: 'Your version', latest: 'Latest: {v}', search: 'Search a game or .exe',
      intro: 'Games players reported on OrbisDesk, the settings they used, and the version they tested.',
      report: 'Report a game', how: 'How reports work',
      foot: 'Reports are accepted by maintainers from GitHub issues. Nothing here is a guarantee.',
      allStatus: 'All statuses', allSources: 'All sources', count: '{n} game(s)', empty: 'No games match.',
      emptyAll: 'No reports yet. Be the first to report a game.', loadError: 'The game list could not be loaded.',
      'works': 'Works', 'playable-issues': 'Playable with issues', 'menus-only': 'Menus only', 'does-not-start': "Doesn't start",
      steam: 'Steam', gog: 'GOG', epic: 'Epic', 'retail-disc': 'Retail disc', other: 'Other',
      tested: 'Tested on {v}', bits: '{b}-bit', dos: 'DOS', unknown: 'Unknown architecture',
      v_tested_yours: 'Tested on your version', v_works_since: 'Works since {v}', v_works_yours: 'Works on your version',
      v_update_to: 'Update to {v} or later', v_update_dev: 'Works on development build {v}; not in a release yet',
      dev: '{v} (development build)', v_update_only: 'Update to {v}; regression in {w}', v_dont_update: "Don't update: regression in {v}",
      v_regression: 'Regression in {v}; worked on {w}', v_not_working: 'No working version reported',
      v_no_report: 'No report for your version', v_not_retested: 'Not retested on {v}',
      settings: 'Settings from the newest working report', settingsAny: 'Settings from the newest report',
      history: 'History by version', exported: 'exported from OrbisDesk', typed: 'typed by hand',
      copy: 'Copy settings', copied: 'Copied', video: 'Gameplay video', reportThis: 'Report this game', issue: 'Issue #{n}',
      s_mode: 'Execution mode', s_steam: 'Steam launch mode', s_launch_exe: 'Steam launch executable', s_dll: 'DLL overrides',
      s_renderer: 'Renderer', s_fps: 'FPS limit', s_fg: 'Frame generation', s_stretch: 'Stretch', s_pad: 'Controller', s_layout: 'Controller layout Steam app id',
      s_swapsticks: 'Swap sticks', s_swapbuttons: 'Swap A/B and X/Y', s_rsmouse: 'Right stick mouse', s_cursor: 'Cursor',
      s_keys: 'Key mapping', s_seed: 'Registry seed (values never published)', on: 'on', off: 'off', none: 'none',
      ps4: 'PS4', 'ps4-slim': 'PS4 Slim', 'ps4-pro': 'PS4 Pro'
    },
    es: {
      title: 'Compatibilidad de OrbisDesk', art: 'Las portadas pertenecen a sus editoras y autores; se cargan desde Steam y SteamGridDB.', yourVersion: 'Tu versión', latest: 'Última: {v}', search: 'Buscar juego o .exe',
      intro: 'Juegos que los jugadores probaron en OrbisDesk, la configuración que usaron y la versión en que lo probaron.',
      report: 'Reportar un juego', how: 'Cómo funcionan los reportes',
      foot: 'Los reportes los aceptan los maintainers desde issues de GitHub. Nada de esto es una garantía.',
      allStatus: 'Todos los estados', allSources: 'Todas las fuentes', count: '{n} juego(s)', empty: 'Ningún juego coincide.',
      emptyAll: 'Todavía no hay reportes. Sé el primero en reportar un juego.', loadError: 'No se pudo cargar la lista de juegos.',
      'works': 'Funciona', 'playable-issues': 'Jugable con problemas', 'menus-only': 'Solo menús', 'does-not-start': 'No arranca',
      steam: 'Steam', gog: 'GOG', epic: 'Epic', 'retail-disc': 'Disco', other: 'Otra',
      tested: 'Probado en {v}', bits: '{b} bits', dos: 'DOS', unknown: 'Arquitectura desconocida',
      v_tested_yours: 'Probado en tu versión', v_works_since: 'Funciona desde {v}', v_works_yours: 'Funciona en tu versión',
      v_update_to: 'Actualizá a {v} o posterior', v_update_dev: 'Funciona en la build de desarrollo {v}; todavía no salió',
      dev: '{v} (build de desarrollo)', v_update_only: 'Actualizá a {v}; regresión en {w}', v_dont_update: 'No actualices: regresión en {v}',
      v_regression: 'Regresión en {v}; funcionaba en {w}', v_not_working: 'Ninguna versión reportada funciona',
      v_no_report: 'Sin reporte para tu versión', v_not_retested: 'No se volvió a probar en {v}',
      settings: 'Configuración del último reporte que funciona', settingsAny: 'Configuración del último reporte',
      history: 'Historial por versión', exported: 'exportado desde OrbisDesk', typed: 'cargado a mano',
      copy: 'Copiar configuración', copied: 'Copiado', video: 'Video de gameplay', reportThis: 'Reportar este juego', issue: 'Issue #{n}',
      s_mode: 'Modo de ejecución', s_steam: 'Modo de lanzamiento de Steam', s_launch_exe: 'Ejecutable de Steam',
      s_dll: 'DLL overrides', s_renderer: 'Renderer', s_fps: 'Límite de FPS', s_fg: 'Generación de cuadros',
      s_stretch: 'Estirar', s_pad: 'Control', s_layout: 'App id de Steam del layout del control', s_swapsticks: 'Intercambiar sticks', s_swapbuttons: 'Intercambiar A/B y X/Y',
      s_rsmouse: 'Mouse en stick derecho', s_cursor: 'Cursor', s_keys: 'Mapeo de teclas',
      s_seed: 'Registry seed (los valores nunca se publican)', on: 'sí', off: 'no', none: 'ninguno',
      ps4: 'PS4', 'ps4-slim': 'PS4 Slim', 'ps4-pro': 'PS4 Pro'
    }
  };
  var STATUS = ['works', 'playable-issues', 'menus-only', 'does-not-start'];
  var STATUS_CLASS = {'works': 'ok', 'playable-issues': 'warn', 'menus-only': 'warn', 'does-not-start': 'bad'};
  var VERDICT_CLASS = {tested_yours: 'ok', works_since: 'ok', works_yours: 'ok', update_to: 'info', update_dev: 'neutral', update_only: 'warn', dont_update: 'warn',
    regression: 'bad', not_working: 'bad', no_report: 'neutral'};
  var SOURCES = ['steam', 'gog', 'epic', 'retail-disc', 'other'];
  var data = null, lang = 'en', open = null;

  function store(key, value) {
    try { if (value === undefined) return window.localStorage.getItem(key); window.localStorage.setItem(key, value); }
    catch (e) { return null; }
    return null;
  }
  function t(key, args) {
    var s = (STR[lang] && STR[lang][key]) || STR.en[key] || key;
    Object.keys(args || {}).forEach(function (k) { s = s.split('{' + k + '}').join(String(args[k])); });
    return s;
  }
  function el(tag, cls, text) {
    var node = document.createElement(tag);
    if (cls) node.className = cls;
    if (text !== undefined) node.textContent = text;
    return node;
  }
  function vkey(v) { var p = String(v).split('.'); return parseInt(p[0], 10) * 100 + parseInt(p[1], 10); }
  function good(s) { return s === 'works' || s === 'playable-issues'; }
  function ver(r) { return r.orbisdesk.version; }

  // Reports are sorted oldest version first by the site build. Returns [verdict key, args].
  function verdict(reports, mine) {
    var my = vkey(mine), last = reports[reports.length - 1], i;
    function streakStart() {
      var start = null;
      for (i = reports.length - 1; i >= 0 && good(reports[i].status); i--) start = ver(reports[i]);
      return start;
    }
    function badStart() {
      var start = null;
      for (i = reports.length - 1; i >= 0 && !good(reports[i].status); i--) start = ver(reports[i]);
      return start;
    }
    var upTo = reports.filter(function (r) { return vkey(ver(r)) <= my; });
    var lastGoodBefore = function (limit) {
      var found = null;
      reports.forEach(function (r) { if (good(r.status) && vkey(ver(r)) < vkey(limit)) found = ver(r); });
      return found;
    };
    if (vkey(ver(last)) <= my) {
      if (good(last.status)) {
        return vkey(ver(last)) === my ? ['tested_yours', {}] : ['works_since', {v: streakStart()}];
      }
      var b = badStart(), w = lastGoodBefore(b);
      return w ? ['regression', {v: b, w: w}] : ['not_working', {}];
    }
    var mineReport = upTo.length ? upTo[upTo.length - 1] : null;
    if (mineReport && good(mineReport.status)) {
      return good(last.status) ? ['works_yours', {}] : ['dont_update', {v: badStart()}];
    }
    if (good(last.status)) {
      var from = vkey(streakStart()), target = null;
      (data && data.releases || []).forEach(function (r) { if (target === null && vkey(r) >= from && vkey(r) > my) target = r; });
      return target ? ['update_to', {v: target}] : ['update_dev', {v: streakStart()}];
    }
    var released = (data && data.releases) || [], fix = null;
    reports.forEach(function (r) {
      if (fix === null && good(r.status) && vkey(ver(r)) > my && released.indexOf(ver(r)) >= 0) fix = ver(r);
    });
    if (fix) return ['update_only', {v: fix, w: badStart()}];
    return mineReport ? ['not_working', {}] : ['no_report', {}];
  }

  // Only the 11-character id is reused, so a link never carries anything else from a report.
  function youtubeId(url) {
    var m = /^https:\/\/www\.youtube\.com\/watch\?v=([A-Za-z0-9_-]{11})$/.exec(url || '');
    return m ? m[1] : null;
  }
  function videoLink(id) {
    var a = el('a', 'video', t('video'));
    a.href = 'https://www.youtube.com/watch?v=' + id;
    a.target = '_blank';
    a.rel = 'noopener noreferrer nofollow';
    return a;
  }

  function chip(cls, text) { return el('span', 'chip ' + cls, text); }

  function settingsRows(r) {
    var o = r.overlay, rows = [[t('s_mode'), r.execution_mode]];
    if (r.steam) {
      rows.push([t('s_steam'), r.steam.launch_mode]);
      if (r.steam.launch_exe) rows.push([t('s_launch_exe'), r.steam.launch_exe]);
    }
    var dlls = Object.keys(r.dll_overrides || {}).map(function (k) { return k + '=' + r.dll_overrides[k]; });
    rows.push([t('s_dll'), dlls.length ? dlls.join('\n') : t('none')]);
    rows.push([t('s_renderer'), o.renderer], [t('s_fps'), o.fps_limit], [t('s_fg'), t(o.frame_gen ? 'on' : 'off')],
      [t('s_stretch'), t(o.stretch ? 'on' : 'off')], [t('s_pad'), o.controller]);
    if (o.steam_layout_app) rows.push([t('s_layout'), String(o.steam_layout_app)]);
    rows.push([t('s_swapsticks'), t(o.swap_sticks ? 'on' : 'off')], [t('s_swapbuttons'), t(o.swap_buttons ? 'on' : 'off')],
      [t('s_rsmouse'), t(o.right_stick_mouse ? 'on' : 'off')], [t('s_cursor'), o.cursor], [t('s_keys'), o.key_mapping]);
    if (r.registry_seed && r.registry_seed.length) {
      rows.push([t('s_seed'), r.registry_seed.map(function (e) { return e.section + ' "' + e.name + '"'; }).join('\n')]);
    }
    return rows;
  }

  function snippet(r) {
    var o = r.overlay, parts = ['odc1', 'exe=' + r.exe, 'bits=' + r.bits, 'mode=' + r.execution_mode];
    if (r.steam) parts.push('steam=' + r.steam.launch_mode);
    var dlls = Object.keys(r.dll_overrides || {}).map(function (k) { return k + ':' + r.dll_overrides[k]; });
    if (dlls.length) parts.push('dll=' + dlls.join('|'));
    parts.push('render=' + o.renderer, 'fps=' + o.fps_limit, 'fg=' + (o.frame_gen ? 1 : 0), 'stretch=' + (o.stretch ? 1 : 0),
      'pad=' + o.controller, 'cursor=' + o.cursor, 'swapsticks=' + (o.swap_sticks ? 1 : 0),
      'swapbuttons=' + (o.swap_buttons ? 1 : 0), 'rsmouse=' + (o.right_stick_mouse ? 1 : 0), 'keys=' + o.key_mapping);
    if (o.steam_layout_app) parts.push('lapp=' + o.steam_layout_app);
    return parts.join(';');
  }

  function detail(game) {
    var box = el('div', 'detail'), reports = game.reports, best = null;
    reports.forEach(function (r) { if (good(r.status)) best = r; });
    var shown = best || reports[reports.length - 1];
    box.appendChild(el('h3', '', t(best ? 'settings' : 'settingsAny') + ' (' + ver(shown) + ', ' +
      t(shown.exported ? 'exported' : 'typed') + ')'));
    var kv = el('div', 'kv');
    settingsRows(shown).forEach(function (row) {
      kv.appendChild(el('div', 'k', row[0]));
      var v = el('div');
      v.appendChild(el('code', '', row[1]));
      v.style.whiteSpace = 'pre-line';
      kv.appendChild(v);
    });
    box.appendChild(kv);
    box.appendChild(el('h3', '', t('history')));
    var hist = el('div', 'history');
    reports.slice().reverse().forEach(function (r) {
      var line = el('div');
      line.appendChild(el('code', '', ver(r) + (r.orbisdesk.release ? ' ' + r.orbisdesk.release : '')));
      line.appendChild(chip(STATUS_CLASS[r.status], t(r.status)));
      line.appendChild(el('span', 'note', r.comment || '—'));
      line.appendChild(el('span', 'sub', t(r.console.model) + ' · ' + r.console.firmware + ' · ' + r.date));
      var id = youtubeId(r.video);
      if (id) line.appendChild(videoLink(id));
      var a = el('a', '', t('issue', {n: r.source_issue}));
      a.href = REPO + '/issues/' + r.source_issue;
      line.appendChild(a);
      hist.appendChild(line);
    });
    box.appendChild(hist);
    var actions = el('div', 'actions');
    var copy = el('button', '', t('copy'));
    copy.type = 'button';
    copy.addEventListener('click', function () {
      var text = snippet(shown);
      if (navigator.clipboard) navigator.clipboard.writeText(text).then(function () { copy.textContent = t('copied'); });
    });
    actions.appendChild(copy);
    var rep = el('a', 'button', t('reportThis'));
    rep.href = REPO + '/issues/new?template=compat-report.yml&game=' + encodeURIComponent(game.game) +
      '&exe=' + encodeURIComponent(game.exe) + (game.steam_app_id ? '&steam_app_id=' + game.steam_app_id : '');
    actions.appendChild(rep);
    box.appendChild(actions);
    return box;
  }

  // The cover at a game's left: Steam's art resolved when the site was built (tools/compat_covers.py), portrait then
  // landscape, over the name's initials, which stay when there is no art or it does not load. Only Steam's own art
  // URLs for that app are used.
  var ART = 'https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/';
  function steamArt(url, app) {
    return typeof url === 'string' && /^[0-9]+$/.test(String(app)) && url.indexOf(ART + app + '/') === 0 &&
      url.indexOf('..') < 0;
  }
  // An image compat/covers.json names for a game Steam does not sell: the hosts and pattern of
  // tools/compat_covers.py IMAGE_URL.
  var IMAGE_URL = /^https:\/\/(?:cdn2\.steamgriddb\.com|shared\.akamai\.steamstatic\.com|cdn\.akamai\.steamstatic\.com|cdn\.cloudflare\.steamstatic\.com|steamcdn-a\.akamaihd\.net)\/[A-Za-z0-9\/_.-]+\.(?:jpe?g|png|webp)(?:\?t=[0-9]+)?$/i;
  function customArt(url) {
    return typeof url === 'string' && url.length <= 300 && url.indexOf('..') < 0 && IMAGE_URL.test(url);
  }
  function initials(name) {
    var words = String(name).replace(/[^A-Za-z0-9]+/g, ' ').trim().split(' ').filter(Boolean);
    return words.length ? (words[0][0] + (words[1] ? words[1][0] : '')).toUpperCase() : '?';
  }
  function coverTile(g) {
    var box = el('div', 'cover'), hue = 0, i;
    box.setAttribute('aria-hidden', 'true');
    for (i = 0; i < g.slug.length; i++) hue = (hue * 31 + g.slug.charCodeAt(i)) % 360;
    box.style.setProperty('--hue', String(hue));
    box.appendChild(el('span', 'initials', initials(g.game)));
    var c = g.cover, urls = [];
    if (c && c.url) { if (customArt(c.url)) urls.push(c.url); }
    else if (c) [c.portrait, c.landscape].forEach(function (u) { if (steamArt(u, c.app)) urls.push(u); });
    if (urls.length) {
      var img = document.createElement('img'), at = 0;
      img.alt = '';
      img.loading = 'lazy';
      img.decoding = 'async';
      img.referrerPolicy = 'no-referrer';
      img.addEventListener('error', function () {
        at++;
        if (at < urls.length) img.src = urls[at];
        else img.remove();
      });
      img.src = urls[0];
      box.appendChild(img);
    }
    return box;
  }

  function render() {
    var list = document.getElementById('list'), mine = document.getElementById('version').value;
    var q = document.getElementById('search').value.trim().toLowerCase();
    var st = document.getElementById('status').value, src = document.getElementById('source').value;
    list.textContent = '';
    if (!data) return;
    var shown = data.games.filter(function (g) {
      var last = g.reports[g.reports.length - 1];
      return (!q || g.game.toLowerCase().indexOf(q) >= 0 || g.exe.indexOf(q) >= 0 || String(g.steam_app_id || '') === q) &&
        (!st || last.status === st) && (!src || g.source === src);
    });
    document.getElementById('count').textContent = t('count', {n: shown.length});
    if (!shown.length) list.appendChild(el('p', 'empty', data.games.length ? t('empty') : t('emptyAll')));
    shown.forEach(function (g) {
      var last = g.reports[g.reports.length - 1], v = verdict(g.reports, mine);
      var row = el('button', 'row');
      row.type = 'button';
      row.setAttribute('aria-expanded', open === g.slug ? 'true' : 'false');
      row.appendChild(coverTile(g));
      var body = el('div', 'body');
      row.appendChild(body);
      var name = el('div', 'name');
      name.appendChild(el('strong', '', g.game));
      var bits = last.bits === '32' || last.bits === '64' ? t('bits', {b: last.bits}) : t(last.bits);
      name.appendChild(el('span', 'sub', g.exe + ' · ' + t(g.source) + (g.steam_app_id ? ' ' + g.steam_app_id : '') + ' · ' + bits));
      body.appendChild(name);
      body.appendChild(chip(STATUS_CLASS[last.status], t(last.status)));
      body.appendChild(chip('neutral', t('tested', {v: ver(last)})));
      body.appendChild(chip(VERDICT_CLASS[v[0]], t('v_' + v[0], v[1])));
      var withVideo = g.reports.slice().reverse().filter(function (r) { return youtubeId(r.video); })[0];
      if (withVideo) body.appendChild(chip('neutral', '▶ ' + t('video')));
      if (data.latest_version && vkey(ver(last)) < vkey(data.latest_version)) {
        body.appendChild(chip('neutral', t('v_not_retested', {v: data.latest_version})));
      }
      row.addEventListener('click', function () { open = open === g.slug ? null : g.slug; render(); });
      list.appendChild(row);
      if (open === g.slug) list.appendChild(detail(g));
    });
  }

  function fillSelect(id, values, allKey, current) {
    var sel = document.getElementById(id);
    sel.textContent = '';
    if (allKey) { var all = el('option', '', t(allKey)); all.value = ''; sel.appendChild(all); }
    values.forEach(function (v) {
      var label = allKey ? t(v) : (data && data.releases.indexOf(v) < 0 ? t('dev', {v: v}) : v);
      var o = el('option', '', label);
      o.value = v;
      sel.appendChild(o);
    });
    if (current !== null && values.indexOf(current) >= 0) sel.value = current;
  }

  function applyLanguage() {
    document.documentElement.lang = lang;
    document.title = t('title');
    Array.prototype.forEach.call(document.querySelectorAll('[data-t]'), function (n) { n.textContent = t(n.getAttribute('data-t')); });
    document.getElementById('search').placeholder = t('search');
    document.getElementById('lang').textContent = lang === 'en' ? 'ES' : 'EN';
    fillSelect('status', STATUS, 'allStatus', document.getElementById('status').value || null);
    fillSelect('source', SOURCES, 'allSources', document.getElementById('source').value || null);
    if (data) fillSelect('version', versions(), null, document.getElementById('version').value || null);
    var latest = document.getElementById('latest');
    latest.textContent = data && data.latest_version ? t('latest', {v: data.latest_version}) : '';
    latest.hidden = !(data && data.latest_version);
    render();
  }

  function versions() {
    var seen = {};
    (data.releases || []).forEach(function (v) { seen[v] = true; });
    data.games.forEach(function (g) { g.reports.forEach(function (r) { seen[ver(r)] = true; }); });
    return Object.keys(seen).sort(function (a, b) { return vkey(b) - vkey(a); });
  }

  lang = store('compat.lang') || ((navigator.language || '').toLowerCase().indexOf('es') === 0 ? 'es' : 'en');
  if (!STR[lang]) lang = 'en';
  document.getElementById('lang').addEventListener('click', function () {
    lang = lang === 'en' ? 'es' : 'en';
    store('compat.lang', lang);
    applyLanguage();
  });
  ['search', 'status', 'source'].forEach(function (id) {
    document.getElementById(id).addEventListener(id === 'search' ? 'input' : 'change', render);
  });
  document.getElementById('version').addEventListener('change', function () {
    store('compat.version', document.getElementById('version').value);
    render();
  });
  applyLanguage();
  fetch('compat.json', {cache: 'no-cache'}).then(function (r) {
    if (!r.ok) throw new Error(r.status);
    return r.json();
  }).then(function (json) {
    data = json;
    var list = versions();
    var saved = store('compat.version');
    fillSelect('version', list, null, saved && list.indexOf(saved) >= 0 ? saved : (data.latest_version || list[0] || null));
    applyLanguage();
  }).catch(function () {
    var list = document.getElementById('list');
    list.textContent = '';
    list.appendChild(el('p', 'empty', t('loadError')));
  });
  window.OrbisCompat = {verdict: verdict};
})();
