'use strict';
// Sentinel Tab5 remote control: sign in, the Tab5's state, its apps, settings and logs. API v1
// (docs/web-control.md). The launcher answers it, and so does an app that serves web control
// (sapp_remote): then the status names the app, and only Start and Return to Sentinel apply.
// The launcher pushes its state over a WebSocket (/api/v1/events); the page asks every 3 s while
// that is not open, and always while an app runs.
const $ = id => document.getElementById(id);
let csrf = '', apps = [], timer = 0, misses = 0, mySeq = 0, myWhat = '', mode = '';
let ws = null, wsTimer = 0, wsTries = 0, lastOk = Date.now(), netsFor = null;

async function call(path, opts = {}) {
  const o = {method: opts.method || 'GET', headers: {}, credentials: 'same-origin', cache: 'no-store'};
  if (opts.file !== undefined) {
    o.headers['Content-Type'] = 'application/octet-stream';
    o.body = opts.file;
  } else if (opts.body !== undefined) {
    o.headers['Content-Type'] = 'application/json';
    o.body = JSON.stringify(opts.body);
  }
  if (o.method !== 'GET' && csrf) o.headers['X-CSRF-Token'] = csrf;
  // A Tab5 that is gone answers nothing at all: without a limit the page would wait for minutes.
  if (opts.file === undefined && o.method === 'GET' && AbortSignal.timeout) o.signal = AbortSignal.timeout(6000);
  const r = await fetch(path, o);
  let j = {};
  try { j = await r.json(); } catch (e) { /* not JSON */ }
  return {ok: r.ok, status: r.status, j};
}

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

function msg(t) { $('msg').textContent = t || ''; }

function note(t) {
  $('note').textContent = t || '';
  $('note').hidden = !t;
}

function show(signedIn) {
  $('signin').hidden = signedIn;
  $('dash').hidden = !signedIn;
  $('out').hidden = !signedIn;
  clearInterval(timer);
  timer = 0;
  unlive();
  if (signedIn) {
    mode = '';
    refresh(true);
    poll();
  } else {
    csrf = '';
    gone(false);
    netsFor = null;
    $('pw').focus();
  }
}

function poll() {
  if (!timer) timer = setInterval(refresh, 3000);
}

// The launcher's state as it changes, and at least every 10 s. Closed (a restart, an app, a
// session ended): ask every 3 s again, and open it again later.
function live() {
  wsTimer = 0;
  if (ws || mode !== 'launcher' || $('dash').hidden) return;
  let s;
  try {
    s = new WebSocket(`wss://${location.host}/api/v1/events`);
  } catch (e) {
    return;
  }
  ws = s;
  s.last = Date.now();
  s.onopen = () => {
    s.opened = Date.now();
    s.dog = setInterval(() => { if (Date.now() - s.last > 15000) { misses++; lost(s); } }, 2000);
  };
  s.onmessage = e => {
    s.last = Date.now();
    if (s.last - s.opened > 30000) wsTries = 0;   // it lasted: the next one opens again soon
    clearInterval(timer);       // pushed now: no need to ask
    timer = 0;
    let m;
    try { m = JSON.parse(e.data); } catch (x) { return; }
    if (m.status) gotStatus(m.status, false);
  };
  s.onclose = () => lost(s);
}

function lost(s) {
  if (ws !== s) return;
  ws = null;
  clearInterval(s.dog);
  s.onclose = null;
  try { s.close(); } catch (e) { /* closed already */ }
  if ($('dash').hidden) return;
  poll();
  refresh();                    // a session that ended signs the page out
  wsTimer = setTimeout(live, Math.min(30000, 2000 * 2 ** wsTries++));
}

function unlive() {
  clearTimeout(wsTimer);
  wsTimer = 0;
  wsTries = 0;
  const s = ws;
  ws = null;
  if (s) {
    clearInterval(s.dog);
    s.onclose = null;
    try { s.close(); } catch (e) { /* closed already */ }
  }
}

function signedOut() {
  show(false);
  msg('Signed out. Sign in again.');
}

