// "Updates" card: shows the firmware version, checks for a newer signed release and installs it over Wi-Fi.
(function () {
  const B = window.EyeBridge;
  if (!B) return;
  const $ = id => document.getElementById(id);
  let busy = false, newer = false;

  function msg(text, bad) { const e = $('otaMsg'); e.textContent = text; e.style.color = bad ? 'var(--bad)' : ''; }
  function buttons() {
    const on = B.connected();
    $('otaCheck').disabled = !on || busy;
    $('otaInstall').disabled = !on || busy || !newer;
    $('otaAuto').disabled = !on;
  }

  B.bus.addEventListener('conn', e => {
    if (!e.detail) { newer = false; $('otaBar').hidden = true; if (busy) msg('Device restarted. Reconnect in a few seconds.'); busy = false; $('otaVer').textContent = '-'; }
    buttons();
  });

  B.bus.addEventListener('msg', e => {
    const m = e.detail;
    if (m.type === 'status') {
      const d = m.data;
      $('otaVer').textContent = 'v' + d.v + (d.part ? ' · slot ' + d.part : '') + (d.ota === 'pending' ? ' · confirming…' : '');
      if (d.autoupdate !== undefined) $('otaAuto').checked = d.autoupdate === '1';
    } else if (m.type === 'update') {
      newer = m.data.newer === '1';
      msg(newer ? 'Update available: ' + m.data.available + ' (you have ' + m.data.current + ')' : 'You are on the latest version (' + m.data.current + ').');
      buttons();
    } else if (m.type === 'ok' && m.text === 'up to date') {
      newer = false; msg('You are on the latest version.'); buttons();
    } else if (m.type === 'event' && m.data.ota) {
      const o = m.data.ota;
      if (o === 'start') { busy = true; $('otaBar').hidden = false; $('otaBar').value = 0; msg('Downloading ' + m.data.version + '… keep the device powered.'); }
      else if (o === 'progress') { $('otaBar').value = (+m.data.pct || 0) / 100; msg('Downloading… ' + m.data.pct + '%'); }
      else if (o === 'done') { msg('Installed ' + m.data.version + '. The device is restarting…'); B.toast('Update installed 🎉'); B.confetti(150); }
      else if (o === 'validated') { B.toast('New firmware confirmed ✅'); }
      buttons();
    } else if (m.type === 'err' && /^ota /.test(m.text)) {
      busy = false; $('otaBar').hidden = true;
      msg('Update failed: ' + m.text.slice(4), true);
      B.toast('Update failed');
      buttons();
    }
  });

  $('otaCheck').onclick = () => { msg('Checking…'); B.send('UPDATE CHECK'); };
  $('otaInstall').onclick = () => {
    if (!confirm('Install the update now? Keep the device powered. It restarts when done (about a minute).')) return;
    busy = true; $('otaBar').hidden = false; $('otaBar').value = 0; msg('Starting…'); buttons();
    B.send('UPDATE');
  };
  $('otaAuto').onchange = () => B.send('SET autoupdate ' + ($('otaAuto').checked ? 1 : 0));
  buttons();
})();
