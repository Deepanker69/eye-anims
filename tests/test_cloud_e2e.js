// End-to-end internet control against the REAL robot through the public broker (no Bluetooth, no cable traffic):
// the PC acts as a phone with the robot's link code. Run via tests/test_cloud_serial.py (reads the code over USB),
// or: node tests/test_cloud_e2e.js EB1.xxxxxxxxxxxxxxxxxxxxxx
const C = require('../docs/app/cloud.js');
const code = process.argv[2];
let passed = 0, failed = 0;
const check = (name, ok, extra) => { if (ok) { passed++; console.log('PASS  ' + name); } else { failed++; console.log('FAIL  ' + name + (extra !== undefined ? '  ' + extra : '')); } };
const sleep = ms => new Promise(r => setTimeout(r, ms));

(async () => {
  const key = C.parseCode(code);
  check('link code parses', !!key, code);
  if (!key) process.exit(1);
  const lines = [];
  const t0 = Date.now();
  const conn = await C.connect(key, l => lines.push({ t: Date.now(), l }));
  console.log(`      connected to the broker in ${Date.now() - t0} ms`);
  async function ask(cmd, pred, ms = 8000) {
    const from = lines.length, t = Date.now();
    await conn.send(cmd);
    while (Date.now() - t < ms) {
      const hit = lines.slice(from).find(x => pred(x.l));
      if (hit) return { line: hit.l, ms: hit.t - t };
      await sleep(50);
    }
    return null;
  }
  const st = await ask('STATUS', l => l.startsWith('STATUS'));
  check('STATUS over the internet', !!st && /v=0\.1[1-9]/.test(st.line), st && st.line.slice(0, 60));
  if (st) console.log(`      round trip ${st.ms} ms`);
  check('robot reports cloud=2 (online)', !!st && / cloud=2/.test(st.line));
  const rtts = [];
  for (let i = 0; i < 5; i++) { const r = await ask('PING', l => l === 'PONG'); if (r) rtts.push(r.ms); }
  check('5 PINGs answered', rtts.length === 5, rtts.join(','));
  console.log(`      PING round trips: ${rtts.join(', ')} ms`);
  let r = await ask('PLAY happy', l => l.startsWith('OK play') || l.startsWith('ERR'));
  check('PLAY over the internet', !!r && r.line === 'OK play happy', r && r.line);
  const tp = Date.now();
  while (Date.now() - tp < 15000 && !lines.some(x => x.l.startsWith('EVT playing=happy'))) await sleep(100);
  check('the event sent right after the download arrives (queued while the link reconnects)', lines.some(x => x.l.startsWith('EVT playing=happy')));
  r = await ask('EYES', l => l === 'OK eyes', 15000);
  check('a command sent while the robot downloads (link paused) still arrives', !!r);
  r = await ask('WEATHER', l => l.startsWith('WEATHER') || l.startsWith('ERR'), 25000);
  check('a reply made right after a download (weather) still arrives', !!r && r.line.startsWith('WEATHER'), r && r.line);
  r = await ask('WIFI evil|net', l => l.startsWith('OK') || l.startsWith('ERR'));
  check('changing the Wi-Fi is refused over the internet', !!r && r.line === 'ERR not allowed over the internet', r && r.line);
  r = await ask('SCRIPT BEGIN 100', l => l.startsWith('OK') || l.startsWith('ERR'));
  check('cable-only test tools refused over the internet', !!r && r.line.startsWith('ERR not allowed'), r && r.line);
  r = await ask('GAME flappy', l => l.startsWith('OK game') || l.startsWith('ERR'));
  check('start a game over the internet', !!r && r.line === 'OK game flappy', r && r.line);
  await sleep(1500);
  r = await ask('TAP', l => l === 'OK tap');
  check('TAP over the internet', !!r);
  r = await ask('EXIT', l => l === 'OK exit');
  check('EXIT', !!r);
  await sleep(1500);

  // attacks: none of these may get an answer
  const d = conn.derived;
  const pingPayload = await C.seal(d, 'in', 'PING');
  let from = lines.length;
  conn.sendRaw(d.topicIn, pingPayload);
  await sleep(2500);
  const first = lines.slice(from).filter(x => x.l === 'PONG').length;
  from = lines.length;
  conn.sendRaw(d.topicIn, pingPayload);                        // exact replay
  await sleep(2500);
  check('a fresh message is answered once', first === 1, first);
  check('a replayed message is ignored', lines.slice(from).filter(x => x.l === 'PONG').length === 0);
  from = lines.length;
  conn.sendRaw(d.topicIn, await C.seal(d, 'in', 'PING', Date.now() / 1000 - 1000));   // 17 minutes old
  await sleep(2500);
  check('an old message is ignored', lines.slice(from).filter(x => x.l === 'PONG').length === 0);
  from = lines.length;
  const wrong = await C.derive(new Uint8Array(16).fill(1));
  conn.sendRaw(d.topicIn, await C.seal(wrong, 'in', 'PING'));    // right topic, wrong key
  await sleep(2500);
  check('a message with the wrong key is ignored', lines.slice(from).filter(x => x.l === 'PONG').length === 0);
  from = lines.length;
  conn.sendRaw(d.topicIn, await C.seal(d, 'out', 'PING'));       // a robot message bounced back as a command
  await sleep(2500);
  check('a reflected robot message is not taken as a command', lines.slice(from).filter(x => x.l === 'PONG').length === 0);
  r = await ask('PING', l => l === 'PONG');
  check('still answers normal messages afterwards', !!r);
  conn.close();
  console.log(`\n${passed} passed, ${failed} failed`);
  process.exit(failed ? 1 : 0);
})().catch(e => { console.log('FAIL  crashed: ' + (e && e.message)); process.exit(1); });