function ago(t) {
  if (!t) return 'never';
  const s = Math.max(0, Date.now() / 1000 - t);
  if (s < 90) return 'just now';
  if (s < 5400) return Math.round(s / 60) + ' min ago';
  if (s < 129600) return Math.round(s / 3600) + ' h ago';
  return Math.round(s / 86400) + ' days ago';
}

function size(b) {
  return b >= 1048576 ? (b / 1048576).toFixed(1) + ' MB' : Math.round(b / 1024) + ' KB';
}

// The state as label and value rows, and a button in a last row. Rebuilt only when the rows
// change, so that a button stays clickable while the values change twice a second.
function setRows(rows, button) {
  const dl = $('st'), key = rows.map(r => r[0]).join('|') + (button ? '|+' : '');
  if (dl.dataset.k !== key) {
    dl.dataset.k = key;
    dl.replaceChildren(...rows.flatMap(([k]) => [el('dt', '', k), el('dd')]));
    if (button) {
      const dd = el('dd');
      dd.append(button);
      dl.append(el('dt'), dd);
    }
  }
  const dds = dl.querySelectorAll('dd');
  rows.forEach(([, v], i) => { if (dds[i].textContent !== v) dds[i].textContent = v; });
}

const cancelBtn = el('button', 'ghost', 'Cancel');
cancelBtn.addEventListener('click', () => post('/api/v1/job/cancel', {}, 'Cancelling.'));

// An app's status: what runs, and the way back.
function renderApp(s) {
  const a = s.app, w = s.wifi || {}, r = s.remote || {};
  setRows([['Running', `${a.name}${a.version ? ' ' + a.version : ''}, up ${Math.floor((a.uptime_s || 0) / 60)} min`],
           ['Wi-Fi', w.ip || 'not connected'], ['Remote', `${r.sessions || 0} signed in`]]);
  $('pages').hidden = !a.pages;
  $('pages').textContent = `${a.name}'s own pages`;
}

function renderStatus(s) {
  if (s.app) return renderApp(s);
  const rows = [];
  const l = s.launcher || {};
  rows.push(['Launcher', `${l.version || '?'}, up ${Math.floor((l.uptime_s || 0) / 60)} min`]);
  const p = s.power || {};
  rows.push(['Power', p.battery ? `${p.percent}% (${(p.mv / 1000).toFixed(2)} V)${p.charging ? ', charging' : ''}` :
                                  'External power']);
  const w = s.wifi || {};
  rows.push(['Wi-Fi', w.state === 'connected' ? `${w.ssid}, ${w.ip}, ${w.rssi} dBm` : w.state]);
  const t = s.tailnet || {};
  rows.push(['Tailnet', t.state === 'connected' ? `${t.name}, ${t.ip}` : t.state.replace(/_/g, ' ')]);
  const sd = s.sd || {};
  rows.push(['SD card', sd.mounted ? `${Math.round(sd.size_mb / 1024)} GB card` : 'none']);
  const j = s.job || {};
  let cancel = null;
  if (j.state === 'running') {
    const pct = j.total ? ` ${Math.round(100 * j.done / j.total)}%` : '';
    rows.push(['Working', `${j.stage || j.type}${pct}`]);
    if (j.question) {
      rows.push(['On the Tab5', `${j.question_title}: ${j.question_text} (answer it on the Tab5)`]);
    } else {
      cancel = cancelBtn;
    }
  } else if (j.state === 'failed') {
    rows.push(['Last job', `${j.type}: ${j.message}`]);
  }
  const rj = s.remote_job;
  if (mySeq && rj && rj.seq === mySeq && rj.done) {
    note(rj.ok ? `${myWhat}: done.${rj.message ? ' ' + rj.message : ''}` : `${myWhat}: ${rj.message || 'it did not work.'}`);
    mySeq = 0;
    loadApps();
  }
  const r = s.remote || {};
  rows.push(['Remote', `${r.sessions || 0} signed in`]);
  setRows(rows, cancel);
}

