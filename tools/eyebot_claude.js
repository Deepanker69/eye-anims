#!/usr/bin/env node
// EyeBot <-> Claude Code, over the robot's end-to-end encrypted internet link (docs/app/cloud.js).
// Published self-contained as docs/claude/eyebot.js (tools/build_claude_bundle.py); needs only Node.js >= 18.
//
//   node eyebot.js install EB1.xxxx [--name Laptop]   set up THIS computer (any Claude account): stores the link code
//                                                     (~/.eyebot, owner-only), copies itself to ~/.eyebot/eyebot.js and
//                                                     adds the status line + permission hook to ~/.claude/settings.json
//                                                     (atomic write, last 3 backups kept)
//   node eyebot.js uninstall                          removes all of it (an earlier status line is put back)
//   node eyebot.js status                             is this computer set up, and does the robot answer?
//   node eyebot.js ask on|off                         robot approvals on / off (off: prompts stay in the terminal)
//   (run by Claude Code)  statusline | permission | send "<command>"
//
// Safety rules: the hooks never fail Claude Code (every error = "no decision" / plain status line), nothing is ever
// allowed unless the robot explicitly said "allow" for exactly this question id, and the link code (full control of
// the robot) is never printed or sent anywhere except encrypted to the robot's topic.
'use strict';
const fs = require('fs'), path = require('path'), os = require('os'), { spawn } = require('child_process');
/* global EYE_CLOUD */
const C = typeof EYE_CLOUD !== 'undefined' ? EYE_CLOUD : require(path.join(__dirname, '..', 'docs', 'app', 'cloud.js'));

const DIR = path.join(os.homedir(), '.eyebot');
const F = {
  link: path.join(DIR, 'link'), last: path.join(DIR, 'claude_last.json'), askOff: path.join(DIR, 'ask_off'),
  name: path.join(DIR, 'name'), prev: path.join(DIR, 'previous_statusline.json'), self: path.join(DIR, 'eyebot.js'),
};
const SETTINGS = path.join(os.homedir(), '.claude', 'settings.json');
const ASK_WAIT_MS = Math.min(Math.max(Number(process.env.EYEBOT_ASK_WAIT_MS) || 45000, 1000), 100000);   // hook timeout is 120 s
const KEEP_BACKUPS = 3;

const read = (f, d) => { try { return fs.readFileSync(f, 'utf8'); } catch (e) { return d; } };
const key = () => C.parseCode(read(F.link, ''));
const cleanName = n => String(n || '').replace(/[^A-Za-z0-9_-]/g, '').slice(0, 12) || 'PC';
const myName = () => cleanName(read(F.name, '') || os.hostname().split('.')[0]);
const oneLine = (s, max) => String(s).replace(/[\r\n|]+/g, ' ').replace(/\s+/g, ' ').trim().slice(0, max);   // '|' separates fields
const readStdin = () => new Promise(res => {
  let s = '';
  process.stdin.setEncoding('utf8');
  process.stdin.on('data', d => { if (s.length < 1e6) s += d; });
  process.stdin.on('end', () => res(s));
  process.stdin.on('error', () => res(s));
});

function writePrivate(file, text) {   // owner-only (chmod is a no-op on Windows, where the profile folder is private)
  fs.mkdirSync(path.dirname(file), { recursive: true, mode: 0o700 });
  fs.writeFileSync(file, text, { mode: 0o600 });
  try { fs.chmodSync(file, 0o600); } catch (e) {}
}

async function sendAndWait(cmd, want, ms) {   // -> matching line or null; throws when the broker is unreachable
  const k = key();
  if (!k) return null;
  let hit = null, done;
  const finished = new Promise(r => { done = r; });
  const conn = await C.connect(k, line => { if (want && want(line)) { hit = line; done(); } }, { timeoutMs: 8000 });
  try {
    await conn.send(cmd);
    const t = setTimeout(done, ms);
    const keep = setInterval(() => conn.send('PING').catch(() => {}), 30000);   // the robot answers while we speak
    await finished;
    clearTimeout(t); clearInterval(keep);
  } finally { conn.close(); }
  return hit;
}

