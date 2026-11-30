// A fake EyeBot for testing the web app without Bluetooth hardware. Injected BEFORE the app scripts.
// It implements the same text protocol as the firmware (PIN lock, UP/ACK upload with CRC check, FILES, ...).
(function () {
  const SVC = '7e5a0001-eb0b-4a6e-9c1e-3d1f5c0e1a01', RX = '7e5a0002-eb0b-4a6e-9c1e-3d1f5c0e1a01',
        TX = '7e5a0003-eb0b-4a6e-9c1e-3d1f5c0e1a01', UP = '7e5a0004-eb0b-4a6e-9c1e-3d1f5c0e1a01';
  const state = window.__mock = {
    authed: false, pin: '102608', files: {}, up: null, uploads: [], commands: [], played: [], maxWriteLen: 0, chunks: 0,
    hasUpload: true, autoupdate: true, otaError: null, otaNewer: true
  };
  const txListeners = [];
  let rxBuf = '';
  const dec = new TextDecoder();

  function notify(line) {
    const bytes = new TextEncoder().encode(line + '\n');
    for (let i = 0; i < bytes.length; i += 20) {
      const piece = bytes.slice(i, i + 20);
      const dv = new DataView(piece.buffer, piece.byteOffset, piece.byteLength);
      setTimeout(() => txListeners.forEach(f => f({ target: { value: dv } })), 0);
    }
  }
  const filesLine = () => {
    const used = Object.values(state.files).reduce((s, b) => s + b.length, 8192);
    return 'FILES total=983040 used=' + used + ' list=' + Object.entries(state.files).map(([n, b]) => n + ':' + b.length).join(',');
  };

  function handle(line) {
    state.commands.push(line);
    const sp = line.indexOf(' ');
    const cmd = (sp < 0 ? line : line.slice(0, sp)).toUpperCase(), arg = sp < 0 ? '' : line.slice(sp + 1).trim();
    if (cmd === 'PING') return notify('PONG');
    if (cmd === 'AUTH') {
      if (arg === state.pin) { state.authed = true; return notify('OK auth'); }
      return notify('ERR bad pin');
    }
    if (!state.authed) return notify('ERR locked: send AUTH <pin>');
    switch (cmd) {
      case 'STATUS': return notify('STATUS v=0.4.0 wifi=1 ssid=Mock Net ip=1.2.3.4 rssi=-50 mode=anim:a anims=3 default=a city=Pune locsrc=manual bright=255 flip=0 loops=2 touch=0 best_flappy=0 best_dino=0 games=2 heap=100000 up=5 sleep=45 asleep=0 autoupdate=' + (state.autoupdate ? 1 : 0) + ' part=app0 ota=valid');
      case 'LIST': return notify('LIST a,b,' + Object.keys(state.files).join(','));
      case 'FILES': return notify(filesLine());
      case 'LOC': {
        state.locs = (state.locs || []).concat(arg);
        if (arg.toUpperCase() === 'AUTO') { notify('OK loc auto'); return setTimeout(() => notify('EVT loc=auto city=Udaipur'), 60); }
        const parts = arg.split(',');
        return notify('OK loc ' + parts[2] + ' src=' + (parts[3] || 'manual'));
      }
      case 'GAMES': return notify('GAMES flappy:Flappy:board,dino:Dino run:board,stack:Stack:cloud,heli:Heli Cave:cloud');
      case 'GAME': state.games = (state.games || []).concat(arg); return notify('OK game ' + arg);
      case 'WEATHER': return notify('WEATHER temp=31.2 feels=33.0 code=0 hum=40 wind=9.4 hi=35.1 lo=24.0 day=1 city=Pune');
      case 'PLAY': state.played.push(arg); return notify('OK play ' + arg);
      case 'DELETE': if (state.files[arg]) { delete state.files[arg]; return notify('OK deleted ' + arg); } return notify('ERR no such file');
      case 'SET': {
        const mm = /^autoupdate (\d)$/.exec(arg);
        if (mm) { state.autoupdate = mm[1] === '1'; return notify('OK autoupdate ' + mm[1]); }
        return notify('OK');
      }
      case 'UPDATE': {
        if (arg.toUpperCase() === 'CHECK') return notify('UPDATE current=0.4.0 available=' + (state.otaNewer ? '0.4.1' : '0.4.0') + ' newer=' + (state.otaNewer ? 1 : 0));
        if (state.otaError) { notify('OK updating'); return setTimeout(() => notify('ERR ota ' + state.otaError), 50); }
        notify('OK updating');
        const steps = ['EVT ota=start version=0.4.1 size=1461856', 'EVT ota=progress pct=25', 'EVT ota=progress pct=50', 'EVT ota=progress pct=75', 'EVT ota=done version=0.4.1'];
        steps.forEach((s, i) => setTimeout(() => notify(s), 80 * (i + 1)));
        return setTimeout(() => { state.rebooted = true; device.gatt.disconnect(); }, 80 * steps.length + 300);
      }
      case 'UPABORT': state.up = null; return notify('OK upload aborted');
      case 'UP': {
        const m = /^(\S+) (\d+) ([0-9a-f]+)$/i.exec(arg);
        if (!m) return notify('ERR use: UP <name> <size> <crc32hex>');
        if (!/^[A-Za-z0-9_-]{1,20}$/.test(m[1])) return notify('ERR name: 1-20 letters, digits, - or _');
        state.up = { name: m[1], size: +m[2], crc: parseInt(m[3], 16), parts: [], got: 0, lastAck: 0 };
        return notify('OK up ready');
      }
      default: return notify('OK');
    }
  }

  function onUpData(data) {
    const u = state.up;
    state.chunks++; state.maxWriteLen = Math.max(state.maxWriteLen, data.length);
    if (!u || !state.authed) return;
    u.parts.push(Uint8Array.from(data)); u.got += data.length;
    if (u.got - u.lastAck >= 1024 && u.got < u.size) { u.lastAck = u.got; notify('ACK ' + u.got); }
    if (u.got >= u.size) {
      const all = new Uint8Array(u.got); let o = 0;
      for (const p of u.parts) { all.set(p, o); o += p.length; }
      state.up = null;
      if ((state.crc || window.EyeAnim.crc32)(all) !== u.crc) return notify('ERR upload crc mismatch');
      state.files[u.name] = all; state.uploads.push({ name: u.name, bytes: all });
      notify('ACK ' + u.got);
      notify('EVT upload=ok name=' + u.name + ' bytes=' + u.got);
    }
  }

  const asBytes = d => (d instanceof Uint8Array ? d : new Uint8Array(d.buffer ? d.buffer : d));
  const rx = {
    writeValueWithResponse: async d => {
      rxBuf += dec.decode(asBytes(d));
      let i;
      while ((i = rxBuf.indexOf('\n')) >= 0) { const l = rxBuf.slice(0, i).trim(); rxBuf = rxBuf.slice(i + 1); if (l) handle(l); }
    }
  };
  const tx = {
    startNotifications: async () => tx,
    addEventListener: (ev, f) => { if (ev === 'characteristicvaluechanged') txListeners.push(f); }
  };
  const up = { writeValueWithoutResponse: async d => onUpData(asBytes(d)) };
  const service = {
    getCharacteristic: async u => {
      if (u === RX) return rx;
      if (u === TX) return tx;
      if (u === UP && state.hasUpload) return up;
      throw new DOMException('No characteristic found', 'NotFoundError');
    }
  };
  const server = { getPrimaryService: async u => { if (u === SVC) return service; throw new Error('no service'); } };
  const listeners = {};
  const device = {
    name: 'EyeBot-TEST',
    gatt: { connected: false, connect: async () => { device.gatt.connected = true; state.authed = false; rxBuf = ''; state.up = null; return server; }, disconnect() { device.gatt.connected = false; (listeners.gattserverdisconnected || []).forEach(f => f()); } },
    addEventListener: (ev, f) => { (listeners[ev] = listeners[ev] || []).push(f); }
  };
  Object.defineProperty(navigator, 'bluetooth', { value: { requestDevice: async () => device }, configurable: true });
})();
