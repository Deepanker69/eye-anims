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
      // GAMES id:Title:board|cloud,...  (cloud games download when played and need the robot's Wi-Fi)
      case 'GAMES': return { type: 'games', games: rest.split(',').map(x => x.split(':')).filter(a => a.length === 3 && a[0])
        .map(([id, title, where]) => ({ id, title, cloud: where === 'cloud' })) };
      case 'UPDATE': return { type: 'update', data: P.parseKeyVals(rest) };
      case 'CLOUD': return { type: 'cloud', data: P.parseKeyVals(rest) };
      // NETS count=2 list=Home|Hotspot   (saved Wi-Fi networks, newest first)
      case 'NETS': { const d = P.parseKeyVals(rest); return { type: 'nets', list: (d.list || '').split('|').filter(Boolean) }; }
      case 'WEATHER': return { type: 'weather', data: P.parseKeyVals(rest) };
      case 'TIME': return { type: 'time', data: P.parseKeyVals(rest), text: rest };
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

  // Open-Meteo WMO weather codes -> emoji + words
  P.wxInfo = function (code) {
    code = +code;
    if (!(code >= 0)) return { emoji: '🌡️', text: 'Weather' };
    if (code === 0) return { emoji: '☀️', text: 'Clear' };
    if (code <= 2) return { emoji: '⛅', text: 'Partly cloudy' };
    if (code === 3) return { emoji: '☁️', text: 'Overcast' };
    if (code === 45 || code === 48) return { emoji: '🌫️', text: 'Fog' };
    if (code >= 51 && code <= 57) return { emoji: '🌦️', text: 'Drizzle' };
    if (code >= 61 && code <= 67) return { emoji: '🌧️', text: 'Rain' };
    if (code >= 71 && code <= 77) return { emoji: '❄️', text: 'Snow' };
    if (code >= 80 && code <= 82) return { emoji: '🌧️', text: 'Showers' };
    if (code === 85 || code === 86) return { emoji: '🌨️', text: 'Snow showers' };
    if (code >= 95) return { emoji: '⛈️', text: 'Thunderstorm' };
    return { emoji: '🌡️', text: 'Weather' };
  };

  // LOC command for the device: plain ASCII city name (the OLED font has no accents), max 16 chars.
  // src: 'gps' when the coordinates come from the phone's GPS; otherwise the robot treats it as picked by hand
  P.locCommand = function (lat, lon, name, src) {
    lat = Number(lat); lon = Number(lon);
    if (!isFinite(lat) || !isFinite(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180) throw new Error('Bad coordinates');
    let n = String(name || '').normalize('NFD').replace(/[̀-ͯ]/g, '').replace(/[^\x20-\x7E]/g, '').replace(/,/g, ' ').trim();
    if (n.length > 16) n = n.slice(0, 16).trim();
    if (!n) n = 'My city';
    return 'LOC ' + lat.toFixed(4) + ',' + lon.toFixed(4) + ',' + n + (src === 'gps' ? ',gps' : '');
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = P;
  else root.EyeProto = P;
})(typeof window !== 'undefined' ? window : globalThis);
