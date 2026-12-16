#!/usr/bin/env python3
"""Optional offline Chromium check of the actual installer, without flashing hardware."""
from pathlib import Path
import json
import os
import re
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1] / 'web'
metadata = {'version': '1.2.3', 'chip': 'esp32', 'app_offset': '0x10000', 'repository': 'BRUNOsys-UG/SwitchWaker', 'commit': 'a' * 40}
html = (ROOT / 'index.html').read_text()
html = re.sub(r'<script type="module"[^>]*></script>', '', html)
html = html.replace('<script defer src="installer.js"></script>', '')
html = html.replace('<link rel="stylesheet" href="style.css">', '<style>' + (ROOT / 'style.css').read_text() + '</style>')
html = html.replace('src="power.svg"', 'src="data:image/svg+xml;base64,' + __import__('base64').b64encode((ROOT / 'power.svg').read_bytes()).decode() + '"')
html = html.replace('<link rel="icon" type="image/svg+xml" href="power.svg">', '')
script = (ROOT / 'installer.js').read_text()
with sync_playwright() as pw:
    browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM', '/usr/bin/chromium'), args=['--no-sandbox'])
    def render(width, data):
        page = browser.new_page(viewport={'width': width, 'height': 812})
        page.set_content(html)
        page.evaluate('''data => {
          Object.defineProperty(window,'isSecureContext',{value:true});
          Object.defineProperty(navigator,'serial',{value:{}});
          window.fetch=async()=>new Response(JSON.stringify(data));
          customElements.define('esp-web-install-button',class extends HTMLElement {});
        }''', data)
        page.add_script_tag(content=script)
        return page
    for width in (375, 1280):
        page = render(width, metadata)
        page.get_by_text('Select your ESP32 serial port to begin.').wait_for(timeout=5000)
        assert page.locator('#installer').get_attribute('manifest') == 'firmware/v1.2.3/manifest.json'
        assert page.locator('#app-download').get_attribute('href') == 'firmware/v1.2.3/SwitchWaker-app.bin'
        assert page.locator('#factory-download').get_attribute('href') == 'firmware/v1.2.3/SwitchWaker-full.bin'
        assert page.locator('#update-command').text_content() == 'esptool --chip esp32 --port PORT write-flash 0x10000 SwitchWaker-app.bin'
        assert page.evaluate('document.documentElement.scrollWidth <= innerWidth')
        assert page.locator('#source').get_attribute('href') == 'https://github.com/BRUNOsys-UG/SwitchWaker/releases'
        assert page.locator('#source-code').get_attribute('href') == 'https://github.com/BRUNOsys-UG/SwitchWaker/tree/' + 'a' * 40
        assert page.locator('#license').get_attribute('href') == 'firmware/v1.2.3/LICENSE'
        assert page.locator('#notice').get_attribute('href') == 'firmware/v1.2.3/NOTICE'
        assert page.locator('#third-party-notices').get_attribute('href') == 'firmware/v1.2.3/THIRD_PARTY_NOTICES.txt'
        assert page.locator('#apache-license').count() == 0
        assert 'Wake and unlock' not in page.locator('body').inner_text()
        page.close()
    page = render(375, dict(metadata, app_offset='0x0'))
    page.get_by_text('The installer could not be loaded.', exact=False).wait_for(timeout=5000)
    assert page.locator('#installer').is_hidden() and page.locator('#downloads').is_hidden()
    browser.close()
print('PASS: offline Chromium checks of installer at mobile and desktop widths, versioned manifest/downloads, safe update command and invalid metadata handling')
