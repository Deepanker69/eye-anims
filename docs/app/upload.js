// "My animations": pick a GIF / image / video, preview it as it will look on the OLED, send it to the device.
(function () {
  const B = window.EyeBridge, A = window.EyeAnim, C = window.EyeConvert;
  if (!B || !A || !C) return;
  const $ = id => document.getElementById(id);
  const MAX_BYTES = 400000, WINDOW = 4096, CHUNK = 160;

  let file = null, loaded = null, loadedKey = '', result = null, previewTimer = null, busy = false, free = null;

  const ctx = $('upPreview').getContext('2d');
  const img = ctx.createImageData(A.W, A.H);

  function status(msg, bad) { const e = $('upStats'); e.textContent = msg; e.style.color = bad ? 'var(--bad)' : ''; }
  function sleep(ms) { return new Promise(r => setTimeout(r, ms)); }
  function debounce(fn, ms) { let t; return () => { clearTimeout(t); t = setTimeout(fn, ms); }; }
  const kb = n => (n / 1024).toFixed(n < 10240 ? 1 : 0) + ' KB';

  function opts() {
    return {
      fit: $('upFit').value, dither: $('upDither').value, threshold: +$('upThresh').value,
      invert: $('upInvert').checked, contrast: +$('upContrast').value / 100,
      delay: +$('upDelay').value || 0, maxFrames: +$('upMax').value || 120
    };
  }

  function validName() { return /^[A-Za-z0-9_-]{1,20}$/.test($('upName').value.trim()); }

  function refreshButtons() {
    const can = !!result && !busy;
    $('upDownload').disabled = !can;
    $('upSend').disabled = !(can && B.connected() && B.up() && validName() && result.bytes.length <= MAX_BYTES);
    $('upName').classList.toggle('bad', !validName());
  }

  function startPreview() {
    clearInterval(previewTimer);
    if (!result) return;
    let i = 0;
    const draw = () => {
      A.bitsToRGBA(result.frames[i % result.frames.length], img.data);
      ctx.putImageData(img, 0, 0);
      i++;
    };
    draw();
    if (result.frames.length > 1) previewTimer = setInterval(draw, Math.max(20, result.delay));
  }

  function convertNow() {
    if (!loaded) return;
    try {
      const r = C.convert(loaded, opts());
      result = { frames: r.frames, delay: r.delay, bytes: A.encodeAnim(r.frames, r.delay) };
      const n = result.bytes.length;
      let msg = r.frames.length + ' frame' + (r.frames.length === 1 ? '' : 's') + ' · ' + r.delay + ' ms each · ' + kb(n);
      let bad = false;
      if (n > MAX_BYTES) { msg += '  — too big (max ' + kb(MAX_BYTES) + '). Lower the frame count.'; bad = true; }
      else if (free != null && n + 8192 > free) { msg += '  — more than the free space on the device (' + kb(free) + ')'; bad = true; }
      status(msg, bad);
      startPreview();
    } catch (e) { result = null; status(e.message, true); }
    refreshButtons();
  }
  const convertSoon = debounce(convertNow, 160);

  async function reload(force) {
    if (!file) return;
    const key = file.name + '|' + file.size + '|' + file.lastModified + '|' + $('upFit').value;
    if (force || key !== loadedKey) {
      status('Reading frames...'); result = null; refreshButtons();
      try {
        loaded = await C.load(file, { fit: $('upFit').value, onProgress: p => status('Reading frames... ' + Math.round(p * 100) + '%') });
        loadedKey = key;
      } catch (e) { loaded = null; status(e.message, true); return; }
    }
    convertNow();
  }

  // ---- talking to the device ----
  function waitFor(pred, ms) {
    return new Promise((resolve, reject) => {
      const t = setTimeout(() => { B.bus.removeEventListener('msg', h); reject(new Error('The device did not answer in time')); }, ms);
      function h(e) { if (pred(e.detail)) { clearTimeout(t); B.bus.removeEventListener('msg', h); resolve(e.detail); } }
      B.bus.addEventListener('msg', h);
    });
  }

  async function sendAnim(name, bytes, onProgress) {
    const up = B.up();
    if (!up) throw new Error('This firmware has no upload support. Update the device first.');
    const crc = A.crc32(bytes).toString(16).padStart(8, '0');
    let acked = 0;
    const onAck = e => { if (e.detail.type === 'ack') acked = e.detail.n; };
    B.bus.addEventListener('msg', onAck);
    B.pausePoll(true);
    try {
      const ready = waitFor(m => (m.type === 'ok' && m.text === 'up ready') || m.type === 'err', 8000);
      await B.send('UP ' + name + ' ' + bytes.length + ' ' + crc, true);
      const r = await ready;
      if (r.type === 'err') throw new Error(r.text);
      const done = waitFor(m => (m.type === 'event' && m.data.upload === 'ok') || (m.type === 'err' && /upload|crc|flash|space|rename/.test(m.text)), 60000);
      done.catch(() => {});
      let sent = 0, lastProgress = Date.now();
      while (sent < bytes.length) {
        let stall = Date.now();
        while (sent - acked >= WINDOW) {
          await sleep(15);
          if (Date.now() - stall > 15000) throw new Error('Upload stalled');
        }
        const piece = bytes.subarray(sent, sent + CHUNK);
        await B.queue(() => up.writeValueWithoutResponse ? up.writeValueWithoutResponse(piece) : up.writeValue(piece));
        sent += piece.length;
        if (Date.now() - lastProgress > 80) { lastProgress = Date.now(); onProgress(sent / bytes.length); }
      }
      onProgress(1);
      const fin = await done;
      if (fin.type === 'err') throw new Error(fin.text);
    } finally {
      B.bus.removeEventListener('msg', onAck);
      B.pausePoll(false);
    }
  }

  async function onSend() {
    if (!result || busy) return;
    const name = $('upName').value.trim();
    busy = true; refreshButtons();
    $('upBar').hidden = false; $('upBar').value = 0;
    try {
      await sendAnim(name, result.bytes, p => { $('upBar').value = p; status('Sending… ' + Math.round(p * 100) + '%'); });
      B.toast('Uploaded “' + name + '” 🎉'); B.confetti(120);
      B.send('FILES', true); B.send('LIST', true); B.send('PLAY ' + name, true);
      convertNow();
    } catch (e) {
      B.toast(e.message); status(e.message, true);
      B.send('UPABORT', true);
    } finally {
      busy = false; $('upBar').hidden = true; refreshButtons();
    }
  }

  function onDownload() {
    if (!result) return;
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([result.bytes], { type: 'application/octet-stream' }));
    a.download = ($('upName').value.trim() || 'my_anim') + '.anim';
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 4000);
  }

  // ---- what is stored on the device ----
  function renderFiles(d) {
    const total = +d.total || 0, used = +d.used || 0;
    free = total ? total - used : null;
    $('upStorage').value = total ? used / total : 0;
    $('upStorageText').textContent = total ? kb(used) + ' used of ' + kb(total) : '';
    const box = $('upList'); box.textContent = '';
    const items = (d.list || '').split(',').filter(Boolean).map(x => { const [n, s] = x.split(':'); return { n, s: +s }; });
    if (!items.length) { box.innerHTML = '<span class="sub">Nothing stored on the device yet.</span>'; return; }
    for (const it of items) {
      const row = document.createElement('div'); row.className = 'frow';
      const name = document.createElement('span'); name.textContent = '💾 ' + it.n + '  ·  ' + kb(it.s);
      const play = document.createElement('button'); play.textContent = '▶'; play.title = 'Play'; play.onclick = () => B.send('PLAY ' + it.n);
      const del = document.createElement('button'); del.textContent = '🗑'; del.className = 'danger'; del.title = 'Delete';
      del.onclick = () => { if (confirm('Delete “' + it.n + '” from the device?')) { B.send('DELETE ' + it.n); setTimeout(() => B.send('FILES', true), 1200); } };
      row.append(name, play, del);
      box.appendChild(row);
    }
    if (result) convertNow();
  }

  // ---- wiring ----
  $('upPick').onclick = () => $('upFile').click();
  $('upFile').onchange = () => {
    file = $('upFile').files[0] || null;
    if (!file) return;
    $('upName').value = A.safeName(file.name);
    $('upFileName').textContent = file.name;
    reload(true);
  };
  $('upFit').onchange = () => reload(false);
  for (const id of ['upDither', 'upInvert']) $(id).onchange = convertSoon;
  for (const id of ['upThresh', 'upContrast']) $(id).oninput = convertSoon;
  for (const id of ['upDelay', 'upMax']) $(id).oninput = convertSoon;
  $('upName').oninput = refreshButtons;
  $('upSend').onclick = onSend;
  $('upDownload').onclick = onDownload;

  const drop = $('upDrop');
  drop.addEventListener('dragover', e => { e.preventDefault(); drop.classList.add('over'); });
  drop.addEventListener('dragleave', () => drop.classList.remove('over'));
  drop.addEventListener('drop', e => {
    e.preventDefault(); drop.classList.remove('over');
    if (e.dataTransfer.files[0]) { $('upFile').files = e.dataTransfer.files; $('upFile').onchange(); }
  });

  B.bus.addEventListener('conn', e => {
    if (!e.detail) { free = null; $('upStorage').value = 0; $('upStorageText').textContent = ''; $('upList').textContent = ''; }
    refreshButtons();
  });
  B.bus.addEventListener('msg', e => {
    const m = e.detail;
    if (m.type === 'files') renderFiles(m.data);
    else if (m.type === 'ok' && m.text === 'auth') { B.send('FILES', true); refreshButtons(); }
    else if (m.type === 'ok' && /^deleted/.test(m.text)) B.send('FILES', true);
  });
  if (B.http) status('Sending animations needs Bluetooth for now (Chrome on Android/PC, or Bluefy on iPhone). Preview and “Save .anim file” still work here.');
  refreshButtons();
})();