function renderApps() {
  const q = $('q').value.trim().toLowerCase();
  const ul = $('apps');
  ul.replaceChildren();
  const list = apps.filter(a => !q || a.name.toLowerCase().includes(q))
                   .sort((a, b) => a.name.localeCompare(b.name) || (b.last_run - a.last_run));
  for (const a of list) {
    const li = el('li');
    const t = el('div', 't');
    const n = el('div', 'n', a.name);
    if (a.on_flash) n.append(el('span', 'tag', 'on the Tab5'));
    if (!a.on_flash && a.in_library) n.append(el('span', 'tag', 'library'));
    if (a.update) n.append(el('span', 'tag up', 'update ' + a.update));
    if (a.kept) n.append(el('span', 'tag', 'kept ' + a.kept));
    t.append(n);
    const v = [a.version, a.on_flash ? size(a.flash_bytes) : size(a.file_bytes), 'last started ' + ago(a.last_run)];
    t.append(el('div', 'v', v.filter(Boolean).join(' · ')));
    if (a.summary) t.append(el('div', 'v', a.summary));
    const bs = el('div', 'b');
    const b = el('button', a.on_flash ? 'primary' : 'ghost', 'Start');
    b.addEventListener('click', () => start(a, b));
    bs.append(b);
    li.append(t, bs);
    ul.append(li);
    if (mode === 'app') continue;       // an app can start another; the rest waits for Sentinel
    const lib = libOk;
    const act = (label, action, ask, what) => {
      const x = el('button', 'ghost', label);
      x.addEventListener('click', () => {
        if (ask && !confirm(ask)) return;
        post('/api/v1/apps/action', {action, key: a.key, id: a.id}, `${what} ${a.name}.`, `${what} ${a.name}`);
      });
      bs.append(x);
    };
    if (!a.on_flash && lib) act('Install', 'install', '', 'Installing');
    if (a.update) act('Update', 'update', `Update ${a.name} to ${a.update}? Its settings and data are kept.`, 'Updating');
    if (a.kept) act('Roll back', 'rollback', `${a.name} starts with the build it had before (${a.kept}) next time. ` +
                    'An older build may not read newer settings. Switch?', 'Switching');
    if (a.on_flash && lib) act('To library', 'move-off', `Move ${a.name} to the library on the SD card, with its ` +
                               'settings and data? Starting it puts it back.', 'Moving');
    act(a.in_library ? 'Delete' : 'Remove', 'delete', a.in_library ?
        `Delete ${a.name}${a.on_flash ? ' from the Tab5 and' : ''} from the library, with its settings and data?` :
        `Remove ${a.name} and its data from the Tab5?`, a.in_library ? 'Deleting' : 'Removing');
  }
  if (!list.length) {
    ul.append(el('li', 'muted', q ? 'No app matches.' : mode === 'app' && !apps.length ?
                 'Return to Sentinel to see the apps.' : 'No apps yet.'));
  }
}

let libOk = false;

async function loadApps() {
  const r = await call('/api/v1/apps');
  if (r.status === 401) return signedOut();
  if (!r.ok) return;
  apps = r.j.apps || [];
  libOk = !!r.j.library;
  $('lib').textContent = r.j.library ? '' : 'No SD card: only the apps on the Tab5 are listed.';
  renderApps();
}

async function refresh(withApps) {
  try {
    const r = await call('/api/v1/status');
    if (r.status === 401) return signedOut();
    if (!r.ok) throw new Error(r.status);
    await gotStatus(r.j, withApps === true);
  } catch (e) {
    misses++;
    gone(misses > 1);
  }
}

// What the page shows is old: say so, and since when.
function gone(yes) {
  document.body.classList.toggle('old', yes);
  $('gone').hidden = !yes;
  if (yes) {
    $('gone').textContent = `The Tab5 doesn't answer. What you see is from ${new Date(lastOk).toLocaleTimeString()}. Trying again...`;
  }
}

// A status, asked for or pushed.
async function gotStatus(s, withApps) {
  if ($('dash').hidden) return;
  if (misses > 1) {             // back after a restart or an app: the notes are old, the list may be too
    note('');
    withApps = true;
    netsFor = null;
  }
  misses = 0;
  lastOk = Date.now();
  gone(false);
  const m = s.app ? 'app' : 'launcher';
  if (m !== mode) {
    if (mode) note('');         // what it said was about the other one
    mode = m;
    document.body.classList.toggle('in-app', m === 'app');
    if (m === 'launcher') {
      loadSettings();
      withApps = true;
    } else {
      $('lib').textContent = '';
      renderApps();
    }
  }
  renderStatus(s);
  if (mode === 'launcher' && !ws && !wsTimer) live();
  const w = s.wifi || {};
  const nets = `${w.state} ${w.ssid} ${w.ip} ${Math.floor(Date.now() / 30000)}`;      // it can change on the Tab5 too
  if (mode === 'launcher' && netsFor !== nets) {
    netsFor = nets;
    loadNets();
  }
  if (withApps && mode === 'launcher') await loadApps();
}

