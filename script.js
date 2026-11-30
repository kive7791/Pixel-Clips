const SVC = '6e400001-b5a3-f393-e0a9-e50e24dcca9e', RXU = '6e400002-b5a3-f393-e0a9-e50e24dcca9e', TXU = '6e400003-b5a3-f393-e0a9-e50e24dcca9e';
const MAX = 12, $ = s => document.querySelector(s);
let items = [], nextId = 1, dev = null, rx = null, tx = null, connected = false, demo = false, q = Promise.resolve(), syncT = 0, rxBuf = '', logs = [], syncMsg = '', fresh = 0, boing = 0;
const dayKey = () => new Date().toLocaleDateString('en-CA');
const storeKey = () => 'clipTodo:' + dayKey();
try { const d = JSON.parse(localStorage.getItem(storeKey()) || localStorage.getItem('clipTodo') || 'null'); if (d && Array.isArray(d.items)) { items = d.items; nextId = d.nextId || items.length + 1 } } catch (e) { }
const save = () => { try { localStorage.setItem(storeKey(), JSON.stringify({ items, nextId })) } catch (e) { } };
const esc = s => s.replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const devText = s => s.replace(/[|\r\n]/g, ' ').replace(/[^\x20-\x7E]/g, '').trim() || '(task)';
function log(s) { logs.push(new Date().toLocaleTimeString([], { hour12: false }) + '  ' + s); if (logs.length > 60) logs.shift(); $('#log').textContent = logs.join('\n') }
function msg(s) { const m = $('#msg'); m.textContent = s || ''; m.style.display = s ? 'block' : 'none' }
function status() {
  const p = $('#pill'); p.className = 'pill' + (connected ? ' on' : '');
  $('#st').textContent = connected ? ((demo ? 'Demo clip' : (dev && dev.name) || 'Clip') + ' connected ♡' + (syncMsg ? ' · ' + syncMsg : '')) : (syncMsg || 'Clip is napping 💤');
  $('#conn').textContent = connected && !demo ? 'Disconnect' : 'Connect clip 🎀'; $('#demo').textContent = demo ? 'Stop demo' : 'Try demo ✨';
  $('#scr').className = 'scr' + (demo ? ' demo' : '')
}
function render() {
  $('#list').innerHTML = items.map((it, i) => `<li class="${it.done ? 'done' : ''}${it.id === fresh ? ' new' : ''}${it.id === boing ? ' boing' : ''}" data-id="${it.id}"><button class="chk" data-a="t" aria-label="Toggle task">${it.done ? '♥' : ''}</button><span class="tx">${esc(it.text)}</span><span class="mv"><button data-a="u" aria-label="Move up" ${i ? '' : 'disabled'}>↑</button><button data-a="d" aria-label="Move down" ${i < items.length - 1 ? '' : 'disabled'}>↓</button><button data-a="x" aria-label="Delete task">✕</button></span></li>`).join('') || '<li class="empty">No tasks yet 🐾</li>';
  fresh = boing = 0;
  const dn = items.filter(i => i.done).length;
  $('#prog').style.width = (items.length ? dn / items.length * 100 : 0) + '%';
  $('#cnt').textContent = dn + ' of ' + items.length + ' done'; $('#lim').textContent = items.length + '/' + MAX;
  $('#add').disabled = items.length >= MAX;
  const left = items.length - dn; $('#say').textContent = !items.length ? 'meow! add your first task~' : left === 0 ? 'all done! so proud of you ♡' : left === 1 ? 'just one more to go!' : dn ? left + ' more to go, you got this!' : 'let’s get stuff done~';
  const v = items.slice(0, 5);
  $('#scr').innerHTML = '<div class="t"><span>&lt;3 TO-DO</span><span>' + dn + '/' + items.length + '</span></div>' +
    (v.map(it => `<div class="r ${it.done ? 'd' : ''}" data-id="${it.id}"><span>${it.done ? '[x]' : '[ ]'}</span><span>${esc(devText(it.text))}</span></div>`).join('') || '<div class="r m">No tasks yet</div>') +
    (items.length > 5 ? `<div class="r m">+${items.length - 5} more</div>` : '');
}
function changed() { save(); render(); scheduleSync() }
function addTask() { const el = $('#in'), t = el.value.trim(); if (!t || items.length >= MAX) return; fresh = nextId; items.push({ id: nextId++, text: t, done: false }); el.value = ''; changed(); el.focus() }
$('#add').onclick = addTask; $('#in').onkeydown = e => { if (e.key === 'Enter') addTask() };
$('#clr').onclick = () => { items = items.filter(i => !i.done); changed() };
$('#list').onclick = e => {
  const b = e.target.closest('button'), li = e.target.closest('li'); if (!b || !li || !li.dataset.id) return;
  const id = +li.dataset.id, i = items.findIndex(x => x.id === id), a = b.dataset.a;
  if (a === 't') { const it = items[i]; it.done = !it.done; if (it.done) { boing = id; pop(b, items.every(x => x.done) ? 18 : 6) } } else if (a === 'x') items.splice(i, 1);
  else { const j = a === 'u' ? i - 1 : i + 1; if (j < 0 || j >= items.length) return;[items[i], items[j]] = [items[j], items[i]] }
  changed()
};
// ---- sending to the clip (queued, 20-byte pieces) ----
function send(line) {
  log('→ ' + line); if (demo || !rx) return q;
  const bytes = new TextEncoder().encode(line + '\n');
  q = q.then(async () => { for (let i = 0; i < bytes.length; i += 20)await rx.writeValue(bytes.slice(i, i + 20)) }).catch(e => { log('write failed: ' + e.message) }); return q
}
function scheduleSync() { if (!connected) return; syncMsg = 'syncing…'; status(); clearTimeout(syncT); syncT = setTimeout(sync, 500) }
async function sync() {
  if (!connected) return;
  send('CLR'); items.forEach(it => send('ADD|' + it.id + '|' + (it.done ? 1 : 0) + '|' + devText(it.text))); await send('END');
  syncMsg = 'synced ' + new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }); status()
}
// ---- receiving from the clip ----
function onLine(l) {
  l = l.trim(); if (!l) return; log('← ' + l); const p = l.split('|');
  if (p[0] === 'CHK') { const it = items.find(x => x.id === +p[1]); if (it) { it.done = p[2] === '1'; if (it.done) { boing = it.id; pop($('#scr'), 8) } save(); render() } }
  else if (p[0] === 'REQ') sync()
}
function onNotify(e) { rxBuf += new TextDecoder().decode(e.target.value); let k; while ((k = rxBuf.indexOf('\n')) >= 0) { onLine(rxBuf.slice(0, k)); rxBuf = rxBuf.slice(k + 1) } }
// ---- connection ----
async function connect() {
  if (!navigator.bluetooth) { msg('Web Bluetooth isn’t available in this browser. Use Chrome or Edge on desktop or Android (on iPhone, try the Bluefy browser) — or press “Try demo”.'); return }
  msg(''); syncMsg = 'connecting…'; status(); $('#pill').className = 'pill busy';
  try {
    if (!dev) { dev = await navigator.bluetooth.requestDevice({ filters: [{ services: [SVC] }] }); dev.addEventListener('gattserverdisconnected', onDisc) }
    const srv = await dev.gatt.connect(), svc = await srv.getPrimaryService(SVC);
    rx = await svc.getCharacteristic(RXU); tx = await svc.getCharacteristic(TXU);
    await tx.startNotifications(); tx.addEventListener('characteristicvaluechanged', onNotify);
    connected = true; log('connected to ' + (dev.name || 'clip')); sync()
  } catch (e) {
    connected = false; syncMsg = ''; status();
    if (e.name === 'NotFoundError') log('no device chosen');
    else { log('error: ' + e.message); msg(e.name === 'SecurityError' || e.name === 'NotAllowedError' ? 'Bluetooth is blocked on this page. Open it directly over https (or localhost) in its own tab, not inside a preview frame.' : 'Couldn’t connect: ' + e.message) }
  }
  status()
}
function onDisc() { connected = false; rx = tx = null; syncMsg = ''; log('disconnected'); status() }
$('#conn').onclick = () => { if (demo) return; if (connected) { dev.gatt.disconnect(); dev = null } else connect() };
$('#demo').onclick = () => { demo = !demo; connected = demo; syncMsg = ''; msg(''); log(demo ? 'demo clip connected' : 'demo stopped'); status(); if (demo) sync(); render() };
$('#scr').onclick = e => { const r = e.target.closest('.r'); if (!demo || !r || !r.dataset.id) return; const it = items.find(x => x.id === +r.dataset.id); onLine('CHK|' + it.id + '|' + (it.done ? 0 : 1)) };
function pop(el, n) {
  if (matchMedia('(prefers-reduced-motion:reduce)').matches) return; const r = el.getBoundingClientRect(), cx = r.left + r.width / 2, cy = r.top + r.height / 2, E = ['♡', '✦', '🐾', '★', '♥'];
  for (let i = 0; i < n; i++) {
    const e = document.createElement('span'); e.className = 'pf'; e.textContent = E[i % E.length]; const an = Math.random() * 6.283, d = 35 + Math.random() * 60;
    e.style.cssText = 'left:' + cx + 'px;top:' + cy + 'px;--dx:' + Math.cos(an) * d + 'px;--dy:' + (Math.sin(an) * d - 40) + 'px;color:hsl(' + Math.floor(Math.random() * 360) + ',85%,70%)'; document.body.appendChild(e); setTimeout(() => e.remove(), 1000)
  }
}
let currentDay = dayKey();
setInterval(() => { if (dayKey() !== currentDay) { currentDay = dayKey(); items = []; nextId = 1; try { const d = JSON.parse(localStorage.getItem(storeKey()) || 'null'); if (d && Array.isArray(d.items)) { items = d.items; nextId = d.nextId || items.length + 1 } } catch (e) { } changed() } }, 60000);
render(); status();
