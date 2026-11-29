// Unit tests for docs/app/protocol.js  ->  node tests/test_protocol.js
const assert = require('assert');
const P = require('../docs/app/protocol.js');
let n = 0;
const t = (name, fn) => { fn(); n++; console.log('ok  ' + name); };

t('parseKeyVals keeps spaces inside values', () => {
  const d = P.parseKeyVals('v=0.2.0 wifi=1 ssid=My Home Net ip=192.168.1.5 rssi=-60 mode=anim:test28');
  assert.strictEqual(d.ssid, 'My Home Net');
  assert.strictEqual(d.ip, '192.168.1.5');
  assert.strictEqual(d.rssi, '-60');
  assert.strictEqual(d.mode, 'anim:test28');
});
t('parseLine STATUS', () => {
  const m = P.parseLine('STATUS v=0.2.0 wifi=0 ssid=- ip=- rssi=0 mode=setup anims=0 touch=0 up=5');
  assert.strictEqual(m.type, 'status'); assert.strictEqual(m.data.mode, 'setup');
});
t('parseLine LIST', () => {
  const m = P.parseLine('LIST a,b, c');
  assert.deepStrictEqual(m.names, ['a', 'b', 'c']);
  assert.deepStrictEqual(P.parseLine('LIST ').names, []);
});
t('parseLine EVT/OK/ERR/PONG/other', () => {
  assert.strictEqual(P.parseLine('EVT game_over score=3 best=9').data.best, '9');
  assert.strictEqual(P.parseLine('OK next').type, 'ok');
  assert.strictEqual(P.parseLine('OK auth').text, 'auth');
  assert.ok(/pin|locked/.test(P.parseLine('ERR locked: send AUTH <pin>').text));
  assert.strictEqual(P.parseLine('ERR nope').text, 'nope');
  assert.strictEqual(P.parseLine('PONG').type, 'pong');
  assert.strictEqual(P.parseLine('hello').type, 'info');
  assert.strictEqual(P.parseLine('   '), null);
});
t('splitLines handles partial and CRLF', () => {
  let r = P.splitLines('AB\nCD\r\nE');
  assert.deepStrictEqual(r.lines, ['AB', 'CD']); assert.strictEqual(r.rest, 'E');
  r = P.splitLines(r.rest + 'F\n');
  assert.deepStrictEqual(r.lines, ['EF']); assert.strictEqual(r.rest, '');
});
t('chunk splits into <=20 byte pieces and reassembles', () => {
  const s = 'WIFI My Long Network Name|a-very-long-password-123!\n';
  const parts = P.chunk(s, 20);
  assert.ok(parts.every(p => p.length <= 20));
  const joined = Buffer.concat(parts.map(p => Buffer.from(p))).toString();
  assert.strictEqual(joined, s);
});
t('chunk is safe for multi-byte text', () => {
  const s = 'WIFI café|pässword\n';
  const joined = Buffer.concat(P.chunk(s, 5).map(p => Buffer.from(p))).toString();
  assert.strictEqual(joined, s);
});
t('wifiCommand validation', () => {
  assert.strictEqual(P.wifiCommand('Home', 'pw'), 'WIFI Home|pw');
  assert.strictEqual(P.wifiCommand('Open', ''), 'WIFI Open|');
  assert.throws(() => P.wifiCommand('', 'x'));
  assert.throws(() => P.wifiCommand('a|b', 'x'));
  assert.throws(() => P.wifiCommand('a', 'x'.repeat(64)));
  assert.throws(() => P.wifiCommand('a\nb', 'x'));
  assert.strictEqual(P.wifiCommand('Home', 'p|w with | bars'), 'WIFI Home|p|w with | bars');
});
console.log('\n' + n + ' tests passed');