// The saved networks. An older launcher has no address in its answer: then the page offers none.
async function loadNets() {
  let r;
  try {
    r = await call('/api/v1/wifi');
  } catch (e) {
    netsFor = null;             // with the next status again
    return;
  }
  if (!r.ok) {
    $('wn').textContent = r.status === 404 ? '' : (r.j.error || 'No list of networks.');
    return;
  }
  const nets = r.j.networks || [];
  $('wn').textContent = nets.length ? `${nets.length} of ${r.j.max} saved, the one used last first.` : 'No saved network.';
  $('nets').replaceChildren(...nets.map(n => {
    const li = el('li'), t = el('div', 't'), nm = el('div', 'n', n.ssid), bs = el('div', 'b');
    if (n.connected) nm.append(el('span', 'tag', 'connected'));
    t.append(nm);
    if ('ip' in n) t.append(el('div', 'v', n.ip ? `Fixed address ${n.ip}` : 'Automatic address'));
    if (n.note) t.append(el('div', 'v', n.note));
    if ('ip' in n) {
      const a = el('button', 'ghost', 'Address');
      a.addEventListener('click', () => netAddress(n));
      bs.append(a);
    }
    const f = el('button', 'ghost', 'Forget');
    f.addEventListener('click', () => netForget(n));
    bs.append(f);
    li.append(t, bs);
    return li;
  }));
}

async function netSend(path, body, done) {
  try {
    const r = await call(path, {method: 'POST', body});
    if (r.status === 401) return signedOut();
    note(r.ok ? done : (r.j.error || 'Not done.'));
  } catch (e) {
    note('The Tab5 did not answer.');
  }
  setTimeout(loadNets, 1500);
}

function netForget(n) {
  const q = n.connected ? 'The Tab5 is on it now: this page loses the Tab5 until it is on another network you can reach.\n\n' : '';
  if (confirm(`${q}Forget ${n.ssid}? The Tab5 and its apps no longer join it.`)) {
    netSend('/api/v1/wifi/forget', {ssid: n.ssid}, `${n.ssid} is forgotten.`);
  }
}

function netAddress(n) {
  const v = prompt(`Fixed address for ${n.ssid}: address/mask gateway DNS DNS, such as\n192.168.1.50/24 192.168.1.1 1.1.1.1\n\n` +
                   'Leave it empty for an automatic address.' +
                   (n.connected ? ' The Tab5 connects again, and this page is then at the new address. If its gateway does not ' +
                    'answer, the Tab5 uses an automatic address after a minute.' : ''), n.ip || '');
  if (v !== null && v.trim() !== (n.ip || '')) {
    netSend('/api/v1/wifi/address', {ssid: n.ssid, ip: v.trim()}, v.trim() ? 'Fixed address saved.' : 'Automatic address saved.');
  }
}

// Return or start. An app that would lose something by it answers 409 with what that is and "confirm": ask here, then
// send it again with a yes. null: the answer was no.
async function leave(path, body, question) {
  const r = await call(path, {method: 'POST', body});
  if (r.status !== 409 || !r.j.confirm) return r;
  if (!confirm(`${r.j.error}\n\n${question}`)) return null;
  return call(path, {method: 'POST', body: {...body, confirm: true}});
}

