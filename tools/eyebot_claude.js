#!/usr/bin/env node
// Claude Code <-> EyeBot, over the robot's encrypted internet link (docs/app/cloud.js).
//
//   node tools/eyebot_claude.js link EB1.xxxx        save the robot's link code (Info screen, 2nd page) in ~/.eyebot/link
//   node tools/eyebot_claude.js statusline           Claude Code "statusLine" command: prints a short status line and,
//                                                    when the plan usage changed, sends it to the robot (CLAUDE ...)
//   node tools/eyebot_claude.js permission           Claude Code "PermissionRequest" hook: shows the question on the
//                                                    robot and waits; hold = allow, tap = deny. No answer / robot
//                                                    offline -> no decision, so the normal prompt in the terminal shows.
//   node tools/eyebot_claude.js ask on|off           switch the robot approvals on / off (off: prompts stay in the terminal)
//   node tools/eyebot_claude.js send "<command>"      send one command (used in the background by statusline)
//
// Usage data: the status line JSON field rate_limits.five_hour / seven_day (Pro/Max/Ultra plans, after the first reply).
const fs = require('fs'), path = require('path'), os = require('os'), { spawn } = require('child_process');
const C = require(path.join(__dirname, '..', 'docs', 'app', 'cloud.js'));

const DIR = path.join(os.homedir(), '.eyebot');
const LINK = path.join(DIR, 'link'), LAST = path.join(DIR, 'claude_last.json'), ASK_OFF = path.join(DIR, 'ask_off');
const ASK_WAIT_MS = Number(process.env.EYEBOT_ASK_WAIT_MS || 45000);   // then the normal prompt shows (hook timeout 120 s)

const readStdin = () => new Promise(res => { let s = ''; process.stdin.on('data', d => s += d); process.stdin.on('end', () => res(s)); });
const key = () => { try { return C.parseCode(fs.readFileSync(LINK, 'utf8')); } catch (e) { return null; } };

async function sendAndWait(cmd, want, ms) {   // -> matching line or null
  const k = key();
  if (!k) return null;
  let hit = null, done;
  const finished = new Promise(r => { done = r; });
  const conn = await C.connect(k, line => { if (want && want(line)) { hit = line; done(); } }, { timeoutMs: 8000 });
  await conn.send(cmd);
  const t = setTimeout(done, ms);
  const keep = setInterval(() => conn.send('PING').catch(() => {}), 30000);   // the robot answers while we speak
  await finished;
  clearTimeout(t); clearInterval(keep);
  conn.close();
  return hit;
}

async function statusline() {
  let d = {};
  try { d = JSON.parse(await readStdin() || '{}'); } catch (e) {}
  const rl = d.rate_limits || {}, h = rl.five_hour || {}, w = rl.seven_day || {};
  const pct = x => (typeof x.used_percentage === 'number' ? Math.round(x.used_percentage) : -1);
  const s5 = pct(h), s7 = pct(w);
  const model = d.model && d.model.display_name ? d.model.display_name : 'Claude';
  // what Claude Code shows at the bottom of the terminal
  process.stdout.write(model + (s5 >= 0 ? ` · session ${s5}%` : '') + (s7 >= 0 ? ` · week ${s7}%` : '') + (key() ? (fs.existsSync(ASK_OFF) ? ' · 🤖' : ' · 🤖✋') : '') + '\n');
  if (!key() || (s5 < 0 && s7 < 0)) return;
  const cmd = `CLAUDE ${s5} ${h.resets_at || 0} ${s7} ${w.resets_at || 0}`;
  let last = {};
  try { last = JSON.parse(fs.readFileSync(LAST, 'utf8')); } catch (e) {}
  if (last.cmd === cmd && Date.now() - (last.at || 0) < 10 * 60 * 1000) return;   // unchanged: refresh every 10 min
  fs.mkdirSync(DIR, { recursive: true });
  fs.writeFileSync(LAST, JSON.stringify({ cmd, at: Date.now() }));
  // send in the background: the status line must return at once
  spawn(process.execPath, [__filename, 'send', cmd], { detached: true, stdio: 'ignore', windowsHide: true }).unref();
}

function describe(d) {   // short text for the robot's screen
  const t = d.tool_name || 'Tool', i = d.tool_input || {};
  let what = i.command || i.file_path || i.path || i.url || i.pattern || i.description || '';
  if (!what) { try { what = JSON.stringify(i); } catch (e) { what = ''; } }
  if (i.file_path && t !== 'Read') what = path.basename(i.file_path) + ' (' + t.toLowerCase() + ')';
  return { tool: t.replace(/^mcp__/, '').slice(0, 20), what: String(what).replace(/\s+/g, ' ').slice(0, 110) };
}

async function permission() {
  let d = {};
  try { d = JSON.parse(await readStdin() || '{}'); } catch (e) { return; }
  if (!key() || fs.existsSync(ASK_OFF)) return;       // not linked / switched off: normal prompt
  const id = Math.random().toString(36).slice(2, 8);
  const { tool, what } = describe(d);
  let answer = null;
  try {
    answer = await sendAndWait(`ASK ${id}|${tool.replace(/\|/g, '/')}|${what.replace(/\|/g, '/')}`, l => l.startsWith('EVT ask=' + id + ' '), ASK_WAIT_MS);
  } catch (e) { return; }                               // robot / broker unreachable: normal prompt
  const r = answer ? answer.split(' ')[2] : 'timeout';
  if (r === 'allow') process.stdout.write(JSON.stringify({ hookSpecificOutput: { hookEventName: 'PermissionRequest', decision: { behavior: 'allow' } } }));
  else if (r === 'deny') process.stdout.write(JSON.stringify({ hookSpecificOutput: { hookEventName: 'PermissionRequest', decision: { behavior: 'deny', message: 'Denied on the EyeBot' } } }));
  else { try { await sendAndWait(`ASK CANCEL ${id}`, null, 1500); } catch (e) {} }   // timeout: close it on the robot
}

(async () => {
  const [mode, arg] = process.argv.slice(2);
  if (mode === 'link') {
    if (!C.parseCode(arg)) { console.error('not a link code (EB1.xxxx, Info screen 2nd page on the robot)'); process.exit(1); }
    fs.mkdirSync(DIR, { recursive: true });
    fs.writeFileSync(LINK, arg.trim(), { mode: 0o600 });
    console.log('linked: ' + LINK);
  } else if (mode === 'statusline') await statusline();
  else if (mode === 'permission') await permission();
  else if (mode === 'ask') {
    fs.mkdirSync(DIR, { recursive: true });
    if (arg === 'off') fs.writeFileSync(ASK_OFF, ''); else if (fs.existsSync(ASK_OFF)) fs.unlinkSync(ASK_OFF);
    console.log('robot approvals ' + (arg === 'off' ? 'off' : 'on'));
  } else if (mode === 'send') { try { await sendAndWait(arg, null, 1500); } catch (e) {} }
  else { console.error('use: link <code> | statusline | permission | send "<command>"'); process.exit(2); }
  process.exit(0);
})();
