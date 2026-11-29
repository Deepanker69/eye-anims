// EyeBot animation toolkit (pure functions, no DOM): shared by the web app and the node tests.
//   frame  = 1024 bytes, 128x64, 1 bit per pixel, row-major, MSB first (what Adafruit drawBitmap expects)
//   .anim  = "ANIM" + u16 frames + u16 delay(ms) + per frame: (frame XOR previous frame), run-length coded
//            (0x00 N = N zero bytes, any other byte = literal)  -- identical to tools/convert.py
(function (root) {
  const A = {};
  const W = 128, H = 64, FRAME_BYTES = 1024;
  A.W = W; A.H = H; A.FRAME_BYTES = FRAME_BYTES;

  let table = null;
  A.crc32 = function (bytes, crc) {
    if (!table) {
      table = new Uint32Array(256);
      for (let n = 0; n < 256; n++) {
        let c = n;
        for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1);
        table[n] = c >>> 0;
      }
    }
    let c = ((crc || 0) ^ 0xFFFFFFFF) >>> 0;
    for (let i = 0; i < bytes.length; i++) c = table[(c ^ bytes[i]) & 0xFF] ^ (c >>> 8);
    return (c ^ 0xFFFFFFFF) >>> 0;
  };

  const BAYER4 = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]];

  // rgba: 128*64*4 bytes. opts: {dither:'floyd'|'bayer'|'none', threshold:0..255, invert, contrast, brightness}
  A.frameToBits = function (rgba, opts) {
    opts = opts || {};
    const thr = opts.threshold == null ? 128 : opts.threshold;
    const contrast = opts.contrast == null ? 1 : opts.contrast;
    const bright = opts.brightness || 0;
    const mode = opts.dither || 'floyd';
    const lum = new Float32Array(W * H);
    for (let i = 0; i < W * H; i++) {
      const o = i * 4;
      let l = 0.299 * rgba[o] + 0.587 * rgba[o + 1] + 0.114 * rgba[o + 2];
      l = (l - 128) * contrast + 128 + bright;
      lum[i] = l < 0 ? 0 : l > 255 ? 255 : l;
    }
    const on = new Uint8Array(W * H);
    if (mode === 'floyd') {
      for (let y = 0; y < H; y++) {
        for (let x = 0; x < W; x++) {
          const i = y * W + x, old = lum[i], v = old >= thr ? 255 : 0, err = old - v;
          on[i] = v ? 1 : 0;
          if (x + 1 < W) lum[i + 1] += err * 7 / 16;
          if (y + 1 < H) {
            if (x > 0) lum[i + W - 1] += err * 3 / 16;
            lum[i + W] += err * 5 / 16;
            if (x + 1 < W) lum[i + W + 1] += err * 1 / 16;
          }
        }
      }
    } else if (mode === 'bayer') {
      for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
        const t = (BAYER4[y & 3][x & 3] + 0.5) / 16 * 255 + (thr - 128);
        on[y * W + x] = lum[y * W + x] > t ? 1 : 0;
      }
    } else {
      for (let i = 0; i < W * H; i++) on[i] = lum[i] >= thr ? 1 : 0;
    }
    const out = new Uint8Array(FRAME_BYTES);
    for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
      let bit = on[y * W + x];
      if (opts.invert) bit ^= 1;
      if (bit) out[y * (W / 8) + (x >> 3)] |= 0x80 >> (x & 7);
    }
    return out;
  };

  A.bitsToRGBA = function (bits, out, onC, offC) {
    onC = onC || [225, 238, 255]; offC = offC || [10, 14, 28];
    for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
      const on = bits[y * (W / 8) + (x >> 3)] & (0x80 >> (x & 7));
      const o = (y * W + x) * 4, c = on ? onC : offC;
      out[o] = c[0]; out[o + 1] = c[1]; out[o + 2] = c[2]; out[o + 3] = 255;
    }
    return out;
  };

  A.encodeAnim = function (frames, delayMs) {
    if (!frames.length || frames.length > 65535) throw new Error('Need 1..65535 frames');
    delayMs = Math.max(1, Math.min(65535, Math.round(delayMs)));
    const out = [65, 78, 73, 77, frames.length & 255, frames.length >> 8, delayMs & 255, delayMs >> 8]; // "ANIM"
    let prev = new Uint8Array(FRAME_BYTES);
    for (const f of frames) {
      if (f.length !== FRAME_BYTES) throw new Error('Frame must be 1024 bytes');
      let i = 0;
      while (i < FRAME_BYTES) {
        const d = f[i] ^ prev[i];
        if (d === 0) {
          let j = i;
          while (j < FRAME_BYTES && (f[j] ^ prev[j]) === 0 && j - i < 255) j++;
          out.push(0, j - i);
          i = j;
        } else { out.push(d); i++; }
      }
      prev = f;
    }
    return Uint8Array.from(out);
  };

  A.decodeAnim = function (bytes) {
    if (bytes.length < 8 || bytes[0] !== 65 || bytes[1] !== 78 || bytes[2] !== 73 || bytes[3] !== 77) throw new Error('Not an ANIM file');
    const count = bytes[4] | (bytes[5] << 8), delay = bytes[6] | (bytes[7] << 8);
    const frames = [];
    let prev = new Uint8Array(FRAME_BYTES), pos = 8;
    for (let k = 0; k < count; k++) {
      const cur = new Uint8Array(FRAME_BYTES);
      let n = 0;
      while (n < FRAME_BYTES) {
        if (pos >= bytes.length) throw new Error('Truncated file');
        const b = bytes[pos++];
        if (b === 0) { if (pos >= bytes.length) throw new Error('Truncated file'); n += bytes[pos++]; }
        else cur[n++] = b;
      }
      if (n !== FRAME_BYTES) throw new Error('Corrupt frame');
      const f = new Uint8Array(FRAME_BYTES);
      for (let i = 0; i < FRAME_BYTES; i++) f[i] = cur[i] ^ prev[i];
      frames.push(f); prev = f;
    }
    return { frames, delay };
  };

  // Choose which source frames to keep so playback runs at one steady delay.
  // durations: per-source-frame display time in ms. Returns {indices, delay}.
  A.planSamples = function (durations, stepMs, maxFrames) {
    stepMs = Math.max(20, stepMs || 100);
    maxFrames = Math.max(1, maxFrames || 120);
    if (durations.length <= 1) return { indices: [0], delay: Math.round(stepMs) };
    const cum = []; let total = 0;
    for (const d of durations) { total += Math.max(1, d); cum.push(total); }
    let n = Math.max(1, Math.round(total / stepMs));
    if (n > maxFrames) { n = maxFrames; stepMs = total / n; }
    const indices = [];
    let idx = 0;
    for (let k = 0; k < n; k++) {
      const t = (k + 0.5) * stepMs;
      while (idx < cum.length - 1 && cum[idx] <= t) idx++;
      indices.push(idx);
    }
    return { indices, delay: Math.max(20, Math.min(65535, Math.round(stepMs))) };
  };

  A.safeName = function (filename) {
    const base = String(filename || '').replace(/\.[^.]*$/, '').normalize('NFD').replace(/[̀-ͯ]/g, '');
    const n = base.replace(/[^A-Za-z0-9_-]+/g, '_').replace(/^_+|_+$/g, '').slice(0, 20);
    return n || 'my_anim';
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = A;
  else root.EyeAnim = A;
})(typeof window !== 'undefined' ? window : globalThis);