async function start(a, b) {
  b.disabled = true;
  try {
    const r = await leave('/api/v1/apps/start', {key: a.key, id: a.id, name: a.name}, `Start ${a.name} anyway?`);
    if (!r) return;
    if (r.status === 401) return signedOut();
    if (!r.ok) return note(r.j.error || 'It did not start.');
    if (mode === 'app') return note(`Starting ${a.name} through Sentinel. This page answers again when it is up.`);
    note(r.j.from_library ?
      `Putting ${a.name} on the Tab5 from the library, then starting it. Questions, if any, are asked on the Tab5.` :
      `Starting ${a.name}. The Tab5 restarts into it; this page answers again when the Tab5 is back in Sentinel.`);
  } catch (e) {
    note('The Tab5 did not answer.');
  } finally {
    b.disabled = false;
  }
}

// A write: a job answers 202 with its number, and its end shows up in the status.
async function post(path, body, started, what) {
  try {
    const r = await call(path, {method: 'POST', body});
    if (r.status === 401) return signedOut();
    if (!r.ok) return note(r.j.error || 'Not done.');
    if (r.j.seq) {
      mySeq = r.j.seq;
      myWhat = what || started;
    }
    note(started + (r.j.seq ? ' The Tab5 shows its progress, and asks there if it has a question.' : ''));
    refresh();
  } catch (e) {
    note('The Tab5 did not answer.');
  }
}

$('check').addEventListener('click', () =>
  post('/api/v1/apps/action', {action: 'check'}, 'Looking for newer releases.', 'Checking for updates'));

$('up').addEventListener('click', async () => {
  const f = $('file').files[0];
  if (!f) return note('Choose an app image (.bin) first.');
  $('up').disabled = true;
  note(`Sending ${f.name} (${size(f.size)})...`);
  try {
    const r = await call('/api/v1/upload?name=' + encodeURIComponent(f.name), {method: 'POST', file: f});
    if (r.status === 401) return signedOut();
    if (!r.ok) return note(r.j.error || 'Not sent.');
    mySeq = r.j.seq;
    myWhat = `Adding ${f.name}`;
    note(`${f.name} arrived. The Tab5 adds it to the library; Start installs it.`);
    $('file').value = '';
  } catch (e) {
    note('The Tab5 did not answer.');
  } finally {
    $('up').disabled = false;
  }
});

// Settings: the values the Tab5's Settings page offers.
function fill(sel, list, label) {
  sel.replaceChildren(...list.map(v => { const o = el('option', '', label(v)); o.value = v; return o; }));
}
// The time zones: cities by region, as the Tab5 lists them, then whole hours without daylight saving.
function fillZones(zones) {
  const group = (label, opts) => { const g = el('optgroup'); g.label = label; g.append(...opts); return g; };
  const opt = (v, t) => { const o = el('option', '', t); o.value = v; return o; };
  const by = {};
  for (const [name, off] of zones) {
    const [region, ...city] = name.split('/');
    (by[region] ||= []).push(opt(name, `${city.pop().replaceAll('_', ' ')} (${off})`));
  }
  $('s_tz').replaceChildren(...Object.keys(by).map(r => group(r, by[r])),
    group('Always the same', Array.from({length: 27}, (_, i) => opt(String(i - 12), i === 12 ? 'UTC' : 'UTC' + (i < 12 ? '' : '+') + (i - 12)))));
}
fill($('s_dim'), [30, 60, 120, 300, 600, 0], v => v ? (v < 60 ? v + ' s' : v / 60 + ' min') : 'Never');
fill($('s_off'), [0, 30, 60, 300, 600], v => v ? (v < 60 ? v + ' s' : v / 60 + ' min') : 'Never');

async function loadSettings() {
  try {
    const r = await call('/api/v1/settings');
    if (!r.ok) return;
    $('s_br').value = r.j.brightness;
    if (!$('s_tz').children.length) {
      const z = await call('/api/v1/time/zones');
      fillZones(z.ok ? z.j.zones : []);
    }
    gotTime(r.j);
    $('s_dim').value = r.j.dim_s;
    $('s_off').value = r.j.off_s;
  } catch (e) { /* the next sign-in loads them */ }
}

function gotTime(j) {
  $('s_tz').value = j.time_zone;
  $('s_tzn').textContent = j.time_zone_note || '';
  $('s_ntp').value = j.ntp_server;
  $('s_ntp').placeholder = j.ntp_default;
  $('s_ntpn').textContent = j.ntp_note || '';
}

$('s_test').addEventListener('click', () =>
  post('/api/v1/time/test', {}, 'Asking the saved time server.', 'Time server'));

