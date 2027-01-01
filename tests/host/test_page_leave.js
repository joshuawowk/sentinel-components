// The control page (sapp_remote/page/app.js) when an app wants a yes before a return or a start: what it asks, and what it
// sends. Run: node test_page_leave.js <app.js>. The page's own code, over a document of empty elements.
'use strict';
const fs = require('fs'), vm = require('vm'), assert = require('assert');

const els = {}, asked = [], sent = [];
let refuse = '';     // the app's no, with or without "confirm" (sapp_remote_set_refuse())
let yes = false, busy = 'A series is running.', confirms = true;
const make = () => {
  const e = {on: {}, dataset: {}, hidden: false, value: '', kids: [], textContent: '', classList: {toggle() {}},
    addEventListener(n, f) { e.on[n] = f; }, append(...k) { e.kids.push(...k); }, replaceChildren(...k) { e.kids = k; },
    querySelectorAll: () => [], focus() {}};
  return e;
};
const $ = id => els[id] ||= make();
const ctx = vm.createContext({
  document: {getElementById: $, createElement: make, body: make()},
  location: {host: 'tab5'}, setInterval: () => 0, clearInterval() {}, setTimeout: () => 0, clearTimeout() {}, console, AbortSignal,
  confirm: t => { asked.push(t); return yes; },
  fetch: async (path, o) => {
    const body = o.body && JSON.parse(o.body);
    if (o.method === 'POST') sent.push([path, body]);
    let status = 401, j = {};
    if (o.method === 'POST') {
      const said = !!(body && body.confirm);
      const no = refuse && (said || refuse !== 'later') || busy && !said;
      status = no ? 409 : 202;
      const plain = refuse && (said || refuse !== 'later');
      j = plain ? {error: 'Armed.'} : no ? {error: busy, ...(confirms ? {confirm: true} : {})} : {};
    }
    return {ok: status < 300, status, json: async () => j};
  },
});
vm.runInContext(fs.readFileSync(process.argv[2], 'utf8') + '\nthis.t = {start, setMode: m => { mode = m; }};', ctx);

async function press(what) {
  asked.length = sent.length = 0;
  $('note').textContent = '';
  if (what === 'return') await $('ret').on.click();
  else await ctx.t.start({key: 'k', id: 7, name: 'Files'}, make());
  return $('note').textContent;
}

(async () => {
  ctx.t.setMode('app');
  // No: asked once with the app's words, sent once, nothing said.
  assert.equal(await press('return'), '');
  assert.deepEqual([...asked], ['A series is running.\n\nReturn to Sentinel anyway?']);
  assert.equal(sent.length, 1);
  // Yes: sent again with "confirm".
  yes = true;
  assert.match(await press('return'), /^Returning to Sentinel/);
  assert.deepEqual(sent.map(s => s[1]), [{}, {confirm: true}]);
  assert.match(await press('start'), /^Starting Files/);
  assert.deepEqual([...asked], ['A series is running.\n\nStart Files anyway?']);
  assert.deepEqual(sent.map(s => s[1]), [{key: 'k', id: 7, name: 'Files'}, {key: 'k', id: 7, name: 'Files', confirm: true}]);
  // Another 409 ("already leaving", or the launcher's) is only shown.
  confirms = false;
  assert.equal(await press('return'), busy);
  assert.equal(asked.length + sent.length, 1);
  // Refused: the sentence, no question, nothing sent again.
  refuse = 'now';
  confirms = true;
  for (const what of ['return', 'start']) {
    assert.equal(await press(what), 'Armed.');
    assert.equal(asked.length, 0);
    assert.equal(sent.length, 1);
  }
  // Asked, and refused at the yes: asked once, then only the sentence.
  refuse = 'later';
  for (const what of ['return', 'start']) {
    assert.equal(await press(what), 'Armed.');
    assert.equal(asked.length, 1);
    assert.equal(sent.length, 2);
  }
  refuse = '';
  // Nothing to lose: no question.
  busy = '';
  assert.match(await press('return'), /^Returning to Sentinel/);
  assert.equal(asked.length, 0);
  console.log('page: ok');
})().catch(e => { console.error(e); process.exit(1); });
