// The control page's list of Wi-Fi networks, and what it says when the Tab5 is gone (sapp_remote/page/app.js).
// Run: node test_page_nets.js <app.js>. The page's own code, over a document of empty elements.
'use strict';
const fs = require('fs'), vm = require('vm'), assert = require('assert');

const els = {}, sent = [], asked = [];
let refuse = '', signal = true;
let answer = '', yes = true, up = true, api = {networks: [], max: 8};
const make = tag => {
  const e = {tag, on: {}, dataset: {}, hidden: false, value: '', kids: [], textContent: '', classes: new Set(),
    classList: {toggle(c, on) { e.classes[on ? 'add' : 'delete'](c); }}, addEventListener(n, f) { e.on[n] = f; },
    get children() { return e.kids; }, append(...k) { e.kids.push(...k); }, replaceChildren(...k) { e.kids = k; }, querySelectorAll: t => e.kids.filter(k => k.tag === t), focus() {}};
  return e;
};
const $ = id => els[id] ||= make(id);
const body = make('body');
const text = e => e.textContent + e.kids.map(text).join('|');
const ctx = vm.createContext({
  document: {getElementById: $, createElement: make, body},
  location: {host: 'tab5'}, setInterval: () => 0, clearInterval() {}, setTimeout: () => 0, clearTimeout() {}, console, get AbortSignal() { return signal ? AbortSignal : {}; },
  WebSocket: class { close() {} },
  confirm: t => { asked.push(t); return yes; }, prompt: (t, v) => { asked.push(t); return answer === undefined ? v : answer; },
  fetch: async (path, o) => {
    if (!up) throw new Error('gone');
    const b = o.body && JSON.parse(o.body);
    if (o.method === 'POST') { sent.push([path, b]); if (refuse) return {ok: false, status: 400, json: async () => ({error: refuse})}; return {ok: true, status: 200, json: async () => ({})}; }
    const j = path === '/api/v1/wifi' ? api : path === '/api/v1/status' ?
      {launcher: {version: '1'}, power: {}, wifi: {state: 'connected', ssid: 'home', ip: '1.2.3.4', rssi: -40}, tailnet: {state: 'off'}} : {};
    return {ok: true, status: 200, json: async () => j};
  },
});
vm.runInContext(fs.readFileSync(process.argv[2], 'utf8') + '\nthis.t = {refresh, loadNets};', ctx);
const li = i => $('nets').kids[i], button = (i, name) => li(i).kids[1].kids.find(k => k.textContent === name);

(async () => {
  $('dash').hidden = false;
  api = {max: 8, networks: [{ssid: 'home', connected: true, ip: ''}, {ssid: 'work', connected: false, ip: '10.0.0.2/24 10.0.0.1'}]};
  await ctx.t.refresh();
  await ctx.t.loadNets();
  assert.match(text(li(0)), /home\|?connected\|Automatic address/);
  assert.match(text(li(1)), /work\|Fixed address 10\.0\.0\.2\/24 10\.0\.0\.1/);

  // Forget: asked first, with a word about the connection when it is the one in use.
  yes = false;
  await button(0, 'Forget').on.click();
  assert.match(asked.pop(), /loses the Tab5/);
  assert.strictEqual(sent.length, 0);
  yes = true;
  await button(1, 'Forget').on.click();
  assert.doesNotMatch(asked.pop(), /loses the Tab5/);
  assert.strictEqual(JSON.stringify(sent.pop()), '["/api/v1/wifi/forget",{"ssid":"work"}]');

  // Address: nothing is sent when it is cancelled or as before; empty is automatic.
  answer = null;
  await button(1, 'Address').on.click();
  answer = ' 10.0.0.2/24 10.0.0.1 ';
  await button(1, 'Address').on.click();
  assert.strictEqual(sent.length, 0);
  answer = '';
  await button(1, 'Address').on.click();
  assert.strictEqual(JSON.stringify(sent.pop()), '["/api/v1/wifi/address",{"ssid":"work","ip":""}]');

  // An address the Tab5 refuses: its reason is on the page.
  refuse = 'The gateway must be another address in the same network.';
  answer = '10.0.0.2/24 10.9.0.1';
  await button(1, 'Address').on.click();
  await new Promise(r => setImmediate(r));
  sent.pop();
  assert.strictEqual($('note').textContent, refuse);
  assert.ok(!$('note').hidden);
  refuse = '';

  // A browser without AbortSignal.timeout (Safari before 16): the page loads all the same.
  signal = false;
  $('nets').replaceChildren();
  await ctx.t.loadNets();
  assert.match(text(li(0)), /home/);
  signal = true;

  // A launcher from before the fixed address: no word about it and no button.
  api = {max: 8, networks: [{ssid: 'home', connected: true}]};
  await ctx.t.loadNets();
  assert.strictEqual(text(li(0)), 'homeconnected|Forget');

  // The Tab5 is gone: the second time without an answer says so, and the values are marked as old.
  up = false;
  await ctx.t.refresh();
  assert.ok($('gone').hidden);
  await ctx.t.refresh();
  assert.ok(!$('gone').hidden && body.classes.has('old'));
  assert.match($('gone').textContent, /doesn't answer\. What you see is from/);
  up = true;
  await ctx.t.refresh();
  assert.ok($('gone').hidden && !body.classes.has('old'));

  // Back, with a network more: the list is read again although the connection is the same.
  api.networks.push({ssid: 'hotel', connected: false, ip: ''});
  up = false;
  await ctx.t.refresh();
  await ctx.t.refresh();
  up = true;
  await ctx.t.refresh();
  await new Promise(r => setImmediate(r));
  assert.match(text(li(1)), /hotel/);
  console.log('ok');
})().catch(e => { console.error(e); process.exit(1); });
