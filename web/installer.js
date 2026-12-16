// SPDX-License-Identifier: GPL-3.0-only
// SwitchWaker — original project concept and development: Benedikt Hübschen (BRUNOsys).
// See NOTICE for third-party HID attribution and prior Apache-2.0 grants.
'use strict';
(async () => {
  const $ = id => document.getElementById(id);
  const version = $('version'), status = $('status'), installer = $('installer');
  try {
    const response = await fetch('firmware.json', {cache: 'no-store'});
    if (!response.ok) throw new Error('Release metadata unavailable');
    const data = await response.json();
    const stable = /^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$/.test(data.version);
    if (!stable && !/^dev-[0-9a-f]{12}$/.test(data.version)) throw new Error('Invalid release version');
    if (data.chip !== 'esp32' || data.app_offset !== '0x10000' || !/^[0-9a-f]{40}$/.test(data.commit) || !/^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(data.repository)) throw new Error('Invalid release metadata');
    const label = stable ? `v${data.version}` : data.version;
    const base = `firmware/${label}/`;
    version.textContent = label;
    $('factory-download').href = base + 'SwitchWaker-full.bin';
    $('app-download').href = base + 'SwitchWaker-app.bin';
    $('checksums-download').href = base + 'SHA256SUMS.txt';
    $('update-command').textContent = `esptool --chip esp32 --port PORT write-flash ${data.app_offset} SwitchWaker-app.bin`;
    $('source-code').href = `https://github.com/${data.repository}/tree/${data.commit}`;
    $('license').href = base + 'LICENSE';
    $('notice').href = base + 'NOTICE';
    $('apache-license').href = base + 'LICENSE-APACHE-2.0.txt';
    $('downloads').hidden = false;
    $('source').href = `https://github.com/${data.repository}/releases`;
    if (!window.isSecureContext || !('serial' in navigator)) {
      status.textContent = 'Browser installation requires Web Serial and HTTPS. Download the firmware below.';
      return;
    }
    await Promise.race([customElements.whenDefined('esp-web-install-button'), new Promise((_, reject) => setTimeout(() => reject(new Error('Installer unavailable')), 12000))]);
    installer.setAttribute('manifest', base + 'manifest.json');
    installer.hidden = false;
    status.textContent = 'Select your ESP32 serial port to begin.';
  } catch (error) {
    status.textContent = 'The installer could not be loaded. Refresh the page or use the GitHub release downloads.';
    if (version.textContent === 'Checking release…') version.textContent = 'Unavailable';
    console.error(error);
  }
})();