// ---------------- run by Claude Code (must never fail or hang) ----------------
async function statusline() {
  let d = {};
  try { d = JSON.parse(await readStdin() || '{}'); } catch (e) {}
  const rl = d.rate_limits || {}, h = rl.five_hour || {}, w = rl.seven_day || {};
  const pct = x => (Number.isFinite(x.used_percentage) ? Math.min(100, Math.max(0, Math.round(x.used_percentage))) : -1);
  const ts = x => (Number.isFinite(x.resets_at) ? Math.max(0, Math.floor(x.resets_at)) : 0);
  const s5 = pct(h), s7 = pct(w);
  const model = oneLine(d.model && d.model.display_name ? d.model.display_name : 'Claude', 40);
  const linked = !!key();
  process.stdout.write(model + (s5 >= 0 ? ` · session ${s5}%` : '') + (s7 >= 0 ? ` · week ${s7}%` : '') +
    (linked ? (fs.existsSync(F.askOff) ? ' · 🤖' : ' · 🤖✋') : '') + '\n');
  if (!linked || (s5 < 0 && s7 < 0)) return;
  const cmd = `CLAUDE ${s5} ${ts(h)} ${s7} ${ts(w)} ${myName()}`;
  let last = {};
  try { last = JSON.parse(read(F.last, '{}')); } catch (e) {}
  if (last.cmd === cmd && Date.now() - (last.at || 0) < 10 * 60 * 1000) return;   // unchanged: refresh every 10 min
  try { writePrivate(F.last, JSON.stringify({ cmd, at: Date.now() })); } catch (e) { return; }
  // send in the background so the status line returns at once
  spawn(process.execPath, [__filename, 'send', cmd], { detached: true, stdio: 'ignore', windowsHide: true }).unref();
}

function describe(d) {   // short, single-line text for the robot's screen
  const t = String(d.tool_name || 'Tool'), i = d.tool_input && typeof d.tool_input === 'object' ? d.tool_input : {};
  let what = i.command || i.file_path || i.path || i.url || i.pattern || i.description || '';
  if (!what) { try { what = JSON.stringify(i); } catch (e) { what = ''; } }
  if (i.file_path && t !== 'Read') what = path.basename(String(i.file_path)) + ' (' + t.toLowerCase() + ')';
  return { tool: oneLine(t.replace(/^mcp__/, ''), 20), what: oneLine(myName() + ': ' + what, 110) };
}

async function permission() {
  let d = {};
  try { d = JSON.parse(await readStdin() || '{}'); } catch (e) { return; }
  if (!key() || fs.existsSync(F.askOff)) return;                 // not linked / switched off: normal prompt
  const id = require('crypto').randomBytes(4).toString('hex');   // the robot's answer must carry exactly this id
  const { tool, what } = describe(d);
  let answer = null;
  try { answer = await sendAndWait(`ASK ${id}|${tool}|${what}`, l => l.startsWith(`EVT ask=${id} `), ASK_WAIT_MS); } catch (e) { return; }
  const r = answer ? answer.slice(`EVT ask=${id} `.length).trim() : 'timeout';
  if (r === 'allow') process.stdout.write(JSON.stringify({ hookSpecificOutput: { hookEventName: 'PermissionRequest', decision: { behavior: 'allow' } } }));
  else if (r === 'deny') process.stdout.write(JSON.stringify({ hookSpecificOutput: { hookEventName: 'PermissionRequest', decision: { behavior: 'deny', message: 'Denied on the EyeBot' } } }));
  else { try { await sendAndWait(`ASK CANCEL ${id}`, null, 1500); } catch (e) {} }   // no answer: close it on the robot
}