$('set').addEventListener('submit', async e => {
  e.preventDefault();
  const body = {brightness: +$('s_br').value, time_zone: $('s_tz').value, ntp_server: $('s_ntp').value.trim(), dim_s: +$('s_dim').value,
                off_s: +$('s_off').value};
  try {
    const r = await call('/api/v1/settings', {method: 'POST', body});
    if (r.status === 401) return signedOut();
    note(r.ok ? 'Settings saved.' : (r.j.error || 'Not saved.'));
    if (r.ok) gotTime(r.j);
  } catch (e) {
    note('The Tab5 did not answer.');
  }
});

async function showLog(name) {
  try {
    const r = await fetch('/api/v1/log?name=' + name, {credentials: 'same-origin', cache: 'no-store'});
    if (r.status === 401) return signedOut();
    const t = await r.text();
    let text = t;
    if (!r.ok) { try { text = JSON.parse(t).error; } catch (e) { /* as it came */ } }
    $('log').textContent = text || '(empty)';
    $('log').hidden = false;
    $('log').scrollTop = $('log').scrollHeight;
  } catch (e) {
    note('The Tab5 did not answer.');
  }
}
$('log_l').addEventListener('click', () => showLog('launcher'));
$('log_r').addEventListener('click', () => showLog('remote'));
// The launcher's problem report (its v0.1.44 and later): shown, to be read, and saved as a file. The Tab5 sends it nowhere.
$('log_p').addEventListener('click', async () => {
  $('log_p').disabled = true;
  try {
    const r = await fetch('/api/v1/report', {credentials: 'same-origin', cache: 'no-store'});
    if (r.status === 401) return signedOut();
    const t = await r.text();
    if (!r.ok) {
      let why = 'No report.';
      try { why = JSON.parse(t).error; } catch (e) { /* as it is */ }
      return note(why);
    }
    $('log').textContent = t;
    $('log').hidden = false;
    $('log').scrollTop = 0;
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([t], {type: 'text/plain'}));
    a.download = 'sentinel-report.txt';
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 10000);
    note('Saved by your browser. Read it before you pass it on.');
  } catch (e) {
    note('The Tab5 did not answer.');
  } finally {
    $('log_p').disabled = false;
  }
});

$('f').addEventListener('submit', async e => {
  e.preventDefault();
  msg('Signing in...');
  try {
    const r = await call('/api/v1/login', {method: 'POST', body: {password: $('pw').value}});
    $('pw').value = '';
    if (r.ok) {
      csrf = r.j.csrf;
      msg('');
      show(true);
    } else {
      msg((r.j.error || 'Not signed in.') + (r.j.wait_s ? ` Try again in ${r.j.wait_s} s.` : ''));
    }
  } catch (e) {
    msg('The Tab5 did not answer.');
  }
});

$('out').addEventListener('click', async () => {
  try { await call('/api/v1/logout', {method: 'POST'}); } catch (e) { /* signed out here anyway */ }
  show(false);
  msg('Signed out.');
});

$('restart').addEventListener('click', async () => {
  if (!confirm('Restart the Tab5? It comes back in Sentinel in about half a minute.')) return;
  try {
    const r = await call('/api/v1/restart', {method: 'POST'});
    note(r.ok ? 'Restarting. This page answers again when the Tab5 is back.' : (r.j.error || 'It did not restart.'));
  } catch (e) {
    note('The Tab5 did not answer.');
  }
});

$('ret').addEventListener('click', async () => {
  try {
    const r = await leave('/api/v1/return', {}, 'Return to Sentinel anyway?');
    if (!r) return;
    if (r.status === 401) return signedOut();
    note(r.ok ? 'Returning to Sentinel. This page answers again when it is back.' : (r.j.error || 'Not done.'));
  } catch (e) {
    note('The Tab5 did not answer.');
  }
});

$('q').addEventListener('input', renderApps);

(async () => {
  try {
    const r = await call('/api/v1/session');
    if (r.ok) {
      csrf = r.j.csrf;
      show(true);
      return;
    }
  } catch (e) { /* not answering: sign-in shows */ }
  show(false);
})();
