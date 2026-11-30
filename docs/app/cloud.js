// EyeBot internet control: the app talks to the robot through a public MQTT broker (MQTT 3.1.1 over WebSocket),
// end-to-end encrypted, so it works in any browser (iPhone Safari too) and away from home.
//
// Link key K (16 bytes) comes from the robot: its "link code" QR (Info screen, 2nd page) = "EB1." + base64url(K),
// or the CLOUD command over Bluetooth. From K (same as firmware/eye_hub/cloud.ino):
//   topic id = hex(SHA-256("eyebot-topic|" + K)).slice(0, 20)   topics eyebot1/<id>/in (to robot), eyebot1/<id>/out
//   AES key  = SHA-256("eyebot-key|" + K)                        AES-256-GCM, 12-byte random nonce, AAD "in" / "out"
//   message  = nonce | ciphertext+tag ; plaintext = "<unix seconds> <text line>"
// The broker sees only random-looking topics and ciphertext. Old or replayed messages are refused on both sides.
(function (root) {
  const C = {};
  C.BROKER = 'wss://broker.hivemq.com:8884/mqtt';
  C.WINDOW_S = 300;
  const enc = new TextEncoder(), dec = new TextDecoder();
  const subtle = (root.crypto || globalThis.crypto).subtle;
  const rnd = n => (root.crypto || globalThis.crypto).getRandomValues(new Uint8Array(n));

  C.parseCode = function (code) {
    const m = /^EB1\.([A-Za-z0-9_-]{22})$/.exec(String(code || '').trim());
    if (!m) return null;
    const b = atob(m[1].replace(/-/g, '+').replace(/_/g, '/') + '==');
    if (b.length !== 16) return null;
    return Uint8Array.from(b, ch => ch.charCodeAt(0));
  };

  async function sha256(prefix, key) {
    const p = enc.encode(prefix), all = new Uint8Array(p.length + key.length);
    all.set(p); all.set(key, p.length);
    return new Uint8Array(await subtle.digest('SHA-256', all));
  }

  C.derive = async function (key) {
    const t = await sha256('eyebot-topic|', key), k = await sha256('eyebot-key|', key);
    const id = [...t].map(x => x.toString(16).padStart(2, '0')).join('').slice(0, 20);
    return { id, topicIn: 'eyebot1/' + id + '/in', topicOut: 'eyebot1/' + id + '/out',
      aes: await subtle.importKey('raw', k, 'AES-GCM', false, ['encrypt', 'decrypt']) };
  };

  C.seal = async function (d, aad, line, nowS) {
    const iv = rnd(12);
    const pt = enc.encode(Math.floor(nowS === undefined ? Date.now() / 1000 : nowS) + ' ' + line);
    const ct = new Uint8Array(await subtle.encrypt({ name: 'AES-GCM', iv, additionalData: enc.encode(aad), tagLength: 128 }, d.aes, pt));
    const out = new Uint8Array(12 + ct.length); out.set(iv); out.set(ct, 12);
    return out;
  };

  C.open = async function (d, aad, bytes) {   // -> {t, line} or null
    if (bytes.length < 12 + 16 + 2) return null;
    try {
      const pt = await subtle.decrypt({ name: 'AES-GCM', iv: bytes.slice(0, 12), additionalData: enc.encode(aad), tagLength: 128 }, d.aes, bytes.slice(12));
      const s = dec.decode(pt), sp = s.indexOf(' ');
      return sp > 0 ? { t: +s.slice(0, sp), line: s.slice(sp + 1) } : null;
    } catch (e) { return null; }
  };

  // ---- minimal MQTT 3.1.1 (QoS 0) ----
  function str(s) { const b = enc.encode(s); return [b.length >> 8, b.length & 255, ...b]; }
  function packet(type, body) {
    const len = [];
    let n = body.length;
    do { let x = n % 128; n = Math.floor(n / 128); if (n) x |= 128; len.push(x); } while (n);
    return new Uint8Array([type, ...len, ...body]);
  }

  // Connects and subscribes; onLine(text) gets every fresh, authentic line from the robot. Resolves when ready.
  // The robot keeps a persistent session, so commands sent while it is briefly offline (it pauses the link during
  // downloads) are queued by the broker: they go out with QoS 1. A slow broker gets one more try.
  C.connect = function (key, onLine, opts) {
    return C.connectOnce(key, onLine, opts).catch(e => (opts && opts.noRetry) ? Promise.reject(e) : C.connectOnce(key, onLine, opts));
  };
  C.connectOnce = function (key, onLine, opts) {
    opts = opts || {};
    const WS = opts.WebSocket || root.WebSocket || globalThis.WebSocket;
    return C.derive(key).then(d => new Promise((resolve, reject) => {
      const ws = new WS(opts.broker || C.BROKER, 'mqtt');
      ws.binaryType = 'arraybuffer';
      let buf = new Uint8Array(0), ready = false, ping = null, seen = [];
      const conn = { derived: d, closed: false };
      let pid = 1;
      const timer = setTimeout(() => { if (!ready) { try { ws.close(); } catch (e) {} reject(new Error('broker did not answer')); } }, opts.timeoutMs || 10000);
      ws.onopen = () => {
        const id = 'eyeapp-' + [...rnd(6)].map(x => x.toString(16).padStart(2, '0')).join('');
        ws.send(packet(0x10, [...str('MQTT'), 4, 0x02, 0, 60, ...str(id)]));
      };
      ws.onerror = () => { if (!ready) { clearTimeout(timer); reject(new Error('cannot reach the internet relay')); } };
      ws.onclose = () => { clearInterval(ping); conn.closed = true; if (conn.onclose) conn.onclose(); };
      ws.onmessage = async ev => {
        const add = new Uint8Array(ev.data), nb = new Uint8Array(buf.length + add.length);
        nb.set(buf); nb.set(add, buf.length); buf = nb;
        for (;;) {
          let mul = 1, len = 0, i = 1, b;
          do { if (i >= buf.length) return; b = buf[i++]; len += (b & 127) * mul; mul *= 128; } while (b & 128);
          if (buf.length < i + len) return;
          const type = buf[0] >> 4, body = buf.slice(i, i + len);
          buf = buf.slice(i + len);
          if (type === 2) {                                   // CONNACK
            if (body[1] !== 0) { clearTimeout(timer); reject(new Error('broker refused: ' + body[1])); return; }
            ws.send(packet(0x82, [0, 1, ...str(d.topicOut), 0]));
          } else if (type === 9) {                            // SUBACK
            ready = true; clearTimeout(timer);
            ping = setInterval(() => { try { ws.send(new Uint8Array([0xC0, 0])); } catch (e) {} }, 30000);
            resolve(conn);
          } else if (type === 3) {                            // PUBLISH (QoS 0)
            const tl = (body[0] << 8) | body[1], topic = dec.decode(body.slice(2, 2 + tl));
            if (topic !== d.topicOut) continue;
            const m = await C.open(d, 'out', body.slice(2 + tl));
            if (!m || Math.abs(m.t - Date.now() / 1000) > C.WINDOW_S) continue;
            const tag = [...body.slice(2 + tl, 2 + tl + 8)].join(',');
            if (seen.includes(tag)) continue;
            seen.push(tag); if (seen.length > 64) seen.shift();
            onLine(m.line);
          }
        }
      };
      conn.send = async line => {
        if (conn.closed) throw new Error('not connected');
        const payload = await C.seal(d, 'in', line);
        pid = pid % 65535 + 1;
        ws.send(packet(0x32, [...str(d.topicIn), pid >> 8, pid & 255, ...payload]));   // QoS 1 (PUBACK is ignored)
      };
      conn.sendRaw = (topic, payload) => ws.send(packet(0x30, [...str(topic), ...payload]));   // tests
      conn.close = () => { try { ws.send(new Uint8Array([0xE0, 0])); ws.close(); } catch (e) {} };
    }));
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = C;
  else root.EyeCloud = C;
})(typeof window !== 'undefined' ? window : globalThis);