// ---------------- setup ----------------
const isOurs = cmd => /eyebot(_claude)?\.js/.test(String(cmd || ''));
const q = p => '"' + String(p).replace(/\\/g, '/').replace(/"/g, '') + '"';
const hookCmd = mode => `${q(process.execPath)} ${q(F.self)} ${mode}`;

function loadSettings() {
  const raw = read(SETTINGS, null);
  if (raw === null || !raw.trim()) return {};
  try {
    const s = JSON.parse(raw);
    if (!s || typeof s !== 'object' || Array.isArray(s)) throw new Error();
    return s;
  } catch (e) { throw new Error(`${SETTINGS} is not valid JSON; nothing was changed. Fix it and run this again.`); }
}

function saveSettings(s) {   // backup (last 3 kept) + atomic replace, so the file is never half-written
  fs.mkdirSync(path.dirname(SETTINGS), { recursive: true });
  if (fs.existsSync(SETTINGS)) {
    fs.copyFileSync(SETTINGS, `${SETTINGS}.bak-eyebot-${new Date().toISOString().replace(/[:.]/g, '-')}`);
    const dir = path.dirname(SETTINGS), base = path.basename(SETTINGS) + '.bak-eyebot-';
    fs.readdirSync(dir).filter(f => f.startsWith(base)).sort().slice(0, -KEEP_BACKUPS).forEach(f => { try { fs.unlinkSync(path.join(dir, f)); } catch (e) {} });
  }
  const tmp = `${SETTINGS}.tmp-${process.pid}`;
  fs.writeFileSync(tmp, JSON.stringify(s, null, 2) + '\n');
  fs.renameSync(tmp, SETTINGS);
}

const withoutOurs = groups => (Array.isArray(groups) ? groups : [])
  .map(g => ({ ...g, hooks: (Array.isArray(g.hooks) ? g.hooks : []).filter(h => !isOurs(h && h.command)) }))
  .filter(g => g.hooks.length);

async function install(code, name) {
  if (!C.parseCode(code)) throw new Error('that is not a link code (EB1.xxxx): EyeBot app > Claude Code card, or the robot: hold > Info > tap');
  if (Number(process.versions.node.split('.')[0]) < 18) throw new Error('Node.js 18 or newer is needed (https://nodejs.org)');
  const s = loadSettings();                                      // fail before touching anything
  writePrivate(F.link, code.trim());
  if (name) writePrivate(F.name, cleanName(name));
  if (path.resolve(__filename) !== path.resolve(F.self)) { fs.copyFileSync(__filename, F.self); try { fs.chmodSync(F.self, 0o600); } catch (e) {} }
  if (s.statusLine && !isOurs(s.statusLine.command)) writePrivate(F.prev, JSON.stringify(s.statusLine));   // put back on uninstall
  s.statusLine = { type: 'command', command: hookCmd('statusline'), padding: 0 };
  s.hooks = s.hooks && typeof s.hooks === 'object' ? s.hooks : {};
  s.hooks.PermissionRequest = withoutOurs(s.hooks.PermissionRequest)
    .concat([{ hooks: [{ type: 'command', command: hookCmd('permission'), timeout: 120 }] }]);
  saveSettings(s);
  console.log(`✓ "${myName()}" is set up for EyeBot (Claude Code settings updated, backup kept)`);
  let ok = null;
  try { ok = await sendAndWait(`NOTIFY Claude|${myName()} connected|Claude Code on this computer is linked`, l => l === 'OK notify', 10000); } catch (e) {}
  console.log(ok ? '✓ the robot answered - look at its screen' : '! the robot did not answer (switched on and online?) - the setup is saved anyway');
  console.log('Open a new Claude Code session to start. Approvals on the robot off/on: node ' + q(F.self) + ' ask off|on');
}

function uninstall() {
  let s = null;
  try { s = loadSettings(); } catch (e) { console.error('! ' + e.message); }
  let changed = false;
  if (s && s.statusLine && isOurs(s.statusLine.command)) {
    delete s.statusLine;
    try { const p = JSON.parse(read(F.prev, 'null')); if (p) s.statusLine = p; } catch (e) {}
    changed = true;
  }
  if (s && s.hooks && s.hooks.PermissionRequest) {
    const g = withoutOurs(s.hooks.PermissionRequest);
    if (g.length) s.hooks.PermissionRequest = g; else delete s.hooks.PermissionRequest;
    if (!Object.keys(s.hooks).length) delete s.hooks;
    changed = true;
  }
  if (changed) saveSettings(s);
  for (const f of [F.link, F.last, F.askOff, F.name, F.prev]) { try { fs.unlinkSync(f); } catch (e) {} }
  console.log('✓ EyeBot removed from Claude Code on this computer' + (changed ? ' (backup of the settings kept)' : ''));
}

async function status() {
  let s = {};
  try { s = loadSettings(); } catch (e) { console.log('! ' + e.message); }
  const sl = !!(s.statusLine && isOurs(s.statusLine.command));
  const hook = withoutOurs(((s.hooks || {}).PermissionRequest || [])).length !== ((s.hooks || {}).PermissionRequest || []).length;
  console.log(`computer name : ${myName()}`);
  console.log(`linked        : ${key() ? 'yes' : 'no'}`);
  console.log(`status line   : ${sl ? 'installed' : 'not installed'}`);
  console.log(`approvals     : ${hook ? (fs.existsSync(F.askOff) ? 'installed, switched OFF' : 'installed, on') : 'not installed'}`);
  if (key()) {
    let r = null;
    try { r = await sendAndWait('PING', l => l === 'PONG', 8000); } catch (e) {}
    console.log(`robot         : ${r ? 'online ✓' : 'no answer'}`);
  }
}

(async () => {
  const a = process.argv.slice(2), mode = a[0];
  const opt = k => { const i = a.indexOf(k); return i > 0 ? a[i + 1] : undefined; };
  const hook = mode === 'statusline' || mode === 'permission' || mode === 'send';
  try {
    if (mode === 'install' || mode === 'link') await install(a[1] || '', opt('--name'));
    else if (mode === 'uninstall') uninstall();
    else if (mode === 'status') await status();
    else if (mode === 'ask') {
      if (a[1] === 'off') writePrivate(F.askOff, ''); else { try { fs.unlinkSync(F.askOff); } catch (e) {} }
      console.log('robot approvals ' + (a[1] === 'off' ? 'off' : 'on'));
    } else if (mode === 'statusline') await statusline();
    else if (mode === 'permission') await permission();
    else if (mode === 'send') { try { await sendAndWait(oneLine(a[1] || '', 150), null, 1500); } catch (e) {} }
    else { console.error('use: install <EB1-code> [--name X] | uninstall | status | ask on|off'); process.exit(2); }
  } catch (e) {
    if (!hook) { console.error('✗ ' + e.message); process.exit(1); }
  }
  process.exit(0);                                                // hooks always exit 0: never break Claude Code
})();
