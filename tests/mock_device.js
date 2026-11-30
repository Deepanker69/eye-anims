// A fake EyeBot for testing the web app without Bluetooth hardware. Injected BEFORE the app scripts.
// It implements the same text protocol as the firmware (touch-to-pair with HELLO <token>, STATUS, LOC, GAMES, ...).
// state.touch decides what the "finger" does when the robot asks to allow a new phone: 'tap' | 'none'.
(function () {
  const SVC = '7e5a0001-eb0b-4a6e-9c1e-3d1f5c0e1a01', RX = '7e5a0002-eb0b-4a6e-9c1e-3d1f5c0e1a01',
        TX = '7e5a0003-eb0b-4a6e-9c1e-3d1f5c0e1a01';
  const state = window.__mock = {
    authed: false, phones: [], touch: 'tap', pairPrompts: 0, commands: [], played: [],
    autoupdate: true, otaError: null, otaNewer: true, night: 1, nightfrom: 23, nightto: 7, connects: 0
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
    if (!state.authed) return notify('ERR locked: send HELLO <token>');
    switch (cmd) {
      case 'STATUS': return notify('STATUS v=0.4.0 wifi=1 ssid=Mock Net ip=1.2.3.4 rssi=-50 mode=anim:eyes anims=3 city=Pune locsrc=manual bright=255 flip=0' +
        ' night=' + state.night + ' nightfrom=' + state.nightfrom + ' nightto=' + state.nightto + ' nightnow=0 phones=' + state.phones.length +
        ' touch=0 best_flappy=0 best_dino=0 games=2 heap=100000 up=5 sleep=45 asleep=0 autoupdate=' + (state.autoupdate ? 1 : 0) + ' part=app0 ota=valid');
      case 'LIST': return notify('LIST eyes,happy,love');
      case 'UNPAIR': state.phones = []; return notify('OK unpaired');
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
      case 'SET': {
        const mm = /^(\w+) (\d+)$/.exec(arg);
        if (!mm) return notify('ERR use: SET <key> <value>');
        if (mm[1] === 'autoupdate') state.autoupdate = mm[2] === '1';
        if (['night', 'nightfrom', 'nightto'].includes(mm[1])) state[mm[1]] = +mm[2];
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
})();
