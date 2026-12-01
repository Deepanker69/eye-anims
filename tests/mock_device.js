// A fake EyeBot for testing the web app without Bluetooth hardware. Injected BEFORE the app scripts.
// It implements the same text protocol as the firmware (touch-to-pair with HELLO <token>, STATUS, LOC, GAMES, ...).
// state.touch decides what the "finger" does when the robot asks to allow a new phone: 'tap' | 'none'.
(function () {
  const SVC = '7e5a0001-eb0b-4a6e-9c1e-3d1f5c0e1a01', RX = '7e5a0002-eb0b-4a6e-9c1e-3d1f5c0e1a01',
        TX = '7e5a0003-eb0b-4a6e-9c1e-3d1f5c0e1a01';
  const state = window.__mock = {
    authed: false, phones: [], touch: 'tap', notify: true, battery: false, pmode: 1, wifion: true, nets: ['Mock Net'], pairPrompts: 0, commands: [], played: [],
    autoupdate: true, otaError: null, otaNewer: true, night: 1, nightfrom: 23, nightto: 7, connects: 0
  };
  const txListeners = [];
  let rxBuf = '';
  const dec = new TextDecoder();

  function notify(line) {
    if (cloud.viaCloud) return cloud.reply(line);
    const bytes = new TextEncoder().encode(line + '\n');
    for (let i = 0; i < bytes.length; i += 20) {
      const piece = bytes.slice(i, i + 20);
      const dv = new DataView(piece.buffer, piece.byteOffset, piece.byteLength);
      setTimeout(() => txListeners.forEach(f => f({ target: { value: dv } })), 0);
    }
  }

  function handle(line) {
    state.commands.push(line);
    const sp = line.indexOf(' ');
    const cmd = (sp < 0 ? line : line.slice(0, sp)).toUpperCase(), arg = sp < 0 ? '' : line.slice(sp + 1).trim();
    if (cmd === 'PING') return notify('PONG');
    if (cmd === 'HELLO') {
      if (state.authed) return notify('OK auth');
      if (!/^[A-Za-z0-9]{16,64}$/.test(arg)) return notify('ERR bad token');
      if (state.secure) {   // the phone pairs with encryption: number shown, robot tapped, link encrypted
        state.pairPrompts++;
        notify('EVT pair=confirm pin=042519');
        return setTimeout(() => { state.authed = true; notify('EVT pair=confirmed'); notify('EVT secure=1 bonds=1'); notify('OK auth'); }, 300);
      }
      if (state.phones.includes(arg)) { state.authed = true; return notify('OK auth'); }
      state.pairPrompts++;
      notify('EVT pair=wait');
      return setTimeout(() => {
        if (state.touch === 'tap') { state.phones.push(arg); state.authed = true; notify('EVT pair=ok phones=' + state.phones.length); notify('OK auth'); }
        else notify('EVT pair=refused');
      }, 300);
    }
    if (!state.authed && !cloud.viaCloud) return notify('ERR locked: send HELLO <token>');
    switch (cmd) {
      case 'STATUS': return notify('STATUS v=0.4.0 wifi=1 ssid=Mock Net ip=1.2.3.4 rssi=-50 mode=anim:eyes anims=3 nets=' + state.nets.length + ' city=Pune locsrc=manual bright=255 flip=0' +
        ' night=' + state.night + ' nightfrom=' + state.nightfrom + ' nightto=' + state.nightto + ' nightnow=0 phones=' + state.phones.length + ' notify=' + (state.notify ? 1 : 0) + ' notifyall=0 battery=' + (state.battery ? 1 : 0) + ' bat=' + (state.battery ? 76 : -1) + ' chg=0 claude=42,13,5 pmode=' + state.pmode + ' power=usb emode=0 mhz=160 wifion=' + (state.wifion ? 1 : 0) + ' bleon=1 brightbat=180 rest=10 resting=0 face=eyes' +
        ' touch=0 best_flappy=0 best_dino=0 games=2 heap=100000 up=5 sleep=45 asleep=0 autoupdate=' + (state.autoupdate ? 1 : 0) + ' part=app0 ota=valid');
      case 'LIST': return notify('LIST eyes,happy,love');
      case 'UNPAIR': state.phones = []; return notify('OK unpaired');
      case 'CLOUD': return notify('CLOUD on=1 state=2 code=' + state.linkCode);
      case 'LOC': {
        state.locs = (state.locs || []).concat(arg);
        if (arg.toUpperCase() === 'AUTO') { notify('OK loc auto'); return setTimeout(() => notify('EVT loc=auto city=Udaipur'), 60); }
        const parts = arg.split(',');
        return notify('OK loc ' + parts[2] + ' src=' + (parts[3] || 'manual'));
      }
      case 'NETS': return notify('NETS count=' + state.nets.length + ' list=' + state.nets.join('|'));
      case 'WIFI': { const n = arg.split('|')[0]; state.nets = [n].concat(state.nets.filter(x => x !== n)).slice(0, 3); notify('OK wifi saved, connecting'); return notify('NETS count=' + state.nets.length + ' list=' + state.nets.join('|')); }
      case 'FORGET': { if (!arg) state.nets = []; else state.nets = state.nets.filter(x => x !== arg); notify('OK wifi forgotten' + (arg ? ' ' + arg : '')); return notify('NETS count=' + state.nets.length + ' list=' + state.nets.join('|')); }
      case 'GAMES': return notify('GAMES flappy:Flappy:board,dino:Dino run:board,stack:Stack:cloud,heli:Heli Cave:cloud');
      case 'GAME': state.games = (state.games || []).concat(arg); return notify('OK game ' + arg);
      case 'WEATHER': return notify('WEATHER temp=31.2 feels=33.0 code=0 hum=40 wind=9.4 hi=35.1 lo=24.0 day=1 city=Pune');
      case 'PLAY': state.played.push(arg); return notify('OK play ' + arg);
      case 'SET': {
        const mm = /^(\w+) (\d+)$/.exec(arg);
        if (!mm) return notify('ERR use: SET <key> <value>');
        if (mm[1] === 'autoupdate') state.autoupdate = mm[2] === '1';
        if (['night', 'nightfrom', 'nightto'].includes(mm[1])) state[mm[1]] = +mm[2];
        if (mm[1] === 'notify' || mm[1] === 'battery') state[mm[1]] = mm[2] === '1';
        if (mm[1] === 'pmode') state.pmode = +mm[2];
        if (mm[1] === 'wifi') state.wifion = mm[2] === '1';
        return notify('OK ' + mm[1] + ' ' + mm[2]);
      }
      case 'UPDATE': {
        if (arg.toUpperCase() === 'CHECK') return notify('UPDATE current=0.4.0 available=' + (state.otaNewer ? '0.4.1' : '0.4.0') + ' newer=' + (state.otaNewer ? 1 : 0));
        if (state.otaError) { notify('OK updating'); return setTimeout(() => notify('ERR ota ' + state.otaError), 50); }
        notify('OK updating');
        const steps = ['EVT ota=start version=0.4.1 size=1461856', 'EVT ota=progress pct=25', 'EVT ota=progress pct=50', 'EVT ota=progress pct=75', 'EVT ota=done version=0.4.1'];
        steps.forEach((s, i) => setTimeout(() => notify(s), 80 * (i + 1)));
        return setTimeout(() => { state.rebooted = true; device.gatt.disconnect(); }, 80 * steps.length + 300);
      }
      default: return notify('OK');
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
  const service = {
    getCharacteristic: async u => {
      if (u === RX) return rx;
      if (u === TX) return tx;
      throw new DOMException('No characteristic found', 'NotFoundError');
    }
  };
  const server = { getPrimaryService: async u => { if (u === SVC) return service; throw new Error('no service'); } };
  const listeners = {};
  const device = {
    name: 'EyeBot-TEST',
    gatt: { connected: false, connect: async () => { device.gatt.connected = true; state.authed = false; state.connects++; rxBuf = ''; return server; }, disconnect() { device.gatt.connected = false; (listeners.gattserverdisconnected || []).forEach(f => f()); } },
    addEventListener: (ev, f) => { (listeners[ev] = listeners[ev] || []).push(f); }
  };
  Object.defineProperty(navigator, 'bluetooth', { value: { requestDevice: async () => device }, configurable: true });

  // ---- a fake MQTT broker + the robot's internet side (same encryption as the firmware, via docs/app/cloud.js) ----
  state.linkCode = 'EB1.AAECAwQFBgcICQoLDA0ODw';     // key bytes 0..15
  state.cloudCmds = [];
  const cloud = { viaCloud: false, socket: null, derived: null, out: Promise.resolve() };
  const te = new TextEncoder(), td = new TextDecoder();
  const mstr = x => { const b = te.encode(x); return [b.length >> 8, b.length & 255, ...b]; };
  const mpkt = (type, body) => { const l = []; let n = body.length; do { let x = n % 128; n = Math.floor(n / 128); if (n) x |= 128; l.push(x); } while (n); return new Uint8Array([type, ...l, ...body]); };
  cloud.reply = line => {
    const ws = cloud.socket, d = cloud.derived;
    if (!ws || !d) return;
    cloud.out = cloud.out.then(async () => {
      const p = await window.EyeCloud.seal(d, 'out', line);
      ws.deliver(mpkt(0x30, [...mstr(d.topicOut), ...p]));
    });
  };
  class FakeWS {
    constructor(url, proto) { this.url = url; this.proto = proto; cloud.socket = this; state.brokerUrl = url; setTimeout(() => this.onopen && this.onopen(), 5); }
    deliver(bytes) { setTimeout(() => this.onmessage && this.onmessage({ data: bytes.buffer }), 1); }
    close() { if (cloud.socket === this) cloud.socket = null; setTimeout(() => this.onclose && this.onclose(), 1); }
    async send(bytes) {
      bytes = new Uint8Array(bytes);
      const type = bytes[0] >> 4;
      let i = 1, mul = 1, len = 0, b;
      do { b = bytes[i++]; len += (b & 127) * mul; mul *= 128; } while (b & 128);
      const body = bytes.slice(i, i + len);
      if (type === 1) this.deliver(new Uint8Array([0x20, 2, 0, 0]));                 // CONNECT -> CONNACK
      else if (type === 8) {                                                        // SUBSCRIBE -> SUBACK
        cloud.derived = await window.EyeCloud.derive(window.EyeCloud.parseCode(state.linkCode));
        this.deliver(new Uint8Array([0x90, 3, body[0], body[1], 0]));
      } else if (type === 3) {                                                      // PUBLISH from the app
        const tl = (body[0] << 8) | body[1], topic = td.decode(body.slice(2, 2 + tl));
        const d = cloud.derived || await window.EyeCloud.derive(window.EyeCloud.parseCode(state.linkCode));
        if (topic !== d.topicIn) return;
        const qos = (bytes[0] >> 1) & 3;                                            // QoS 1: skip the packet id
        if (qos) state.qos1 = (state.qos1 || 0) + 1;
        const m = await window.EyeCloud.open(d, 'in', body.slice(2 + tl + (qos ? 2 : 0)));
        if (!m) return;
        state.cloudCmds.push(m.line);
        const w = m.line.split(' ')[0].toUpperCase();
        cloud.viaCloud = true;
        try {
          if (['WIFI', 'FORGET', 'SCRIPT', 'BLESIM', 'HELLO'].includes(w)) notify('ERR not allowed over the internet');
          else handle(m.line);
        } finally { cloud.viaCloud = false; }
      } else if (type === 14) this.close();                                         // DISCONNECT
    }
  }
  window.__eyeWebSocket = FakeWS;
})();
