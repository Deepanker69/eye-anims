// Offline tests for docs/app/cloud.js (internet control encryption + link codes)  ->  node tests/test_cloud.js
// Known-answer values were computed independently with Python's hashlib; the firmware (cloud.ino) uses the same scheme
// and tests/test_cloud_serial.py proves the robot and this code understand each other.
const assert = require('assert');
const C = require('../docs/app/cloud.js');
let n = 0;
const t = async (name, fn) => { await fn(); n++; console.log('ok  ' + name); };

(async () => {
  const key = Uint8Array.from({ length: 16 }, (_, i) => i);
  await t('link code parses (and only valid ones)', () => {
    assert.deepStrictEqual([...C.parseCode('EB1.AAECAwQFBgcICQoLDA0ODw')], [...key]);
    assert.deepStrictEqual([...C.parseCode('  EB1.AAECAwQFBgcICQoLDA0ODw\n')], [...key]);
    for (const bad of ['', 'EB1.', 'EB2.AAECAwQFBgcICQoLDA0ODw', 'EB1.AAECAwQFBgcICQoLDA0OD', 'EB1.AAECAwQFBgcICQoLDA0ODw0', 'EB1.AAECAwQFBgcICQoLDA0OD!', 'https://x'])
      assert.strictEqual(C.parseCode(bad), null, bad);
  });
  const d = await C.derive(key);
  await t('topics match the known-answer value', () => {
    assert.strictEqual(d.id, 'eb1954ad68271770c882');
    assert.strictEqual(d.topicIn, 'eyebot1/eb1954ad68271770c882/in');
    assert.strictEqual(d.topicOut, 'eyebot1/eb1954ad68271770c882/out');
  });
  await t('AES key matches the known-answer value', async () => {
    // encrypt with a raw import of the expected key, decrypt with the derived one
    const raw = Buffer.from('401643f9c3ac7a2f15dc76d77a8ae7c294714c0659f0be6407a75d898b767966', 'hex');
    const k = await crypto.subtle.importKey('raw', raw, 'AES-GCM', false, ['encrypt']);
    const iv = new Uint8Array(12).fill(3);
    const ct = new Uint8Array(await crypto.subtle.encrypt({ name: 'AES-GCM', iv, additionalData: new TextEncoder().encode('in') }, k, new TextEncoder().encode('1800000000 PING')));
    const msg = new Uint8Array(12 + ct.length); msg.set(iv); msg.set(ct, 12);
    const m = await C.open(d, 'in', msg);
    assert.deepStrictEqual(m, { t: 1800000000, line: 'PING' });
  });
  await t('seal -> open round trip, with time', async () => {
    const p = await C.seal(d, 'in', 'PLAY happy', 1800000123);
    assert.strictEqual(p.length, 12 + '1800000123 PLAY happy'.length + 16);
    assert.deepStrictEqual(await C.open(d, 'in', p), { t: 1800000123, line: 'PLAY happy' });
  });
  await t('fresh nonce every time', async () => {
    const a = await C.seal(d, 'in', 'PING'), b = await C.seal(d, 'in', 'PING');
    assert.notDeepStrictEqual([...a.slice(0, 12)], [...b.slice(0, 12)]);
  });
  await t('wrong direction, wrong key, tampering and short messages are refused', async () => {
    const p = await C.seal(d, 'in', 'PING');
    assert.strictEqual(await C.open(d, 'out', p), null);
    assert.strictEqual(await C.open(await C.derive(new Uint8Array(16)), 'in', p), null);
    for (const i of [0, 11, 12, p.length - 1]) { const q = p.slice(); q[i] ^= 1; assert.strictEqual(await C.open(d, 'in', q), null, 'byte ' + i); }
    assert.strictEqual(await C.open(d, 'in', p.slice(0, 20)), null);
  });
  await t('UTF-8 survives', async () => {
    const p = await C.seal(d, 'out', 'WEATHER city=Zürich', 1800000000);
    assert.strictEqual((await C.open(d, 'out', p)).line, 'WEATHER city=Zürich');
  });
  console.log(`\n${n} tests passed`);
})().catch(e => { console.error('FAIL', e); process.exit(1); });
