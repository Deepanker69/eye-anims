// EyeBot text protocol helpers (shared by the web app and the node tests).
(function (root) {
  const P = {};

  // "STATUS v=0.2.0 wifi=1 ssid=My Home ip=1.2.3.4 ..."  ->  {v:"0.2.0", wifi:"1", ssid:"My Home", ...}
  // Values may contain spaces (SSIDs do), so a value runs until the next " key=".
  P.parseKeyVals = function (s) {
    const out = {};
    const re = /([A-Za-z_]+)=(.*?)(?=\s+[A-Za-z_]+=|$)/g;
    let m;
    while ((m = re.exec(s)) !== null) out[m[1]] = m[2];
    return out;
  };

  // Turn one device line into a typed message.
  P.parseLine = function (line) {
    line = line.trim();
    if (!line) return null;
    const sp = line.indexOf(' ');
    const head = sp < 0 ? line : line.slice(0, sp);
    const rest = sp < 0 ? '' : line.slice(sp + 1);
    switch (head) {
      case 'STATUS': return { type: 'status', data: P.parseKeyVals(rest) };
      case 'LIST': return { type: 'list', names: rest.split(',').map(x => x.trim()).filter(Boolean) };
      case 'EVT': return { type: 'event', data: P.parseKeyVals(rest), raw: rest };
      case 'OK': return { type: 'ok', text: rest };
      case 'ERR': return { type: 'err', text: rest };
      case 'PONG': return { type: 'pong' };
      default: return { type: 'info', text: line };
    }
  };

  // Splits streamed text into complete lines. Returns {lines, rest}.
  P.splitLines = function (buffer) {
    const parts = buffer.split('\n');
    const rest = parts.pop();
    return { lines: parts.map(l => l.replace(/\r$/, '')), rest };
  };

  // Split a command into BLE-sized writes (20 bytes works on every phone).
  P.chunk = function (str, size) {
    size = size || 20;
    const bytes = new TextEncoder().encode(str);
    const out = [];
    for (let i = 0; i < bytes.length; i += size) out.push(bytes.slice(i, i + size));
    return out;
  };

  // Wi-Fi command. Rejects things the firmware can't take.
  P.wifiCommand = function (ssid, pass) {
    if (!ssid) throw new Error('Enter the Wi-Fi name');
    if (ssid.includes('|') || /[\r\n]/.test(ssid + pass)) throw new Error('Name/password contains an unsupported character');
    if (pass.length > 63) throw new Error('Password is too long');
    const cmd = 'WIFI ' + ssid + '|' + pass;
    if (new TextEncoder().encode(cmd).length > 150) throw new Error('Name + password too long');
    return cmd;
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = P;
  else root.EyeProto = P;
})(typeof window !== 'undefined' ? window : globalThis);
