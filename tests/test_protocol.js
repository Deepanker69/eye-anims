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
  assert.ok(/locked/.test(P.parseLine('ERR locked: send HELLO <token>').text));
  assert.strictEqual(P.parseLine('ERR nope').text, 'nope');
  assert.strictEqual(P.parseLine('PONG').type, 'pong');
  assert.strictEqual(P.parseLine('hello').type, 'info');
  assert.strictEqual(P.parseLine('   '), null);
});
t('parseLine GAMES (built-in + cloud)', () => {
  const m = P.parseLine('GAMES flappy:Flappy:board,dino:Dino run:board,heli:Heli Cave:cloud');
  assert.strictEqual(m.type, 'games');
  assert.deepStrictEqual(m.games.map(g => g.id), ['flappy', 'dino', 'heli']);
  assert.deepStrictEqual(m.games.map(g => g.cloud), [false, false, true]);
  assert.strictEqual(m.games[2].title, 'Heli Cave');
  assert.deepStrictEqual(P.parseLine('GAMES ').games, []);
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
t('UPDATE / pairing / night lines', () => {
  const u = P.parseLine('UPDATE current=0.4.0 available=0.4.1 newer=1');
  assert.strictEqual(u.type, 'update'); assert.strictEqual(u.data.available, '0.4.1'); assert.strictEqual(u.data.newer, '1');
  assert.strictEqual(P.parseLine('EVT ota=progress pct=40').data.pct, '40');
  assert.strictEqual(P.parseLine('EVT pair=wait').data.pair, 'wait');
  const ok = P.parseLine('EVT pair=ok phones=2');
  assert.strictEqual(ok.data.pair, 'ok'); assert.strictEqual(ok.data.phones, '2');
  assert.strictEqual(P.parseLine('EVT night=1').data.night, '1');
  assert.strictEqual(P.parseLine('ACK 4096').type, 'info');   // uploads are gone
});
t('WEATHER / TIME lines', () => {
  const m = P.parseLine('WEATHER temp=31.2 feels=33.0 code=0 hum=40 wind=9.4 hi=35.1 lo=24.0 day=1 city=New Delhi');
  assert.strictEqual(m.type, 'weather');
  assert.strictEqual(m.data.city, 'New Delhi');
  assert.strictEqual(+m.data.temp, 31.2);
  const tm = P.parseLine('TIME 2026-11-29 18:20:05 tz=19800');
  assert.strictEqual(tm.type, 'time'); assert.strictEqual(tm.data.tz, '19800');
});
t('wxInfo maps WMO codes', () => {
  assert.strictEqual(P.wxInfo(0).text, 'Clear');
  assert.strictEqual(P.wxInfo(2).text, 'Partly cloudy');
  assert.strictEqual(P.wxInfo(63).text, 'Rain');
  assert.strictEqual(P.wxInfo(95).text, 'Thunderstorm');
  assert.strictEqual(P.wxInfo(999).text, 'Thunderstorm');
  assert.strictEqual(P.wxInfo(-1).text, 'Weather');
});
t('locCommand builds a clean LOC command', () => {
  assert.strictEqual(P.locCommand(28.6139, 77.209, 'New Delhi'), 'LOC 28.6139,77.2090,New Delhi');
  assert.strictEqual(P.locCommand(-33.8688, 151.2093, 'Sydney, NSW'), 'LOC -33.8688,151.2093,Sydney  NSW');
  assert.strictEqual(P.locCommand(35.6, 139.7, 'Tōkyō'), 'LOC 35.6000,139.7000,Tokyo');
  assert.strictEqual(P.locCommand(1, 2, '東京'), 'LOC 1.0000,2.0000,My city');
  assert.strictEqual(P.locCommand(1, 2, 'A very very long city name here').split(',')[2].length <= 16, true);
  assert.strictEqual(P.locCommand(26.9124, 75.7873, 'Jaipur', 'gps'), 'LOC 26.9124,75.7873,Jaipur,gps');
  assert.throws(() => P.locCommand(95, 0, 'x'));
  assert.throws(() => P.locCommand('abc', 0, 'x'));
});
console.log('\n' + n + ' tests passed');
