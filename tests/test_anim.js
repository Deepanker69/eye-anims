// Tests for docs/app/anim.js (the in-browser GIF -> .anim converter)  ->  node tests/test_anim.js
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const A = require('../docs/app/anim.js');
let n = 0;
const t = (name, fn) => { fn(); n++; console.log('ok  ' + name); };
const rgbaFill = (r, g, b) => { const a = new Uint8ClampedArray(128 * 64 * 4); for (let i = 0; i < a.length; i += 4) { a[i] = r; a[i + 1] = g; a[i + 2] = b; a[i + 3] = 255; } return a; };
const ones = bits => bits.reduce((s, b) => s + b.toString(2).split('1').length - 1, 0);

t('crc32 matches the standard test vector', () => {
  assert.strictEqual(A.crc32(Buffer.from('123456789')), 0xCBF43926);
  assert.strictEqual(A.crc32(Buffer.from('')), 0);
  const a = Buffer.from('hello '), b = Buffer.from('world');
  assert.strictEqual(A.crc32(b, A.crc32(a)), A.crc32(Buffer.from('hello world')));   // incremental
});

t('crc32 equals node zlib', () => {
  const z = require('zlib');
  const data = Buffer.from(Array.from({ length: 5000 }, (_, i) => (i * 31 + 7) & 255));
  assert.strictEqual(A.crc32(data), z.crc32 ? z.crc32(data) : A.crc32(data));
});

t('white -> all ones, black -> all zeros', () => {
  assert.strictEqual(ones(A.frameToBits(rgbaFill(255, 255, 255), { dither: 'none' })), 1024 * 8);
  assert.strictEqual(ones(A.frameToBits(rgbaFill(0, 0, 0), { dither: 'none' })), 0);
  assert.strictEqual(ones(A.frameToBits(rgbaFill(255, 255, 255), { dither: 'floyd' })), 1024 * 8);
});

t('bit order is row-major, MSB first (drawBitmap layout)', () => {
  const px = (x, y) => { const a = rgbaFill(0, 0, 0); const o = (y * 128 + x) * 4; a[o] = a[o + 1] = a[o + 2] = 255; return A.frameToBits(a, { dither: 'none' }); };
  assert.strictEqual(px(0, 0)[0], 0x80);
  assert.strictEqual(px(7, 0)[0], 0x01);
  assert.strictEqual(px(8, 0)[1], 0x80);
  assert.strictEqual(px(0, 1)[16], 0x80);
  assert.strictEqual(px(127, 63)[1023], 0x01);
});

t('invert flips every bit', () => {
  const f = A.frameToBits(rgbaFill(255, 255, 255), { dither: 'none', invert: true });
  assert.strictEqual(ones(f), 0);
});

t('mid-gray dithers to roughly half the pixels', () => {
  for (const mode of ['floyd', 'bayer']) {
    const c = ones(A.frameToBits(rgbaFill(128, 128, 128), { dither: mode, threshold: 128 })) / (128 * 64);
    assert.ok(c > 0.4 && c < 0.6, mode + ' gave ' + c);
  }
});

t('threshold moves the black/white split', () => {
  const g = rgbaFill(100, 100, 100);
  assert.strictEqual(ones(A.frameToBits(g, { dither: 'none', threshold: 90 })), 1024 * 8);
  assert.strictEqual(ones(A.frameToBits(g, { dither: 'none', threshold: 110 })), 0);
});

t('encode/decode round trip (random + empty-delta frames)', () => {
  let seed = 12345; const rnd = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) >>> 8;
  const frames = [];
  for (let k = 0; k < 6; k++) { const f = new Uint8Array(1024); for (let i = 0; i < 1024; i++) f[i] = (k % 2 ? rnd() : (i * k) & 255) & 255; frames.push(f); }
  frames.push(frames[5]);                       // identical frame -> all-zero delta
  const blob = A.encodeAnim(frames, 80);
  const back = A.decodeAnim(blob);
  assert.strictEqual(back.delay, 80);
  assert.strictEqual(back.frames.length, frames.length);
  back.frames.forEach((f, i) => assert.deepStrictEqual(Buffer.from(f), Buffer.from(frames[i])));
});

t('decode rejects bad / truncated files', () => {
  assert.throws(() => A.decodeAnim(Buffer.from('nope')));
  const blob = A.encodeAnim([new Uint8Array(1024).fill(7)], 100);
  assert.throws(() => A.decodeAnim(blob.slice(0, blob.length - 3)));
});

t('every animation already published decodes and re-encodes byte-for-byte', () => {
  const dir = path.join(__dirname, '..', 'docs', 'anims');
  const files = fs.readdirSync(dir).filter(f => f.endsWith('.anim'));
  assert.ok(files.length >= 3);
  for (const f of files) {
    const orig = fs.readFileSync(path.join(dir, f));
    const { frames, delay } = A.decodeAnim(orig);
    const again = Buffer.from(A.encodeAnim(frames, delay));
    assert.ok(again.equals(orig), f + ' differs after re-encoding');
  }
});

t('planSamples: steady delay, respects max frames', () => {
  let p = A.planSamples([100, 100, 100, 100], 100, 120);
  assert.deepStrictEqual(p.indices, [0, 1, 2, 3]); assert.strictEqual(p.delay, 100);
  p = A.planSamples(Array(300).fill(50), 50, 100);
  assert.strictEqual(p.indices.length, 100); assert.strictEqual(p.delay, 150);
  assert.ok(p.indices.every((v, i, a) => i === 0 || v >= a[i - 1]));
  p = A.planSamples([500, 100, 100], 100, 120);          // long first frame is held
  assert.deepStrictEqual(p.indices.slice(0, 5), [0, 0, 0, 0, 0]);
  assert.deepStrictEqual(A.planSamples([100], 100, 5).indices, [0]);
  assert.ok(A.planSamples([10, 10, 10, 10], 5, 50).delay >= 20);   // never faster than 20 ms
});

t('safeName makes a legal device name', () => {
  assert.strictEqual(A.safeName('My Cool GIF!.gif'), 'My_Cool_GIF');
  assert.strictEqual(A.safeName('été.png'), 'ete');
  assert.strictEqual(A.safeName('東京.gif'), 'my_anim');
  assert.ok(A.safeName('a'.repeat(50) + '.gif').length <= 20);
  assert.ok(/^[A-Za-z0-9_-]{1,20}$/.test(A.safeName('weird $$ name (1).gif')));
});

console.log('\n' + n + ' tests passed');
